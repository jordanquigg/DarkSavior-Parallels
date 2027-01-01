// A test-only host. Run the same event loop, renderer and audio stream in a
// separate executable with a private output folder. No hooks in the player.
#include <SDL3/SDL.h>
#include <fstream>
#include "video.h"
static bool SDLCALL inspect_frame(SDL_Renderer*);
#define SDL_RenderPresent inspect_frame
#define host_wants_frame regular_wants_frame
#define host_pace regular_pace
#define host_pad regular_pad
#include "build/runtime/host.cpp"
#undef host_pad
#undef host_pace
#undef host_wants_frame
#undef SDL_RenderPresent

constexpr int target = 5020;
constexpr int titleField = 1920;
static int step;
static Uint64 sampleBefore;
static double sum;
static int samples;

static void check(bool ok, const char* msg) {
    if (!ok) sat_fatal("F1 regression at stage %d: %s", step, msg);
}
static void key(SDL_Scancode k, bool down=true, bool repeat=false) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = k;
    e.key.down = down;
    e.key.repeat=repeat;
    SDL_PushEvent(&e);
}
static void button(SDL_GamepadButton b) {
    SDL_Event e{};
    e.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    e.gbutton.button = b;
    SDL_PushEvent(&e);
    e.type=SDL_EVENT_GAMEPAD_BUTTON_UP;
    SDL_PushEvent(&e);
}
static void axis(SDL_GamepadAxis a,int value) {
    SDL_Event e{};
    e.type=SDL_EVENT_GAMEPAD_AXIS_MOTION;
    e.gaxis.axis=a;
    e.gaxis.value=value;
    SDL_PushEvent(&e);
}
static void wheel(float delta) {
    SDL_Event e{};
    e.type=SDL_EVENT_MOUSE_WHEEL;
    e.wheel.y=delta;
    SDL_PushEvent(&e);
}
static void mouse(int x,int y,Uint32 type=SDL_EVENT_MOUSE_BUTTON_DOWN) {
    SDL_Event e{};
    e.type=type;
    e.button.x=panel.rect.x+float(x)*panel.rect.w/panel.width;
    e.button.y=panel.rect.y+float(y)*panel.rect.h/panel.height();
    if (type!=SDL_EVENT_MOUSE_MOTION) e.button.button=SDL_BUTTON_LEFT;
    SDL_PushEvent(&e);
}
static void capture_menu(const char* name) {
    auto file=g_cfg.out + "/" + name + ".png";
    SDL_Surface* image=SDL_RenderReadPixels(renderer,nullptr);
    check(image && SDL_SavePNG(image,file.c_str()),"saving screenshot");
    SDL_DestroySurface(image);
}

// Use SDL's device path. Pushing a synthetic button-down event directly
// would skip the focus filtering that a real controller goes through.
static SDL_Window* liveWindow;
static SDL_Renderer* liveRenderer;
static SDL_AudioStream* liveAudio;
static SDL_Gamepad* livePad;
static bool undoRequested;
static void track_session() {
    liveWindow=g_win;
    liveRenderer=renderer;
    liveAudio=g_audio;
    SDL_VirtualJoystickDesc desc{};
    desc.version=sizeof desc;
    desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes=SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
    if (g_pad) SDL_CloseGamepad(g_pad);
    livePad=g_pad=SDL_OpenGamepad(SDL_AttachVirtualJoystick(&desc));
    check(livePad!=nullptr,"attach controller before loading");
}
static void press_a(bool down) {
    check(SDL_SetJoystickVirtualButton(SDL_GetGamepadJoystick(livePad),SDL_GAMEPAD_BUTTON_SOUTH,down),
          "set A on the original controller");
    SDL_UpdateJoysticks();
}

// Feed SDL's actual gamepad state API without touching any physical pad.
static void check_layout() {
    using namespace ui::bindings;
    const auto path=g_cfg.out+"/layout-test.ini";
    {
        ui::Options fresh;
        fresh.load(g_cfg.out+"/no-settings.ini");
        check(fresh.values==ui::Options{}.values && fresh[ui::Fullscreen] && fresh[ui::Aspect]==5 &&
              fresh[ui::Resolution]==4 && fresh[ui::CameraDistance]==2 && fresh[ui::MotionRate] &&
              fresh[ui::Transparency] && fresh[ui::HDDialogue] && fresh.effects()==hd2d::full &&
              fresh[ui::Capture] && !fresh[ui::Sync],"first launch presentation");
        check(fresh.save(g_cfg.out+"/defaults.ini"),"export defaults for launcher comparison");
        check(fresh.recordShortcut() && !ui::items[ui::RecordClip].key,"recording is a command, not a preference");
        fresh.mapping(ui::Keyboard)[1]=SDL_SCANCODE_F8;
        check(!fresh.recordShortcut(),"preserve an existing alternate F8 binding");
        fresh=ui::Options{};
        check(!fresh[ui::RecordAudio],"ordinary recordings keep the game mix");
        fresh[ui::RecordAudio]=1;
        check(fresh.save(path),"save recording audio choice");
        fresh.load(path);
        check(fresh[ui::RecordAudio] && !fresh[ui::Mute] && fresh[ui::Disc]==100,
              "effects-only recording persists independently of playback");
        ui::Options loaded;
        std::ofstream(path)<<"[Audio]\nvolume=35\n[Video]\nfullscreen=0\n";
        loaded.load(path);
        check(loaded[ui::Master]==35 && !loaded[ui::Fullscreen] && loaded[ui::Resolution]==4 &&
              loaded[ui::Aspect]==5 && loaded.effects()==hd2d::full,"partial launcher settings");
        std::ofstream(path)<<"[Video]\ninternal_resolution=0\n";
        loaded.load(path);
        check(!loaded[ui::Resolution] && loaded[ui::Aspect]<5 && !loaded[ui::CameraDistance] &&
              !loaded[ui::MotionRate] && !loaded[ui::Transparency] && !loaded[ui::HD2D] &&
              loaded[ui::HDDialogue],"software opt-out overrides GPU defaults");
        std::ofstream(path)<<"[Game]\nscreenshot=0\n[Video]\nfullscreen=0\naspect=0\ninternal_resolution=0\n"
            <<"camera_distance=0\nmotion_rate=0\ntrue_transparency=0\nhd_dialogue=0\nhd2d=0\n";
        loaded.load(path);
        for(auto id:{ui::Capture,ui::Fullscreen,ui::Aspect,ui::Resolution,ui::CameraDistance,
                     ui::MotionRate,ui::Transparency,ui::HDDialogue,ui::HD2D})
            check(!loaded[id],"saved original presentation");
        check(loaded.save(path),"save original presentation");
        fresh.load(path);
        check(fresh.values==loaded.values,"round trip original presentation");
    }
    for(auto [w,h]:{std::pair{320,240},std::pair{640,480},std::pair{960,720},
                    std::pair{1920,1080},std::pair{3440,1440},std::pair{3840,2160}}){
        ui::Panel view;
        view.layout(w,h);
        auto frame=view.rect;
        for(int t=0;t<ui::Tabs;++t){
            view.tab=t;
            view.layout(w,h);
            check(SDL_RectsEqualFloat(&frame,&view.rect) && view.rect.x>=0 && view.rect.y>=0,
                  "settings frame moved or clipped while changing tabs");
            if(t==ui::States)continue;
            view.row=view.size()-1;
            view.reveal();
            check(view.rowTop(view.row)+view.rowHeight()<=view.bottom(),"last row overlaps footer");
        }
    }
    sat_note("PASS: All tabs share bounds from 320x240 to 4K");
    {
        ui::Panel p;
        p.layout(960,720);
        p.move(SDL_SCANCODE_O);
        check(p.page==ui::Panel::CapturePage && p.size()==6,"Capture via keyboard");
        p.select(ui::Game,3);
        p.adjust(1);
        check(p.command==ui::Panel::None && p.recordRow(),"arrows cannot toggle recording");
        check(p.confirm() && p.command==ui::Panel::ToggleRecording,"recording command");
        p.select(ui::Game,5);
        check(p.confirm() && p.command==ui::Panel::OpenRecordings,"open recordings folder");
        p.select(ui::Game,2);
        check(p.confirm() && p.command==ui::Panel::OpenScreenshots,"open screenshots folder");
        p.back();
        check(p.page==ui::Panel::Main && !p.row && p.size()==6,"return from capture");
        auto initial=ui::opt;
        p.select(ui::Game,3);
        p.adjust(1);
        check(!ui::opt[ui::Pause] && ui::opt[ui::MuteAway],"play muted");
        p.adjust(1);
        check(!ui::opt[ui::Pause] && !ui::opt[ui::MuteAway],"play with sound");
        p.adjust(1);
        check(ui::opt[ui::Pause] && !ui::opt[ui::MuteAway],"pause preserves background volume choice");
        p.select(ui::Audio,1);
        p.hasDiscAudio=false;
        int disc=ui::opt[ui::Disc];
        p.adjust(-1);
        p.pointer(p.rect.x+p.slideL,p.rect.y+p.rowTop(1)+18,true);
        check(!p.slider() && p.drag==-1 && ui::opt[ui::Disc]==disc,"data-only disc disables CD volume");
        ui::opt=initial;
    }
    {
        const auto initial=ui::opt;
        ui::opt=ui::Options{};
        ui::Panel p;
        p.select(ui::Video,2);
        p.adjust(1);
        check(p.id()==ui::Resolution && ui::opt[ui::Resolution]==1,"4x wraps to GPU 1x");
        p.adjust(-1);
        p.select(ui::Video,7);
        int collapsed=p.size();
        check(collapsed==9 && p.id()==ui::HD2D && p.id(collapsed-1)==ui::MoreVideo,"compact Video page");
        p.adjust(1);
        check(p.size()==10 && !p.limit() && p.id(p.row+1)==ui::EditEffects && ui::opt.effects()==hd2d::full,
              "Custom has a separate editor");
        p.select(ui::Video,8);
        p.confirm();
        p.layout(960,720);
        check(p.page==ui::Panel::Effects && !p.limit() && p.size()==hd2d::Count && p.id()==ui::HDFocus,"effects fit");
        p.pointer(p.rect.x+p.slideR,p.rect.y+p.rowTop(0)+20,true);
        check(ui::opt[ui::HDFocus]==100,"depth of field slider hit test");
        p.move(SDL_SCANCODE_ESCAPE);
        check(p.page==ui::Panel::Main && p.id()==ui::EditEffects,"return to Edit effects");
        p.select(ui::Video,p.size()-1);
        p.confirm();
        p.select(ui::Video,5);
        check(p.id()==ui::Renderer,"separate renderer");
        p.adjust(1);
        p.back();
        check(p.id()==ui::MoreVideo,"More video still focused after hiding Custom");
        p.confirm();
        p.select(ui::Video,5);
        check(!ui::opt[ui::Resolution] && ui::opt[ui::Aspect]<5 && ui::opt[ui::HD2D]==hd2d::Off,"software mode");
        check(ui::opt.save(path),"save disabled GPU preferences");
        ui::opt.load(path);
        p.adjust(-1);
        check(ui::opt[ui::Resolution]==4 && ui::opt[ui::Aspect]==5 && ui::opt[ui::MotionRate] &&
              ui::opt[ui::HD2D]==hd2d::Custom && ui::opt[ui::HDFocus]==100,"software round trip restores GPU preferences");
        p.back();
        p.select(ui::Video,p.size());
        p.confirm();p.confirm();
        check(p.size()==collapsed && p.row==collapsed && !p.offset && ui::opt[ui::HDFocus]==100,
              "video reset keeps the custom mix");
        p.select(ui::Video,7);p.adjust(1);
        p.select(ui::Video,8);p.confirm();
        p.select(ui::Video,p.size());p.confirm();p.confirm();
        check(ui::opt.effects()==hd2d::full,"Reset mix restores all sliders");
        ui::opt=initial;
        std::ofstream(path)<<"[Video]\nhd2d=3\nhd2d_shading=70\nhd2d_focus=101\n";
        ui::Options restored;
        restored.load(path);
        check(restored[ui::Resolution]==4 && restored.effects()[hd2d::Shading]==70 &&
              restored[ui::HDFocus]==hd2d::full[hd2d::Focus],"HD-2D keeps GPU 4x and checks effect bounds");
        std::ofstream(path)<<"[Video]\nhd2d=1\nhd2d_lights=90\nhd2d_focus=10\n";
        ui::Options old;
        old.load(path);
        check(old[ui::HD2D]==hd2d::Full && old.effects()==hd2d::Mix{35,20,35,25,45,15,15,20,50,0},
              "old Light keeps halo strength and gains a little more focus falloff");
        old[ui::HD2D]=hd2d::Light;
        check(old.save(path),"write new preset revision");
        restored.load(path);
        check(restored.effects()==hd2d::light && restored[ui::HDLights]==90 && restored[ui::HDFocus]==10,
              "new Light and separate Custom values survive a restart");
    }
    for(int mode : {1,2}){
        std::ofstream(path)<<"[Game]\nquick_slot=2\npause_on_load=1\nsave_profile=3\n"
            <<"[Video]\ntexture_pack="<<mode<<"\nhd_dialogue=1\nscenery_depth=0\ncontinuous_water=0\n";
        ui::Options migrated;
        migrated.load(path);
        check(migrated[ui::HDDialogue] && migrated[ui::QuickSlot]==2 &&
              migrated[ui::PauseOnLoad] && migrated[ui::SaveProfile]==3,"legacy save preferences");
        check(migrated.save(path),"save upgraded preferences");
        ui::Options again;
        again.load(path);
        check(migrated.values==again.values,"reload upgraded preferences");
    }
    auto verify_choice=[&](const char* config,int expected) {
        std::ofstream(path) << config;
        ui::Options initial;
        initial.load(path);
        check(initial[ui::ControllerLayout]==expected,"initial layout and legacy migration");
        check(initial.save(path),"write selected layout");
        ui::Options reloaded;
        reloaded.load(path);
        check(reloaded[ui::ControllerLayout]==expected,"reload selected layout");
        check(initial.profiles==reloaded.profiles,"reload bindings");
    };
    verify_choice("swap_ab=1\n",ui::ModernLayout);
    verify_choice("xbox_actions=0\n",ui::OriginalLayout);
    verify_choice("xbox_actions=1\n",ui::ModernLayout);
    verify_choice("controller_layout=1\nxbox_actions=0\n",ui::ModernLayout);
    verify_choice("controller_layout=0\n",ui::OriginalLayout);
    for(int layout:{0,1}){
        std::ofstream(path)<<"[Game]\nswap_ab=1\ncontroller_layout="<<layout<<"\n";
        ui::Options migrated;
        migrated.load(path);
        check(migrated.layout(ui::Keyboard)==ui::OriginalLayout &&
              migrated.mapping(ui::Keyboard)[South*2]==SDL_SCANCODE_X &&
              migrated.mapping(ui::Keyboard)[East*2]==SDL_SCANCODE_Z,"legacy swapped keyboard");
        check(migrated.mapping(ui::Controller)[South*2]==ui::bindings::button(
              layout?SDL_GAMEPAD_BUTTON_SOUTH:SDL_GAMEPAD_BUTTON_EAST),"legacy controller swap");
        check(migrated.save(path),"save migrated");
        ui::Options restored;
        restored.load(path);
        check(migrated.profiles==restored.profiles,"migration only happens once");
        std::ofstream(path,std::ios::app)<<"key_original_south=90000,0\npad_modern_south=0,-1\n";
        restored.load(path);
        check(restored.mapping(ui::Keyboard)==preset(ui::Keyboard,ui::OriginalLayout) &&
              restored.profiles.maps[ui::Controller][ui::ModernLayout]==preset(ui::Controller,ui::ModernLayout),
              "bad maps fall back safely");
    }
    for (auto [key,value]:{std::pair{"stair_camera=0\n",stair_camera::Off},
                           std::pair{"stair_camera=1\n",stair_camera::Full},
                           std::pair{"stair_smoothing=1\nstair_camera=0\n",stair_camera::Normal}}) {
        std::ofstream(path) << key;
        ui::Options options;
        options.load(path);
        check(options[ui::StairCamera]==value,"stair setting migration");
    }
    for(int value=-1;value<=5;++value) {
        std::ofstream(path)<<"[Video]\nstair_camera=1\ncamera_distance="<<value<<"\n";
        ui::Options options;
        options.load(path);
        const int expected=(value>=1 && value<=4)?value:0;
        check(options[ui::CameraDistance]==expected && options[ui::Resolution]==int(expected!=0),
              "distance requires GPU, ignores invalid settings");
        check(options[ui::MotionRate]==int(expected!=0),"existing GPU settings enable 60 FPS motion");
        check(options[ui::Transparency]==int(expected!=0),"existing GPU settings enable transparency");
        check(!options[ui::HDDialogue],"existing settings retain the original typeface");
    }
    for(int scale:{0,1,2,3,4})for(int characters:{0,1})for(int scenery:{0,1}){
        std::ofstream(path)<<"[Video]\ninternal_resolution="<<scale<<"\nhd_characters="<<characters
                           <<"\nhd_environments="<<scenery<<"\n";
        ui::Options options;
        options.load(path);
        check(options[ui::Resolution]==scale,"retired filters changed the renderer");
    }
    for(int rate:{0,1}){
        std::ofstream(path) << "[Video]\ninternal_resolution=4\nmotion_rate=" << rate
                            << "\ntrue_transparency=" << (1-rate) << "\n";
        ui::Options options;
        options.load(path);
        check(options[ui::MotionRate]==rate && options[ui::Resolution]==4,"explicit motion preference");
        check(options[ui::Transparency]==1-rate,"explicit transparency preference");
    }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    SDL_VirtualJoystickDesc desc{};
    desc.version=sizeof desc;
    desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes=SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
    auto id=SDL_AttachVirtualJoystick(&desc);
    auto previous=g_pad;
    g_pad=SDL_OpenGamepad(id);
    check(g_pad!=nullptr,"virtual controller");
    auto stick=SDL_GetGamepadJoystick(g_pad);
    auto press=[&](SDL_GamepadButton b, uint16_t expected) {
        check(SDL_SetJoystickVirtualButton(stick,b,true),"virtual press");
        SDL_UpdateJoysticks();
        read_pad();
        check((g_buttons&(B_A|B_B|B_X|B_Y|actions::tags))==expected,"controller face button routing");
        SDL_SetJoystickVirtualButton(stick,b,false);
        SDL_UpdateJoysticks();
    };
    check(ui::opt[ui::ControllerLayout]==ui::ModernLayout,"Modern Layout in Controls");
    press(SDL_GAMEPAD_BUTTON_SOUTH,B_A|actions::jumpTalk);
    press(SDL_GAMEPAD_BUTTON_WEST,B_Y|actions::slash);
    press(SDL_GAMEPAD_BUTTON_NORTH,B_X);
    press(SDL_GAMEPAD_BUTTON_EAST,B_B);
    ui::opt[ui::ControllerLayout]=ui::OriginalLayout;
    press(SDL_GAMEPAD_BUTTON_SOUTH,B_A);
    press(SDL_GAMEPAD_BUTTON_WEST,B_X);
    ui::opt[ui::ControllerLayout]=ui::ModernLayout;
    auto& pad=ui::opt.mapping(ui::Controller);
    auto saved=pad;
    std::swap(pad[South*2],pad[West*2]);
    press(SDL_GAMEPAD_BUTTON_WEST,B_A|actions::jumpTalk);
    press(SDL_GAMEPAD_BUTTON_SOUTH,B_Y|actions::slash);
    pad[West*2+1]=ui::bindings::axis(SDL_GAMEPAD_AXIS_RIGHTX,false);
    pad[South*2+1]=ui::bindings::axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,true);
    pad[CamR*2]=0;
    SDL_SetJoystickVirtualAxis(stick,SDL_GAMEPAD_AXIS_RIGHTX,-100);
    SDL_SetJoystickVirtualAxis(stick,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,-32768);
    SDL_UpdateJoysticks();
    read_pad();
    check(!(g_buttons&(B_Y|B_A|actions::tags)),"dead zone");
    SDL_SetJoystickVirtualAxis(stick,SDL_GAMEPAD_AXIS_RIGHTX,-30000);
    SDL_UpdateJoysticks();
    read_pad();
    check((g_buttons&(B_Y|actions::tags))==(B_Y|actions::slash),"alternate stick binding");
    SDL_SetJoystickVirtualAxis(stick,SDL_GAMEPAD_AXIS_RIGHTX,0);
    SDL_SetJoystickVirtualAxis(stick,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,32767);
    SDL_UpdateJoysticks();
    read_pad();
    check((g_buttons&(B_R|B_A|actions::tags))==(B_A|actions::jumpTalk),"remapped trigger");
    pad=saved;
    bool keys[SDL_SCANCODE_COUNT]{};
    auto kb=preset(ui::Keyboard,ui::ModernLayout);
    keys[SDL_SCANCODE_Z]=true;
    check(keyboard(kb,ui::ModernLayout,keys,false)==(B_A|actions::jumpTalk),"keyboard Modern jump");
    keys[SDL_SCANCODE_Z]=false;
    kb[West*2+1]=SDL_SCANCODE_K;
    keys[SDL_SCANCODE_K]=true;
    check(keyboard(kb,ui::ModernLayout,keys,false)==(B_Y|actions::slash),"keyboard alternate slash");
    keys[SDL_SCANCODE_K]=false;
    keys[SDL_SCANCODE_RETURN]=true;
    check(!keyboard(kb,ui::ModernLayout,keys,true),"Alt+Enter stays reserved");
    SDL_CloseGamepad(g_pad);
    g_pad=previous;
    SDL_DetachVirtualJoystick(id);
    SDL_FlushEvents(SDL_EVENT_GAMEPAD_AXIS_MOTION,SDL_EVENT_GAMEPAD_REMAPPED);
    sat_note("PASS: Modern and Original, keyboard, virtual buttons, sticks, triggers and legacy migration");
}

static void confirm_delay(){
    if(const char* wait=SDL_getenv("DS_TEST_CONFIRM_MS"))SDL_Delay(std::clamp(std::atoi(wait),0,4500));
}

bool host_wants_frame() {
    if (SDL_getenv("DS_TEST_SWITCH")) return regular_wants_frame();
    if(sat_vblanks()==titleField && SDL_getenv("DS_TEST_PROFILES")){
        key(SDL_SCANCODE_F1);
        return regular_wants_frame();
    }
    if (sat_vblanks()<target) return false;
    if (checkpoint::can_undo() || undoRequested) return regular_wants_frame();
    if (SDL_getenv("DS_TEST_RESTORE")) {
        if (sat_vblanks()==target+61) track_session();
        if (sat_vblanks()==target+63) { key(SDL_SCANCODE_F6); key(SDL_SCANCODE_F5); }
        if (sat_vblanks()==target+65 && SDL_getenv("DS_TEST_CANCEL")){
            key(SDL_SCANCODE_F9);
            key(SDL_SCANCODE_ESCAPE);
        }
        if (SDL_getenv("DS_TEST_BACKUP")) {
            if (sat_vblanks()==target+66) key(SDL_SCANCODE_F5);
            if (sat_vblanks()==target+70) key(SDL_SCANCODE_F1);
        } else if (sat_vblanks()==target+70 || sat_vblanks()==target+71) {
            if(sat_vblanks()==target+71)confirm_delay();
            key(SDL_SCANCODE_F9);
        }
    }
    if (sat_vblanks()==target) key(SDL_SCANCODE_F1);
    return regular_wants_frame();
}
void host_pace(uint64_t now) {
    if (SDL_getenv("DS_TEST_SWITCH")) return;
    if (sat_vblanks()<target) return;
    if (sat_vblanks()==target) g_base=Clock::now()-std::chrono::nanoseconds(now);
    regular_pace(now);
}
uint16_t host_pad() {
    auto keys=regular_pad();
    if (sampleBefore && sat_vblanks()>target+1) {
        sum+=double(SDL_GetTicksNS()-sampleBefore)/1e6;
        if (++samples==40) sat_note("Mean delay avoided between post-present sampling and pad read: %.2f ms (%d reads)",sum/samples,samples);
    }
    return keys;
}
// Compare the entire machine against a run that never left the first slot.
// Pressing F9 here queues a real menu request for the following field.
static void switch_states(const std::string& mode) {
    static const auto first=sat_vblanks();
    const int frame=step++;
    check(frame<32 && !resumePrompt && !menuOpen,"unexpected stop during slot switch");
    auto load=[] {
        key(SDL_SCANCODE_F9);
        key(SDL_SCANCODE_F9);
    };
    if (frame==5 && mode!="control") {
        key(SDL_SCANCODE_F6);
        load();
    }
    if (frame==6) {
        if (mode=="switch") {
            check(checkpoint::can_undo() && checkpoint::slot==2,"load second slot");
        } else {
            check(!checkpoint::can_undo() && sat_vblanks()==first+6,"rejected load advanced the game");
            check((checkpoint::source==checkpoint::Source::Recovery)==(mode=="rollback"),
                  "expected failure at a different stage");
        }
    }
    if (frame==11 && mode=="switch") {
        key(SDL_SCANCODE_F6);
        key(SDL_SCANCODE_F6);
        load();
    }
    if (frame==12 && mode=="switch") {
        check(checkpoint::slot==1 && sat_vblanks()==first,"load first slot again");
    }
    if (sat_vblanks()==first+16 && frame>=16) {
        checkpoint::slot=3;
        check(checkpoint::save(),"write comparison state");
        sat_stop("comparison complete");
    }
}
static bool SDLCALL inspect_frame(SDL_Renderer* r) {
    if (auto mode=SDL_getenv("DS_TEST_SWITCH")) {
        switch_states(mode);
        return SDL_RenderPresent(r);
    }
    if(sat_vblanks()==titleField && SDL_getenv("DS_TEST_PROFILES")){
        static int test=0;
        switch(test++){
        case 0:
            check(menuOpen && panel.canSwitch && ui::opt[ui::SaveProfile]==0,"switch at idle title");
            button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
            key(SDL_SCANCODE_HOME);
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            break;
        case 1:
            check(panel.mode==ui::Panel::ChooseProfile && panel.profileCursor==0,
                  "A on Save profile opens the picker instead of editing the name");
            check(panel.profileInfo[1].states==(SDL_getenv("DS_TEST_SEEDED")?3:0),
                  "picker counts a different profile without mounting it");
            capture_menu("profile-picker");
            button(SDL_GAMEPAD_BUTTON_DPAD_UP);
            button(SDL_GAMEPAD_BUTTON_EAST);
            check(ui::opt[ui::SaveProfile]==0,"browsing profiles leaves the save bank intact");
            mouse(470,panel.rowTop(ui::Panel::ProfileSetting)+18);
            break;
        case 2:
            check(panel.mode==ui::Panel::ChooseProfile && panel.profileCursor==0 &&
                  ui::opt[ui::SaveProfile]==0,"click opens the list and cancel keeps profile 1");
            key(SDL_SCANCODE_END);
            mouse(460,panel.profileY+4*panel.profileH+30);
            break;
        case 3:
            check(ui::opt[ui::SaveProfile]==4 && checkpoint::directory()==g_cfg.out+"/profile-5",
                  "last profile selectable by mouse");
            key(SDL_SCANCODE_RETURN);
            key(SDL_SCANCODE_HOME);
            button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            break;
        case 4:
            check(panel.tab==ui::States && panel.id()==ui::SaveProfile && ui::opt[ui::SaveProfile]==1,"second profile");
            check(panel.slots[0][0].ready()==bool(SDL_getenv("DS_TEST_SEEDED")),"profile previews refreshed");
            mouse(572,panel.rowTop(ui::Panel::ProfileSetting)+18);
            mouse(375,panel.bottom()+75);
            break;
        case 5:{
            check(panel.mode==ui::Panel::Rename,"rename from Save / Load");
            SDL_Event e{};
            e.type=SDL_EVENT_TEXT_INPUT;
            e.text.text=" Caf\xc3\xa9 / A ";
            SDL_PushEvent(&e);
            key(SDL_SCANCODE_F5);
            key(SDL_SCANCODE_RETURN);
            break;
        }
        case 6:
            check(panel.mode==ui::Panel::ChooseProfile && ui::opt.names[1]==L"Caf\u00e9 / A","unicode name");
            check(checkpoint::directory()==g_cfg.out+"/profile-2","label did not become a path");
            capture_menu("profiles");
            key(SDL_SCANCODE_LEFT);key(SDL_SCANCODE_RETURN);
            break;
        case 7:
            check(checkpoint::directory()==g_cfg.out && !panel.slots[0][0].ready(),"original directory and previews restored");
            key(SDL_SCANCODE_RETURN);key(SDL_SCANCODE_RIGHT);key(SDL_SCANCODE_RETURN);
            key(SDL_SCANCODE_E);
            key(SDL_SCANCODE_F1);
            break;
        case 8:
            check(!menuOpen && checkpoint::directory()==g_cfg.out+"/profile-2","active profile at title");
            capture_menu("profile-title");
            break;
        default:check(false,"title settings did not close");
        }
        return SDL_RenderPresent(r);
    }
    if (checkpoint::can_undo() || undoRequested) {
        check(g_win==liveWindow && renderer==liveRenderer && g_audio==liveAudio && g_pad==livePad,
              "load replaced the player window, renderer, audio or controller");
        static bool sawPrompt, continued;
        const bool backup=SDL_getenv("DS_TEST_BACKUP")!=nullptr;
        if (undoRequested) {
            check(!checkpoint::can_undo() && checkpoint::source==checkpoint::Source::Undo &&
                  sat_vblanks()==target+(backup?70:71),"undo did not recover the original field");
            if (resumePrompt) key(SDL_SCANCODE_SPACE);
            else {
                check(!menuOpen && !SDL_AudioStreamDevicePaused(g_audio),"undo returned to play");
                capture_menu("undone");
                sat_note("PASS: Undo load returned to the pre-load field without a file write");
                key(SDL_SCANCODE_ESCAPE);
                key(SDL_SCANCODE_RIGHT);key(SDL_SCANCODE_RETURN);
                undoRequested=false;
            }
        } else if (!continued) {
            if(SDL_getenv("DS_TEST_PROFILES"))
                check(checkpoint::directory()==g_cfg.out+"/profile-2" && ui::opt.names[1]==L"Caf\u00e9 / A",
                      "correct save bank after load");
            check(sat_vblanks()==target+63 && checkpoint::slot==2,"loaded at correct field");
            check(checkpoint::source==(backup?checkpoint::Source::Backup:checkpoint::Source::Slot),"correct generation");
            check(stair_camera::level==stair_camera::Normal,"stair preference survives state load");
            check(ui::opt.mapping(ui::Controller)[3]==ui::bindings::button(SDL_GAMEPAD_BUTTON_RIGHT_STICK) &&
                  ui::opt.mapping(ui::Keyboard)[1]==SDL_SCANCODE_J,"custom bindings survive state load");
            check(ui::opt[ui::CameraDistance]==(gpu::available()?2:0),"distance survives state load");
            check(!menuOpen,"load closes settings");
            if (resumePrompt) {
                check(!sawPrompt && SDL_AudioStreamDevicePaused(g_audio),"A failed to resume the loaded state");
                sawPrompt=true;
                capture_menu("paused");
                if (backup) press_a(false);
                press_a(true);
            } else {
                check(sawPrompt==bool(ui::opt[ui::PauseOnLoad]),"pause preference");
                check(!SDL_AudioStreamDevicePaused(g_audio),"load left the audio paused");
                capture_menu("loaded");
                if (backup || sawPrompt) {
                    check(!(regular_pad()&B_A),"held confirm leaked into play");
                    press_a(false);
                    regular_pad();
                }
                press_a(true);
                check(regular_pad()&B_A,"first fresh gameplay press was blocked");
                press_a(false);
                regular_pad();
                continued=true;
                sat_note("PASS: Same window, renderer, audio and controller after load");
            }
        } else if (sat_vblanks()==target+68) {
            capture_menu("continued");
            key(SDL_SCANCODE_F1);
        } else if (sat_vblanks()==target+69) {
            check(menuOpen && panel.tab==ui::States,"return to save menu");
            if (panel.row==ui::Panel::Load) {
                for(int i=0;i<3;++i)button(SDL_GAMEPAD_BUTTON_DPAD_UP);
            } else {
                check(panel.row==ui::Panel::Undo,"controller reaches Undo load");
                if (panel.armed) undoRequested=true;
                else capture_menu("undo");
                button(SDL_GAMEPAD_BUTTON_SOUTH);
            }
        }
        return SDL_RenderPresent(r);
    }
    if (sat_vblanks() == target) {
        const auto enter=SDL_SCANCODE_RETURN,down=SDL_SCANCODE_DOWN,right=SDL_SCANCODE_RIGHT;
        switch (step++) {
        case 0:
            check(menuOpen && panel.tab==ui::Game, "open Game");
            check(g_audio && SDL_AudioStreamDevicePaused(g_audio), "audio pause");
            capture_menu("game");
            check(ui::opt[ui::ControllerLayout]==ui::ModernLayout,"Modern Layout by default");
            check_layout();
            check(panel.size()==6 && panel.id()==ui::CameraDistance && ui::opt[ui::StartupStyle]==1,"Game opens on camera");
            check(!ui::opt[ui::PauseOnLoad],"resume immediately by default");
            key(SDL_SCANCODE_O);
            step=120;
            break;
        case 120:
            check(panel.page==ui::Panel::CapturePage,"Capture on Game footer");
            capture_menu("capture");
            key(down);key(enter);key(SDL_SCANCODE_UP);key(right);key(SDL_SCANCODE_F12);key(SDL_SCANCODE_LEFT);
            key(SDL_SCANCODE_ESCAPE);
            key(SDL_SCANCODE_Q);
            key(SDL_SCANCODE_HOME);
            key(SDL_SCANCODE_LEFT);
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            step=102;
            break;
        case 102:
            check(panel.tab==ui::States && panel.id()==ui::SaveProfile && !panel.canSwitch,"profile locked in play");
            check(ui::opt[ui::SaveProfile]==int(SDL_getenv("DS_TEST_PROFILES")!=nullptr),"locked profile unchanged");
            capture_menu("profile-locked");
            if(SDL_getenv("DS_TEST_PAUSE")){
                key(SDL_SCANCODE_END);
                button(SDL_GAMEPAD_BUTTON_SOUTH);
            }
            mouse(panel.right,panel.rowTop(ui::Panel::SlotSetting)+18);
            break;
        case 103:
            check(panel.id()==ui::QuickSlot && panel.card==1 && checkpoint::slot==2,"slot setting changes the hotkeys");
            capture_menu("save-settings");
            button(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
            mouse(560,panel.rowTop(ui::Panel::PauseSetting)+18);
            break;
        case 104:
            check(checkpoint::slot==1 && panel.card==0 && panel.id()==ui::PauseOnLoad &&
                  bool(ui::opt[ui::PauseOnLoad])!=bool(SDL_getenv("DS_TEST_PAUSE")),"mouse pause toggle");
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            key(SDL_SCANCODE_E);
            key(SDL_SCANCODE_END);
            key(SDL_SCANCODE_LEFT);
            step=101;
            break;
        case 101:
            check(bool(ui::opt[ui::PauseOnLoad])==bool(SDL_getenv("DS_TEST_PAUSE")),"pause after loading option");
            check(panel.id()==ui::StartupStyle && ui::opt[ui::StartupStyle]==0,"original title option");
            capture_menu("original-title");
            mouse(450,93);
            step=1;
            break;
        case 1:
            check(panel.tab==ui::Controls && panel.device==ui::Keyboard,"keyboard bindings");
            capture_menu("modern");
            key(down);key(down);key(enter);key(SDL_SCANCODE_F5);
            break;
        case 2:
            check(panel.mode==ui::Panel::Listening && panel.reserved,"capture absorbs save shortcut");
            capture_menu("listening");
            key(SDL_SCANCODE_K);
            key(enter);key(SDL_SCANCODE_X);
            break;
        case 3:
            check(panel.mode==ui::Panel::Conflict && ui::opt.mapping(ui::Keyboard)[0]==SDL_SCANCODE_K,
                  "wait for conflict confirmation");
            capture_menu("conflict");
            key(SDL_SCANCODE_ESCAPE);
            key(enter);key(SDL_SCANCODE_X);key(enter);
            step=31;
            break;
        case 31:
            check(ui::opt.mapping(ui::Keyboard)[0]==SDL_SCANCODE_X &&
                  ui::opt.mapping(ui::Keyboard)[2]==SDL_SCANCODE_K,"binding swap");
            key(right);key(enter);key(SDL_SCANCODE_SPACE);
            break;
        case 32:
            check(ui::opt.mapping(ui::Keyboard)[1]==SDL_SCANCODE_SPACE && !panel.preview,"alternate key");
            key(enter);key(SDL_SCANCODE_DOWN);key(enter);key(SDL_SCANCODE_DOWN,true,true);
            step=45;
            break;
        case 45:
            check(panel.row==panel.bindingRow() && ui::opt.mapping(ui::Keyboard)[1]==SDL_SCANCODE_DOWN,
                  "a held assignment must not navigate the menu");
            key(SDL_SCANCODE_DOWN,false);
            key(SDL_SCANCODE_DELETE);
            key(SDL_SCANCODE_UP);key(right);
            step=33;
            break;
        case 33:
            check(ui::opt.layout(ui::Keyboard)==ui::OriginalLayout &&
                  ui::opt.mapping(ui::Keyboard)[0]==SDL_SCANCODE_Z,"independent Original keyboard");
            capture_menu("original");
            key(down);key(enter);key(SDL_SCANCODE_J);
            key(SDL_SCANCODE_UP);key(right);
            break;
        case 34:
            check(ui::opt.mapping(ui::Keyboard)[0]==SDL_SCANCODE_X && !ui::opt.mapping(ui::Keyboard)[1],
                  "preset switch preserves edits");
            mouse(389,panel.bottom()+72);
            break;
        case 35:
            check(panel.armed && ui::opt.mapping(ui::Keyboard)[0]==SDL_SCANCODE_X,"reset asks first");
            key(enter);key(SDL_SCANCODE_HOME);key(down);key(right);
            break;
        case 36:
            check(ui::opt.mapping(ui::Keyboard)[1]==SDL_SCANCODE_J &&
                  ui::opt.profiles.maps[ui::Keyboard][ui::ModernLayout]==ui::bindings::preset(ui::Keyboard,ui::ModernLayout),
                  "reset only selected preset");
            mouse(484,panel.rowY+20);
            break;
        case 37:
            check(panel.device==ui::Controller && panel.row==panel.deviceRow,"select controller with mouse");
            button(SDL_GAMEPAD_BUTTON_NORTH);
            step=121;
            break;
        case 121:
            check(panel.page==ui::Panel::Shortcuts,"controller shortcut reference");
            capture_menu("shortcuts");
            button(SDL_GAMEPAD_BUTTON_EAST);
            button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
            step=38;
            button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
            button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);button(SDL_GAMEPAD_BUTTON_SOUTH);
            axis(SDL_GAMEPAD_AXIS_RIGHTX,0);axis(SDL_GAMEPAD_AXIS_RIGHTX,9000);
            break;
        case 38:
            check(panel.mode==ui::Panel::Listening,"ignore axis noise");
            axis(SDL_GAMEPAD_AXIS_RIGHTX,31000);
            break;
        case 39:
            check(ui::opt.mapping(ui::Controller)[1]==ui::bindings::axis(SDL_GAMEPAD_AXIS_RIGHTX,true),"assign stick");
            capture_menu("controller");
            button(SDL_GAMEPAD_BUTTON_WEST);
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            axis(SDL_GAMEPAD_AXIS_LEFTY,0);axis(SDL_GAMEPAD_AXIS_LEFTY,-30000);
            button(SDL_GAMEPAD_BUTTON_EAST);
            axis(SDL_GAMEPAD_AXIS_LEFTY,-31000);
            step=46;
            break;
        case 46:
            check(panel.row==panel.bindingRow() && !ui::opt.mapping(ui::Controller)[1],"held stick after cancelled move");
            axis(SDL_GAMEPAD_AXIS_LEFTY,0);
            button(SDL_GAMEPAD_BUTTON_SOUTH);button(SDL_GAMEPAD_BUTTON_BACK);
            step=40;
            break;
        case 40:
            check(menuOpen && panel.mode==ui::Panel::Browse && !ui::opt.mapping(ui::Controller)[1],"clear and cancel");
            mouse(panel.cellX+panel.cellW+50,panel.listY()+panel.rowH+19);
            button(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
            step=47;
            break;
        case 47:
            check(panel.row==panel.bindingRow()+ui::bindings::West && panel.mode==ui::Panel::Browse,
                  "Modern Attack row after rebinding");
            capture_menu("capture-chance");
            wheel(-100);
            step=41;
            break;
        case 41:
            check(ui::opt.mapping(ui::Controller)[3]==ui::bindings::button(SDL_GAMEPAD_BUTTON_RIGHT_STICK) &&
                  panel.offset==panel.limit() && panel.offset>0,"click to bind and wheel to bottom");
            capture_menu("scroll");
            mouse(panel.barX+7,panel.thumbY()+5);
            mouse(panel.barX+7,panel.listY()+3,SDL_EVENT_MOUSE_MOTION);
            mouse(panel.barX+7,panel.listY()+3,SDL_EVENT_MOUSE_BUTTON_UP);
            break;
        case 42:
            check(panel.offset==0 && panel.drag==-1,"scrollbar drag to top");
            key(SDL_SCANCODE_HOME);key(down);key(down);key(right);
            break;
        case 43:
            check(panel.row==panel.deadzoneRow && ui::opt[ui::Deadzone]==35,"dead zone below preset");
            key(SDL_SCANCODE_PAGEUP);
            key(SDL_SCANCODE_Q);key(SDL_SCANCODE_Q);
            step=4;
            break;
        case 4:
            check(panel.tab==ui::Video && !g_cfg.interp,"video ignores retired settings");
            check(panel.size()==9 && !panel.limit(),"video fits");
            key(SDL_SCANCODE_END);key(enter);
            for(int i=0;i<5;++i)key(down);
            key(right);key(SDL_SCANCODE_HOME);key(right);key(right);
            break;
        case 5:
            check(ui::opt[ui::Filter]==2,"Scale2x");
            capture_menu("more");
            key(down);
            step=44;
            break;
        case 44:{
            int y=panel.rowTop(panel.row)+22;
            mouse(366,y);
            mouse(430,y,SDL_EVENT_MOUSE_MOTION);
            mouse(430,y,SDL_EVENT_MOUSE_BUTTON_UP);
            step=6;
            break;
        }
        case 6:
            check(ui::opt[ui::Lines]==40, "mouse drag");
            key(SDL_SCANCODE_ESCAPE);key(SDL_SCANCODE_HOME);
            for(int i=0;i<5;++i)key(down);
            key(right);key(right);key(SDL_SCANCODE_SPACE);
            break;
        case 7:
            check(panel.preview && ui::opt[ui::Brightness]==110,"preview");
            capture_menu("preview");
            key(SDL_SCANCODE_SPACE,false);
            key(SDL_SCANCODE_Q);key(down);
            break;
        case 8:
            check(!panel.preview && panel.id()==ui::StairCamera && stair_camera::level==stair_camera::Full,"Game step smoothing");
            capture_menu("stairs");
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            break;
        case 9:
            check(stair_camera::level==stair_camera::Off && !g_cfg.interp,"disable stair smoothing");
            key(right);key(SDL_SCANCODE_UP);
            break;
        case 10:
            check(stair_camera::level==stair_camera::Normal,"normal stair smoothing");
            check(panel.id()==ui::CameraDistance && !ui::opt[ui::CameraDistance],"distance after stairs");
            key(right);button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
            step=23;
            break;
        case 23:
            check(ui::opt[ui::CameraDistance]==(gpu::available()?2:0),"distance choice and software fallback");
            check(ui::opt[ui::Resolution]==(gpu::available()?4:0),"distance retains GPU scale");
            capture_menu("distance");
            key(SDL_SCANCODE_SPACE);
            break;
        case 24:
            check(panel.preview,"Game preview on camera options");
            key(SDL_SCANCODE_SPACE,false);
            key(SDL_SCANCODE_E);key(down);
            if(gpu::available()){
                key(SDL_SCANCODE_LEFT);key(SDL_SCANCODE_LEFT);key(SDL_SCANCODE_LEFT);
            }else{key(right);key(right);}
            key(down);
            step=22;
            break;
        case 22:
            check(panel.id()==ui::Resolution,"resolution row");
            capture_menu("video");
            if(SDL_strcmp(SDL_GetRendererName(renderer),"direct3d11")==0){
                check(ui::opt[ui::Aspect]==5 && ui::opt[ui::Resolution]==4 && gpu::available(),"4x widescreen selection");
                sat_note("PASS: GPU 4x widescreen from F1");
            } else {
                check(ui::opt[ui::Aspect]==2 && ui::opt[ui::Resolution]==0,"native fallback");
                sat_note("PASS: no D3D11, native fallback");
            }
            key(down);
            step=25;
            break;
        case 25:
            check(panel.id()==ui::MotionRate,"motion after resolution");
            key(right);
            break;
        case 26:
            check(ui::opt[ui::MotionRate]==int(gpu::available()),"60 FPS choice or software fallback");
            capture_menu("effects");
            key(down);key(down);key(down);
            break;
        case 27:
            check(panel.id()==ui::Transparency,"transparency after brightness");
            key(right);
            break;
        case 28:
            check(ui::opt[ui::Transparency]==int(gpu::available()),"true transparency and software fallback");
            capture_menu("transparency");
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            break;
        case 29:
            check(!ui::opt[ui::Transparency],"original mesh selection");
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            break;
        case 30:
            check(ui::opt[ui::Transparency]==int(gpu::available()),"gamepad transparency toggle");
            key(SDL_SCANCODE_Q);key(down);key(down);
            step=54;
            break;
        case 54:
            check(panel.id()==ui::HDDialogue && !ui::opt[ui::HDDialogue],"dialogue font row");
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            break;
        case 55:
            check(ui::opt[ui::HDDialogue] && ui::opt[ui::Resolution]==(gpu::available()?4:0),
                  "dialogue font works independently of internal resolution");
            capture_menu("dialogue");
            key(SDL_SCANCODE_E);key(SDL_SCANCODE_END);key(enter);
            key(down);key(down);key(down);
            break;
        case 56:
            check(panel.id()==ui::Crossings && world_view::connected,"connected scenery row");
            button(SDL_GAMEPAD_BUTTON_SOUTH);
            break;
        case 57:
            check(bool(ui::opt[ui::Crossings])==!gpu::available() && world_view::connected==!gpu::available(),"map transitions");
            button(SDL_GAMEPAD_BUTTON_DPAD_UP);
            break;
        case 58:
            check(world_view::fixDepth && world_view::continuousWater,"automatic corrections must stay enabled");
            check(panel.id()==ui::Colour && ui::opt[ui::Colour]==0,"original colours");
            button(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
            step=62;
            break;
        case 62:
            check(ui::opt[ui::Colour]==4,"soft colour preset");
            capture_menu("colours");
            key(down);key(down);
            key(SDL_SCANCODE_LEFT);
            break;
        case 63:
            check(panel.id()==ui::Backgrounds && bool(ui::opt[ui::Backgrounds])==!gpu::available(),"original background sampling");
            key(SDL_SCANCODE_ESCAPE);key(SDL_SCANCODE_UP);
            step=110;
            break;
        case 110:
            check(panel.id()==ui::HD2D && ui::opt.effects()==hd2d::Mix{},"legacy install keeps HD-2D off");
            capture_menu("hd2d-off");
            button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
            break;
        case 111:
            if(!gpu::available()){
                check(ui::opt[ui::HD2D]==hd2d::Off,"HD-2D software fallback");
                key(down);key(enter);key(SDL_SCANCODE_END);step=64;break;
            }
            check(ui::opt.effects()==hd2d::light,"HD-2D Light");
            key(SDL_SCANCODE_SPACE);
            key(down);
            key(right);
            break;
        case 112:
            check(panel.preview && panel.id()==ui::HD2D && ui::opt.effects()==hd2d::full,"HD-2D Full live preview");
            button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
            key(SDL_SCANCODE_SPACE,false);
            break;
        case 113:
            check(ui::opt[ui::HD2D]==hd2d::Custom && panel.size()==10,"HD-2D Custom link");
            key(down);key(enter);step=122;
            break;
        case 122:
            check(panel.page==ui::Panel::Effects && panel.id()==ui::HDFocus,"open effects");
            step=114;
            capture_menu("hd2d");
            for(int i=0;i<5;++i)key(down);
            key(SDL_SCANCODE_SPACE);key(right);key(SDL_SCANCODE_SPACE,false);
            break;
        case 114:
            check(panel.id()==ui::HDShading && ui::opt[ui::HDShading]==hd2d::full[hd2d::Shading]+5,"custom shading");
            key(SDL_SCANCODE_ESCAPE);key(SDL_SCANCODE_UP);key(right);
            break;
        case 115:
            check(ui::opt[ui::HD2D]==hd2d::Off && panel.row+2==panel.size() &&
                  panel.offset<=panel.limit(),"collapse to one row");
            key(SDL_SCANCODE_LEFT);
            break;
        case 116:
            check(ui::opt.effects()[hd2d::Shading]==hd2d::full[hd2d::Shading]+5,"Custom survives preset switches");
            key(right);key(down);key(enter);key(SDL_SCANCODE_END);
            step=64;
            break;
        case 64:
            check(panel.id()==ui::Renderer && !panel.folderRow(),"More video ends at Renderer");
            mouse(328,93);
            step=11;
            break;
        case 11:
            check(panel.tab==ui::Audio && !g_cfg.interp,"mouse tab");
            button(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
            button(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
            button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
            break;
        case 12:
            check(ui::opt[ui::Master]==90 && std::abs(SDL_GetAudioStreamGain(g_audio)-.9f)<.001f, "volume");
            capture_menu("audio");
            button(SDL_GAMEPAD_BUTTON_DPAD_DOWN); button(SDL_GAMEPAD_BUTTON_SOUTH);
            button(SDL_GAMEPAD_BUTTON_DPAD_DOWN); button(SDL_GAMEPAD_BUTTON_SOUTH);
            break;
        case 13:
            check(ui::opt[ui::Channels] && !SDL_GetAudioStreamGain(g_audio),"mono and mute");
            mouse(384,panel.bottom()+73);
            break;
        case 14:
            check(panel.armed && ui::opt[ui::Mute], "confirm reset before changing values");
            key(enter);
            button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
            break;
        case 15:
            check(panel.tab==ui::Video && !ui::opt[ui::Mute] && !ui::opt[ui::Channels] && ui::opt[ui::Master]==100,"reset tab");
            button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
            button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
            button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
            break;
        case 16:
            check(panel.tab==ui::States && panel.card==0,"open save tab");
            capture_menu("slots");
            if (SDL_getenv("DS_TEST_SEEDED")) {
                for (auto& slot:panel.slots)
                    check(slot[0].ready() && !slot[0].pixels.empty() && !slot[0].time.empty(),"legacy thumbnail");
            } else check(!panel.available(0,ui::Panel::Load),"empty slot");
            mouse(108,panel.actionY+panel.actionH+14);
            break;
        case 17:
            if (panel.armed) key(enter);
            break;
        case 18:
            check(panel.slots[0][0].ready() && !panel.slots[0][0].pixels.empty(),"new thumbnail");
            key(enter);
            break;
        case 19:
            check(panel.armed,"save requires confirmation");
            capture_menu("confirm");
            key(SDL_SCANCODE_ESCAPE);
            key(enter); key(enter);
            button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
            break;
        case 20:
            check(panel.row==ui::Panel::Backup && panel.slots[0][1].ready() && !panel.slots[0][1].pixels.empty(),"backup available");
            capture_menu("backup");
            key(SDL_SCANCODE_ESCAPE);key(SDL_SCANCODE_ESCAPE);
            step=123;
            break;
        case 123:
            check(menuOpen && panel.mode==ui::Panel::ConfirmQuit && !panel.quitSelected,"Escape defaults to Resume");
            capture_menu("quit");
            button(SDL_GAMEPAD_BUTTON_EAST);step=21;
            break;
        case 21: {
            check(!menuOpen && !SDL_AudioStreamDevicePaused(g_audio),"resume");
            ui::Options saved;
            saved.load(configPath);
            check(saved.values==ui::opt.values && saved.profiles==ui::opt.profiles &&
                  saved[ui::Filter]==2 && saved[ui::StairCamera]==stair_camera::Normal,"persistence");
            check(saved[ui::Resolution]==(gpu::available()?4:0),"persistent GPU settings");
            check(saved[ui::HDDialogue],"persistent dialogue font");
            check(saved[ui::Colour]==4,"persistent colour preset");
            check(bool(saved[ui::Crossings])==!gpu::available() && bool(saved[ui::Backgrounds])==!gpu::available() && world_view::fixDepth &&
                  world_view::continuousWater && !textureFilters.characters && !textureFilters.environments,
                  "map preferences, automatic corrections and retired filters");
            check(saved[ui::CameraDistance]==(gpu::available()?2:0),"persistent distance");
            check(saved.mapping(ui::Controller)[3]==ui::bindings::button(SDL_GAMEPAD_BUTTON_RIGHT_STICK) &&
                  saved.mapping(ui::Keyboard)[1]==SDL_SCANCODE_J,"both devices retained custom bindings");
            capture_menu("resumed");
            sat_note("PASS: F1, keyboard, mouse, gamepad, audio, pause, effects, stair levels, tab reset and reload");
            break;
        }
        default: check(false,"pause loop failed to exit");
        }
    }
    if (sat_vblanks()==target+70 && menuOpen && SDL_getenv("DS_TEST_BACKUP")) {
        check(panel.tab==ui::States && panel.card==1,"follow F6 on menu reopen");
        if (panel.row==ui::Panel::Load) {
            check(panel.slots[1][1].ready(),"F5 backup");
            button(SDL_GAMEPAD_BUTTON_DPAD_DOWN); button(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
            button(SDL_GAMEPAD_BUTTON_SOUTH);
        } else {
            check(panel.armed && panel.row==ui::Panel::Backup,"confirm backup");
            capture_menu("previous");
            confirm_delay();
            press_a(true);
        }
    }
    bool ok=SDL_RenderPresent(r);
    sampleBefore=SDL_GetTicksNS();
    return ok;
}
