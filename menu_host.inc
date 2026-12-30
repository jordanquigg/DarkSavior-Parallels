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
    // A state card can change the quick slot as part of confirmation.
    // All other changes invalidate the hidden window's copy of settings.
    if(panel.command!=ui::Panel::Load && panel.command!=ui::Panel::Backup)
        checkpoint::discard_preparation();
    if(changed(ui::SaveProfile)){
        if(!g_last || !ui::at_title(*g_last) || !checkpoint::select_profile(ui::opt[ui::SaveProfile])){
            ui::opt[ui::SaveProfile]=old[ui::SaveProfile];
            notice(L"Could not switch save profiles");
        }else{
            confirmUntil=toastUntil=0;
            panel.armed=false;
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
    if (changed(ui::DepthFix)) world_view::fixDepth=ui::opt[ui::DepthFix]!=0;
    if (changed(ui::ContinuousWater)) world_view::continuousWater=ui::opt[ui::ContinuousWater]!=0;
    if (changed(ui::Backgrounds)) gpu::set_backgrounds(ui::opt[ui::Backgrounds]!=0);
    if ((changed(ui::HDCharacters) && ui::opt[ui::HDCharacters]) ||
        (changed(ui::HDEnvironments) && ui::opt[ui::HDEnvironments]))
        ui::opt[ui::Resolution]=std::max(2,ui::opt[ui::Resolution]);
    if (!ui::opt[ui::Resolution] && ((changed(ui::Aspect) && ui::opt[ui::Aspect]>=5)
        || (changed(ui::CameraDistance) && ui::opt[ui::CameraDistance])
        || (changed(ui::MotionRate) && ui::opt[ui::MotionRate])
        || (changed(ui::Textures) && ui::opt[ui::Textures])
        || (changed(ui::Transparency) && ui::opt[ui::Transparency])))
        ui::opt[ui::Resolution]=1;
    if (changed(ui::Resolution)) {
        if(ui::opt[ui::Resolution]<2)ui::opt[ui::HDCharacters]=ui::opt[ui::HDEnvironments]=0;
        if(!ui::opt[ui::Resolution] && ui::opt[ui::Aspect]>=5) ui::opt[ui::Aspect]=2;
        if(!ui::opt[ui::Resolution]){
            ui::opt[ui::CameraDistance]=0;
            ui::opt[ui::MotionRate]=0;
            ui::opt[ui::Transparency]=0;
            ui::opt[ui::Textures]=0;
        }
        setup_gpu();
    }
    if (changed(ui::StairCamera)) stair_camera::set_level(stair_camera::Level(ui::opt[ui::StairCamera]));
    if (changed(ui::Aspect)) frame_view();
    if (changed(ui::Filter) || changed(ui::Brightness) || changed(ui::Colour) || changed(ui::Aspect) || changed(ui::Resolution)
        || changed(ui::CameraDistance) || changed(ui::MotionRate) || changed(ui::Transparency)
        || changed(ui::HDCharacters) || changed(ui::HDEnvironments) || changed(ui::HDDialogue) || changed(ui::Textures))
        upload(*g_last);
    audio_gain();
    panel.dirty = needsSave = true;
    if (!menuOpen) save_settings();
}

static void toggle_menu(bool pad) {
    checkpoint::discard_preparation();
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
static void perform_state(ui::Panel::Action action) {
    confirmUntil=0;
    panel.armed=false;
    const auto s=std::to_wstring(checkpoint::slot);
    if (action==ui::Panel::Save) {
        checkpoint::discard_preparation();
        const bool saved=checkpoint::save();
        notice(saved ? L"State saved in slot "+s : L"Could not save state in slot "+s);
        if (menuOpen && panel.tab==ui::States) {
            panel.refresh(checkpoint::slot-1);
            panel.focus(checkpoint::slot-1,ui::Panel::Save);
        }
        return;
    }
    if (menuOpen && !save_settings()) { notice(L"Could not save settings"); return; }
    restoring=checkpoint::request(action==ui::Panel::Backup);
    if (restoring) notice(L"Loading slot "+s+L"   \u00b7   Esc to cancel");
    else notice(L"Cannot load slot "+s+L". Check that it contains a save.");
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
        if (ui::opt[ui::PrepareLoad] && !needsSave) checkpoint::prepare(checkpoint::slot,false);
        confirmUntil=SDL_GetTicks()+3500;
        notice(L"Press F9 again to load slot "+s,3500);
    } else {
        perform_state(ui::Panel::Load);
    }
}

static void process_event(SDL_Event& e) {
    // While binding, bypass global shortcuts (especially save/load).
    // Lifecycle events and the rest of the menu loop stay active.
    const bool capturing=menuOpen && panel.mode!=ui::Panel::Browse;
    if (restoring) {
        if (e.type==SDL_EVENT_QUIT || e.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
            (e.type==SDL_EVENT_KEY_DOWN && e.key.scancode==SDL_SCANCODE_ESCAPE))
            checkpoint::cancel();
        if (e.type!=SDL_EVENT_QUIT && e.type!=SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
            e.type!=SDL_EVENT_GAMEPAD_ADDED && e.type!=SDL_EVENT_GAMEPAD_REMOVED &&
            e.type!=SDL_EVENT_WINDOW_FOCUS_LOST && e.type!=SDL_EVENT_WINDOW_FOCUS_GAINED &&
            e.type!=SDL_EVENT_RENDER_DEVICE_RESET) return;
    }
    if (resumePrompt) {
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
        ui::clear_banner();
        ui::clear_startup();
        enhanced=nullptr;
        gpu::invalidate();
        setup_gpu();
        ds_limit_queue(renderer);
        sync_display();
        if (image) { SDL_DestroyTexture(image); image = nullptr; }
        if (scan) { SDL_DestroyTexture(scan); scan = nullptr; }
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
            checkpoint::discard_preparation();
            notice(L"Load cancelled");
            return;
        }
        if (e.key.scancode==SDL_SCANCODE_F5 || e.key.scancode==SDL_SCANCODE_F6 || e.key.scancode==SDL_SCANCODE_F9) {
            state_key(e.key.scancode);
            return;
        }
        if (e.key.scancode == SDL_SCANCODE_F1) { toggle_menu(false); return; }
        if (e.key.scancode == SDL_SCANCODE_ESCAPE && !menuOpen) { save_settings(); sat_stop("Escape"); }
        if (e.key.scancode == SDL_SCANCODE_F12) {
            if(!menuOpen && !ui::opt[ui::Capture])save_shot();
            if(menuOpen || ui::opt[ui::Capture] || ui::opt[ui::Textures]==2)captureDisplay=true;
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
        const bool armed=panel.armed;
        const bool editing=panel.mode==ui::Panel::Rename;
        bool stay = panel.handle(e);
        if(!editing && panel.mode==ui::Panel::Rename && !SDL_StartTextInput(g_win)){
            panel.cancel();
            notice(L"Could not open text input");
        }
        if(editing && panel.mode!=ui::Panel::Rename)SDL_StopTextInput(g_win);
        if(!capturing && panel.mode==ui::Panel::Listening)panel.listen(g_pad);
        apply_changes(old);
        if (panel.command!=ui::Panel::None) {
            perform_state(panel.command);
            panel.command=ui::Panel::None;
        } else if(armed!=panel.armed){
            if(panel.armed && panel.tab==ui::States && ui::opt[ui::PrepareLoad] && !needsSave &&
               (panel.row==ui::Panel::Load || panel.row==ui::Panel::Backup))
                checkpoint::prepare(panel.card+1,panel.row==ui::Panel::Backup);
            else checkpoint::discard_preparation();
        }
        if (!stay) toggle_menu(false);
    }
}

static void events() {
    checkpoint::expire_preparation();
    SDL_Event e;
    while (SDL_PollEvent(&e)) process_event(e);
    auto paused=[] { return restoring || resumePrompt || menuOpen || (inactive && ui::opt[ui::Pause]); };
    if (paused()) {
        const auto start = Clock::now();
        if (g_audio) SDL_PauseAudioStreamDevice(g_audio);
        do {
            checkpoint::expire_preparation();
            if (restoring) {
                percent=checkpoint::progress();
                if (percent==1001) sat_stop("save state loaded in new player");
                if (percent<0) {
                    restoring=false;
                    notice(percent==-2 ? L"Load cancelled" : L"State could not load. Current game kept.");
                }
            }
            if(menuOpen && !inactive)panel.tick();
            if (!inactive || captureDisplay) draw_display();
            if (SDL_WaitEventTimeout(&e, restoring ? 3 : inactive ? 100 : 20)) {
                process_event(e);
                while (SDL_PollEvent(&e)) process_event(e);
            }
        } while (paused());
        if (g_audio) SDL_ResumeAudioStreamDevice(g_audio);
        auto spent = Clock::now() - start;
        g_base += spent;
        ds_offset_clock(std::chrono::duration_cast<std::chrono::nanoseconds>(spent).count());
        // Swallow just the buttons used to leave settings until released.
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
