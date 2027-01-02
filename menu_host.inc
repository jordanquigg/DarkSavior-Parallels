// Called from the same thread as the recompiled game, between two fields.
static bool save_settings() {
    if (!needsSave) return true;
    needsSave = !ui::opt.save(configPath);
    if (needsSave) sat_note("Cannot write %s", configPath.c_str());
    return !needsSave;
}
static void apply_changes(const ui::Options& old) {
    if (old.values == ui::opt.values && old.profiles == ui::opt.profiles && old.names==ui::opt.names) return;
    auto changed = [&](ui::Option id) { return old[id] != ui::opt[id]; };
    if(changed(ui::SaveProfile)){
        if(!g_last || !ui::at_title(*g_last) || !checkpoint::select_profile(ui::opt[ui::SaveProfile])){
            ui::opt[ui::SaveProfile]=old[ui::SaveProfile];
            notice(L"Could not switch save profiles");
        }else{
            confirmUntil=toastUntil=0;
            // A profile owns both generations of all three slots.
            if (panel.tab==ui::States) panel.refresh();
        }
    }
    if (changed(ui::QuickSlot)) {
        checkpoint::slot=ui::opt[ui::QuickSlot]+1;
        confirmUntil=0;
    }
    if (changed(ui::Fullscreen)) {
        if (!SDL_SetWindowFullscreen(g_win, ui::opt[ui::Fullscreen] != 0)) {
            ui::opt[ui::Fullscreen] = old[ui::Fullscreen];
            sat_note("Cannot change display mode: %s", SDL_GetError());
        }
    }
    if (changed(ui::Sync)) sync_display();
    if (changed(ui::Crossings)) world_view::connected=ui::opt[ui::Crossings]!=0;
    if (changed(ui::Backgrounds)) gpu::set_backgrounds(ui::opt[ui::Backgrounds]!=0);
    if (changed(ui::Resolution)) setup_gpu();
    if (changed(ui::StairCamera)) stair_camera::set_level(stair_camera::Level(ui::opt[ui::StairCamera]));
    if (changed(ui::Aspect)) frame_view();
    if (changed(ui::Filter) || changed(ui::Brightness) || changed(ui::Colour) || changed(ui::Aspect) || changed(ui::Resolution)
        || changed(ui::CameraDistance) || changed(ui::MotionRate) || changed(ui::Transparency)
        || changed(ui::Backgrounds) || changed(ui::HDDialogue) || old.effects()!=ui::opt.effects())
        upload(*g_last);
    audio_gain();
    panel.dirty = needsSave = true;
    if (!menuOpen) save_settings();
}

static void toggle_menu(bool pad) {
    confirmUntil=0;
    if (menuOpen) {
        if (!save_settings() && !panel.failed) {
            panel.dirty = panel.failed = true;
            return;
        }
        menuOpen = false;
        panel.clear();
    } else {
        menuOpen = true;
        panel.canSwitch=g_last && ui::at_title(*g_last);
        panel.casualWarning=achievements::load_changes_mode();
        if (panel.tab==ui::States) {
            panel.refresh();
            panel.select(ui::States,0);
        }
        panel.gamepad = pad;
        panel.failed = false;
        panel.dirty = true;
        int w, h;
        if (SDL_GetCurrentRenderOutputSize(renderer, &w, &h)) panel.layout(w, h);
    }
}
static void toggle_recording() {
    confirmUntil=0;
    panel.armed=false;
    auto message=recording::toggle(renderer,recording_root());
    if(recording::active && ui::opt.recordShortcut())message+=L"   \u00b7   F8 to stop";
    notice(std::move(message));
    panel.dirty=true;
    if(menuOpen && recording::active)toggle_menu(false);
}
static void recording_status() {
    auto message=recording::poll();
    if(!message.empty()){
        panel.dirty=true;
        if(!resumePrompt && SDL_GetTicks()>=confirmUntil)notice(std::move(message),3800);
    }
}
static void perform_state(ui::Panel::Action action) {
    confirmUntil=0;
    panel.armed=false;
    const auto s=std::to_wstring(checkpoint::slot);
    if (action==ui::Panel::Save) {
        const bool saved=checkpoint::save();
        notice(saved ? L"State saved in slot "+s : L"Could not save state in slot "+s);
        if (menuOpen && panel.tab==ui::States) {
            panel.refresh(checkpoint::slot-1);
            panel.focus(checkpoint::slot-1,ui::Panel::Save);
        }
        return;
    }
    if (menuOpen && !save_settings()) { notice(L"Could not save settings"); return; }
    using checkpoint::Source;
    const auto target=action==ui::Panel::Undo ? Source::Undo :
                      action==ui::Panel::Backup ? Source::Backup : Source::Slot;
    if (!checkpoint::request(target)) {
        notice(target==Source::Undo ? L"Cannot undo this load. Current game kept." :
               L"Cannot load slot "+s+L". Current game kept.");
        return;
    }
    recording::stop();
    if (g_audio) SDL_PauseAudioStreamDevice(g_audio);
    throw checkpoint::Reload{};
}

static void state_key(SDL_Scancode code) {
    panel.armed=false;
    panel.dirty=true;
    if (code==SDL_SCANCODE_F6) {
        auto old=ui::opt;
        ui::opt[ui::QuickSlot]=(ui::opt[ui::QuickSlot]+1)%3;
        apply_changes(old);
    }
    auto s=std::to_wstring(checkpoint::slot);
    if (code==SDL_SCANCODE_F5) {
        perform_state(ui::Panel::Save);
    } else if (code==SDL_SCANCODE_F6) {
        if (menuOpen && panel.tab==ui::States) panel.select(ui::States,0);
        notice(L"Slot "+s+L"   \u00b7   F5 save   \u00b7   F9 load");
    } else if (SDL_GetTicks()>=confirmUntil) {
        confirmUntil=SDL_GetTicks()+3500;
        auto prompt=L"F9 again to load slot "+s;
        if(recording::active)prompt+=L" · Ends recording";
        if(achievements::load_changes_mode())prompt+=L" · Casual";
        notice(prompt,3500);
    } else {
        perform_state(ui::Panel::Load);
    }
}

static void process_event(SDL_Event& e) {
    // While binding, bypass global shortcuts (especially save/load).
    // Lifecycle events and the rest of the menu loop stay active.
    const bool capturing=menuOpen && panel.mode!=ui::Panel::Browse;
    if (resumePrompt) {
        // Let the recorder start at the restored field, even in a fight.
        if(e.type==SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode==SDL_SCANCODE_F8 &&
           ui::opt.recordShortcut() && !recording::finishing()){
            toggle_recording();
            if(recording::active)resumePrompt=false;
            return;
        }
        if (e.type==SDL_EVENT_KEY_DOWN || e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
            e.type==SDL_EVENT_MOUSE_BUTTON_DOWN) {
            if ((e.type==SDL_EVENT_KEY_DOWN && !e.key.repeat &&
                 (e.key.scancode==SDL_SCANCODE_SPACE || e.key.scancode==SDL_SCANCODE_RETURN ||
                  e.key.scancode==SDL_SCANCODE_ESCAPE)) ||
                (e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN && e.gbutton.button==SDL_GAMEPAD_BUTTON_SOUTH) ||
                e.type==SDL_EVENT_MOUSE_BUTTON_DOWN) resumePrompt=false;
            return;
        }
    }
    switch (e.type) {
    case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        save_settings();
        sat_stop("the window was closed");
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!g_pad) {
            g_pad = SDL_OpenGamepad(e.gdevice.which);
            if (g_pad) sat_note("gamepad: %s", SDL_GetGamepadName(g_pad));
        }
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (g_pad && SDL_GetGamepadID(g_pad) == e.gdevice.which) { SDL_CloseGamepad(g_pad); g_pad = nullptr; }
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: case SDL_EVENT_WINDOW_FOCUS_GAINED:
        inactive = e.type == SDL_EVENT_WINDOW_FOCUS_LOST;
        audio_gain();
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        frame_view();
        break;
    case SDL_EVENT_RENDER_DEVICE_RESET:
        recording::stop(true);
        ui::clear_banner();
        ui::clear_startup();
        enhanced=nullptr;
        gpu::invalidate();
        setup_gpu();
        ds_limit_queue(renderer);
        sync_display();
        if (image) { SDL_DestroyTexture(image); image = nullptr; }
        for (auto& mask:scanMasks) {
            if (mask.texture) SDL_DestroyTexture(mask.texture);
            mask={};
        }
        dialogue::reset();
        panel.clear();
        upload(*g_last);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if(capturing)break;
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) { toggle_menu(true); return; }
        break;
    case SDL_EVENT_KEY_DOWN:
        if (capturing || e.key.repeat) break;
        if (e.key.scancode==SDL_SCANCODE_ESCAPE && SDL_GetTicks()<confirmUntil) {
            confirmUntil=0;
            notice(L"Load cancelled");
            return;
        }
        if (e.key.scancode==SDL_SCANCODE_F5 || e.key.scancode==SDL_SCANCODE_F6 || e.key.scancode==SDL_SCANCODE_F9) {
            state_key(e.key.scancode);
            return;
        }
        if (e.key.scancode == SDL_SCANCODE_F1) { toggle_menu(false); return; }
        if (e.key.scancode == SDL_SCANCODE_F8 && ui::opt.recordShortcut()) { toggle_recording(); return; }
        if (e.key.scancode == SDL_SCANCODE_ESCAPE && !menuOpen) {
            toggle_menu(false);
            panel.mode=ui::Panel::ConfirmQuit;
            panel.quitSelected=false;
            return;
        }
        if (e.key.scancode == SDL_SCANCODE_F12) {
            if(menuOpen && panel.page==ui::Panel::CapturePage){capture_paused_game();return;}
            if(!menuOpen && !ui::opt[ui::Capture])save_shot();
            if(menuOpen || ui::opt[ui::Capture])captureDisplay=true;
            return;
        }
        if (e.key.scancode == SDL_SCANCODE_F10 || e.key.scancode == SDL_SCANCODE_F11 ||
            (e.key.scancode == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
            auto old = ui::opt;
            if (e.key.scancode == SDL_SCANCODE_F10) ui::opt[ui::Filter] = (ui::opt[ui::Filter] + 1) % 3;
            else ui::opt[ui::Fullscreen] ^= 1;
            apply_changes(old);
            return;
        }
        break;
    }
    if (menuOpen) {
        auto old = ui::opt;
        SDL_ConvertEventToRenderCoordinates(renderer, &e);
        const bool editing=panel.mode==ui::Panel::Rename;
        bool stay = panel.handle(e);
        if(!editing && panel.mode==ui::Panel::Rename && !SDL_StartTextInput(g_win)){
            panel.cancel();
            notice(L"Could not open text input");
        }
        if(editing && panel.mode!=ui::Panel::Rename)SDL_StopTextInput(g_win);
        if(!capturing && panel.mode==ui::Panel::Listening)panel.listen(g_pad);
        apply_changes(old);
        if(panel.preview && panel.effectsRow() && old[panel.id()]!=ui::opt[panel.id()])
            previewUntil=SDL_GetTicks()+750;
        if(!panel.preview)previewUntil=0;
        if (panel.command!=ui::Panel::None) {
            auto command=panel.command;
            panel.command=ui::Panel::None;
            if(command==ui::Panel::Quit) {
                save_settings();
                sat_stop("Quit game");
            } else if(command==ui::Panel::OpenScreenshots) {
                if(!ds_open_screenshots(g_cfg.out))notice(L"Could not open the screenshots folder.");
            } else if(command==ui::Panel::Screenshot) {
                capture_paused_game();
            } else if(command==ui::Panel::OpenRecordings) {
                if(!ds_open_recordings(recording_root()))notice(L"Could not open the Recordings folder.");
            } else if(command==ui::Panel::ToggleRecording) {
                toggle_recording();
            } else perform_state(command);
        }
        if (!stay) toggle_menu(false);
    }
}

static void events(bool loaded) {
    recording_status();
    SDL_Event e;
    while (SDL_PollEvent(&e)) process_event(e);
    auto paused=[] { return resumePrompt || menuOpen || (inactive && ui::opt[ui::Pause]); };
    const bool waited=paused();
    if (waited) {
        const auto start = Clock::now();
        if (g_audio) SDL_PauseAudioStreamDevice(g_audio);
        do {
            recording_status();
            if(menuOpen && !inactive)panel.tick();
            if (!inactive || captureDisplay) draw_display();
            if (SDL_WaitEventTimeout(&e, inactive ? 100 : 20)) {
                process_event(e);
                while (SDL_PollEvent(&e)) process_event(e);
            }
        } while (paused());
        auto spent = Clock::now() - start;
        g_base += spent;
        ds_offset_clock(std::chrono::duration_cast<std::chrono::nanoseconds>(spent).count());
    }
    if (waited || loaded) {
        if (g_audio) SDL_ResumeAudioStreamDevice(g_audio);
        // A held confirm must not turn into an attack, jump or dialogue
        // choice, even when a load resumes without a second prompt.
        blocked = 0;
        read_pad();
        blocked = g_buttons;
    }
}

// SMPC latches this once per field, when the game actually reads the pad.
// Refresh after both SDL_RenderPresent and host_pace, so their waits don't
// age the next keyboard / gamepad sample. Leave event handling to events().
uint16_t host_pad() {
    if (!g_win) return 0;
    SDL_PumpEvents();
    read_pad();
    blocked &= g_buttons;
    g_buttons &= uint16_t(~blocked);
    return inactive ? 0 : g_buttons;
}
