// The game still produces an untouched Saturn frame. Filters operate on a
// separate upload buffer, with the F1 interface composited last at PC resolution.
#include "settings.h"
#include "checkpoint.h"
#include "stair_camera.h"
#include "gpu.h"
#include "gpu_scene.h"
#include "colour.h"
#include "world_view.h"
#include "dialogue.h"
#include "recording.h"
#include "achievements.h"
#include <cmath>
namespace ui = settings;
static SDL_Window* g_win;
static SDL_Gamepad* g_pad;
static SDL_Renderer* renderer;
static SDL_Texture *image;
// Keep the monitor and fixed-size video masks separate when their heights differ.
static struct ScanMask { SDL_Texture* texture; int rows; } scanMasks[2];
static SDL_Texture *enhanced;
static SDL_AudioStream* g_audio;
static uint16_t g_buttons, blocked;
static const Frame* g_last;
using Clock = std::chrono::steady_clock;
static Clock::time_point g_base;
static bool g_paced, inactive;
static ui::Panel panel;
static std::string configPath;
static bool menuOpen, needsSave, captureDisplay;
static gpu::TextureFilters textureFilters;
static bool resumePrompt;
static Uint64 toastUntil, confirmUntil, previewUntil;
static std::wstring toastText;
static void notice(std::wstring text, Uint64 duration=2700) {
    toastText=std::move(text);
    toastUntil=SDL_GetTicks()+duration;
}
static void events(bool loaded);
static void audio_silence(int frames);
static void save_shot();
extern void ds_offset_clock(int64_t ns);
extern void ds_limit_queue(SDL_Renderer*);
extern bool ds_open_recordings(const std::string&);
extern bool ds_open_screenshots(const std::string&);
static std::string recording_root() { return g_cfg.out=="saves" ? "." : g_cfg.out; }

bool host_wants_frame() { return g_win && !checkpoint::loading; }

static void audio_gain() {
    bool silent = ui::opt[ui::Mute] || (inactive && ui::opt[ui::MuteAway]);
    if (g_audio) SDL_SetAudioStreamGain(g_audio, silent ? 0.f : ui::opt[ui::Master] * .01f);
}

static void sync_display() {
    if (!SDL_SetRenderVSync(renderer, ui::opt[ui::Sync])) {
        int actual = 0;
        SDL_GetRenderVSync(renderer, &actual);
        ui::opt[ui::Sync] = actual != 0;
        sat_note("VSync unavailable: %s", SDL_GetError());
    }
}

static int requestedBorder;
static float requestedRatio;
static void frame_view(){
    // 21:9 panels include both 2560x1080 and 3440x1440. Match the
    // monitor within that family while keeping the mesh phase centred.
    int aspect=ui::opt[ui::Aspect];
    int across=aspect==7 ? 32 : aspect==6 ? 21 : 16, down=9;
    if(aspect==6){
        int w,h;
        if(SDL_GetCurrentRenderOutputSize(renderer,&w,&h) && h>0){
            float ratio=float(w)/h;
            if(ratio>=2.3f && ratio<=2.45f){across=w;down=h;}
        }
    }
    requestedRatio=float(across)/down;
    requestedBorder=aspect<5 ? 0 : gpu::wideMargin(across,down);
    gpu::set_margin(requestedBorder);
}

static int visible_border(){
    if(!enhanced)return 0;
    return (enhanced->w*240/enhanced->h-352)/2;
}

static void setup_gpu() {
    world_view::connected=ui::opt[ui::Crossings]!=0;
    gpu::set_backgrounds(ui::opt[ui::Backgrounds]!=0);
    gpu::configure(renderer,ui::opt[ui::Resolution]!=0);
    if(ui::opt[ui::Resolution] && !gpu::available()) {
        notice(L"Direct3D 11 unavailable. Using native graphics.",4000);
        ui::opt.use_software();
        if(panel.tab==ui::Video){
            if(panel.page==ui::Panel::Effects)panel.back();
            panel.row=std::min(panel.row,panel.size()-1);
            panel.drag=-1;
            panel.reveal();
        }
    }
    frame_view();
}

bool host_open() {
    if (g_cfg.headless) return checkpoint::begin();
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        sat_note("SDL initialization error: %s", SDL_GetError());
        return false;
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) sat_note("Audio unavailable: %s", SDL_GetError());
    configPath = g_cfg.out == "saves" ? "settings.ini" : g_cfg.out + "/settings.ini";
    ui::opt.load(configPath);
    CdTrack tracks[2]{};
    panel.hasDiscAudio=cdrom_tracks(tracks,2)>1 && tracks[1].ctrladr==1;
    stair_camera::set_level(stair_camera::Level(ui::opt[ui::StairCamera]));
    if (checkpoint::loading) ui::opt[ui::QuickSlot]=checkpoint::slot-1;
    else checkpoint::slot=ui::opt[ui::QuickSlot]+1;
    if (!checkpoint::begin()) return false;
    if (g_cfg.fullscreen) ui::opt[ui::Fullscreen] = 1;
    int scale = std::clamp(g_cfg.scale, 1, 10);
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (ui::opt[ui::Fullscreen]) flags |= SDL_WINDOW_FULLSCREEN;
    if (SDL_getenv("DS_TEST_WINDOW") || checkpoint::loading) flags |= SDL_WINDOW_HIDDEN;
    g_win = SDL_CreateWindow("Dark Savior", 320 * scale, 240 * scale, flags);
    if (g_win && !SDL_getenv("SDL_RENDER_DRIVER"))renderer=SDL_CreateRenderer(g_win,"direct3d11");
    if (!g_win || (!renderer && !(renderer = SDL_CreateRenderer(g_win, nullptr)))) {
        sat_note("SDL window error: %s", SDL_GetError());
        return false;
    }
    SDL_SetWindowMinimumSize(g_win, 320, 240);
    ds_limit_queue(renderer);
    setup_gpu();
    sync_display();
    sat_note("SDL renderer: %s", SDL_GetRendererName(renderer));
    g_base = Clock::now();
    g_paced = !g_cfg.realtime;
    return true;
}

// For each pixel, copy a matching pair of neighbours into the corner that
// they share. Opposing matches indicate a straight edge or a solid area.
static void scale2x(const Frame& f, uint32_t* out) {
    int w = f.w;
    for (int y = 0; y < f.h; ++y) {
        auto row = f.px.data() + y*w;
        auto up = y ? row-w : row, down = y+1 < f.h ? row+w : row;
        for (int x = 0; x < w; ++x) {
            auto e = row[x], a = up[x], b = down[x];
            auto l = x ? row[x-1] : e, r = x+1 < w ? row[x+1] : e;
            bool corner = a != b && l != r;
            out[2*x] = corner && a == l ? l : e;
            out[2*x+1] = corner && a == r ? r : e;
            out[2*x+2*w] = corner && b == l ? l : e;
            out[2*x+2*w+1] = corner && b == r ? r : e;
        }
        out += 4*w;
    }
}

static void upload(const Frame& original) {
    dialogue::upload(renderer,original,ui::opt[ui::HDDialogue]!=0);
    enhanced=gpu::present(ui::opt[ui::Resolution],requestedBorder,
                          ui::opt[ui::Brightness],ui::opt[ui::Filter],ui::opt[ui::CameraDistance],
                          ui::opt[ui::MotionRate]!=0,ui::opt[ui::Transparency]!=0,
                          textureFilters,ui::opt[ui::Colour],ui::opt.effects());
    if(enhanced)return;
    if(ui::opt[ui::Resolution] && !gpu::available())setup_gpu();
    const Frame& f=dialogue::native(original);
    const bool smoothEdges = ui::opt[ui::Filter] == 2;
    int w = f.w * (smoothEdges ? 2 : 1), h = f.h * (smoothEdges ? 2 : 1);
    if (!image || image->w != w || image->h != h) {
        if (image) SDL_DestroyTexture(image);
        image = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!image) sat_fatal("SDL texture error: %s", SDL_GetError());
    }
    SDL_SetTextureScaleMode(image, ui::opt[ui::Filter] == 1 ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    const uint32_t* pixels = f.px.data();
    int light = ui::opt[ui::Brightness];
    if (smoothEdges || light != 100 || ui::opt[ui::Colour]) {
        static std::vector<uint32_t> adjusted;
        adjusted.resize(w*h);
        if (smoothEdges) { scale2x(f, adjusted.data()); pixels = adjusted.data(); }
        if(ui::opt[ui::Colour]){
            auto& mix=colour::preset(ui::opt[ui::Colour]);
            for(int i=0;i<w*h;++i)adjusted[i]=mix.apply(pixels[i]);
            pixels=adjusted.data();
        }
        if (light != 100) {
            uint32_t lut[256];
            for (int v = 0; v < 256; ++v) lut[v] = std::min(255, (v*light+50)/100);
            for (int i = 0; i < w*h; ++i) {
                auto p = pixels[i];
                adjusted[i] = (lut[(p>>16)&255]<<16) | (lut[(p>>8)&255]<<8) | lut[p&255];
            }
        }
        pixels = adjusted.data();
    }
    if (!SDL_UpdateTexture(image, nullptr, pixels, w*4)) sat_fatal("SDL upload error: %s", SDL_GetError());
}

static SDL_FRect picture(int w, int h, const Frame& f) {
    float width = float(w), height = float(h);
    int aspect = ui::opt[ui::Aspect];
    if (aspect == 0 || aspect == 1 || (aspect>=5 && !enhanced)) {
        width = std::min(float(w), h * (4.f/3));
        height = width * .75f;
        if (!aspect) height *= float(f.h) / (f.h > 256 ? 480 : 240);
    } else if (aspect>=5) {
        // Keep the entire original 4:3 rectangle at its original scale.
        // A paused F1 preview may still have a narrower background.
        const float fullRatio=float(352+2*visible_border())/gpu::columnsPerAspect;
        height=std::min(height,width/std::min(requestedRatio,fullRatio));
        width=height*fullRatio;
    } else if (aspect == 2 || aspect == 3) {
        float scale = std::min(width/f.w, height/f.h);
        if (aspect == 3 && scale >= 1) scale = std::floor(scale);
        width = scale*f.w;
        height = scale*f.h;
    }
    return {(w-width)/2, (h-height)/2, width, height};
}

static void scanlines(const SDL_FRect& area, int rows) {
    int level = ui::opt[ui::Lines];
    int h = int(std::round(area.h));
    if (!level || h < rows*2) return;
    auto& [scan,previousRows]=scanMasks[SDL_GetRenderTarget(renderer)!=nullptr];
    if (!scan || scan->h != h || previousRows != rows) {
        if (scan) SDL_DestroyTexture(scan);
        scan = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 1, h);
        if (!scan) return;
        previousRows = rows;
        std::vector<uint32_t> mask(h);
        for (int y = 0; y < h; ++y) {
            float phase = float(y*rows)/h;
            mask[y] = uint32_t(255 * std::pow(std::abs(2*(phase-std::floor(phase))-1), 2)) << 24;
        }
        SDL_UpdateTexture(scan, nullptr, mask.data(), 4);
        SDL_SetTextureBlendMode(scan, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(scan, SDL_SCALEMODE_NEAREST);
    }
    SDL_SetTextureAlphaMod(scan, Uint8(level*255/100));
    SDL_RenderTexture(renderer, scan, nullptr, &area);
}

static void draw_picture(const SDL_FRect& area) {
    if(enhanced && ui::opt[ui::Aspect]>=5){
        // Clip just the rounding surplus. Dialogue and texture inspection
        // use the untrimmed rectangle so their native coordinates still line up.
        const float visible=std::min(area.w,area.h*requestedRatio);
        const float src=enhanced->w*(visible/area.w);
        const SDL_FRect from{(enhanced->w-src)*.5f,0,src,float(enhanced->h)};
        const SDL_FRect to{area.x+(area.w-visible)*.5f,area.y,visible,area.h};
        SDL_RenderTexture(renderer,enhanced,&from,&to);
    }else SDL_RenderTexture(renderer, enhanced?enhanced:image, nullptr, &area);
    dialogue::draw(renderer,area,visible_border(),ui::opt[ui::Brightness],ui::opt[ui::Colour]);
}

static void draw_game(int w,int h) {
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if(!ui::draw_startup(renderer,w,h,*g_last)){
        auto area=picture(w,h,*g_last);
        draw_picture(area);
        scanlines(area, g_last->h);
    }
}

static bool save_display(bool original=false) {
    auto path=g_cfg.out+(original?"/shot-":"/display-")+std::to_string(sat_vblanks())+".png";
    // SDL only reads these pixels before the temporary wrapper is destroyed.
    SDL_Surface* surface=original ?
        SDL_CreateSurfaceFrom(g_last->w,g_last->h,SDL_PIXELFORMAT_XRGB8888,
                              const_cast<uint32_t*>(g_last->px.data()),g_last->w*4) :
        SDL_RenderReadPixels(renderer,nullptr);
    bool saved=surface && SDL_SavePNG(surface,path.c_str());
    if(saved)sat_note("picture saved: %s",path.c_str());
    else sat_note("Cannot save picture: %s",SDL_GetError());
    if(surface)SDL_DestroySurface(surface);
    return saved;
}
static void capture_paused_game() {
    const bool original=!ui::opt[ui::Capture];
    int w,h;
    bool ok=original || (SDL_GetCurrentRenderOutputSize(renderer,&w,&h) && w>0 && h>0);
    if(ok && !original)draw_game(w,h);
    panel.shotResult=ok && save_display(original)?L"Screenshot saved.":L"Could not save screenshot.";
    panel.dirty=true;
}
static void draw_display() {
    int w, h;
    if (!SDL_GetCurrentRenderOutputSize(renderer, &w, &h) || w <= 0 || h <= 0) return;
    draw_game(w,h);
    if (menuOpen && !panel.preview) panel.show(renderer, w, h);
    if (resumePrompt || SDL_GetTicks()<toastUntil)
        ui::banner(renderer,w,h,toastText);
    else if(menuOpen && panel.preview && panel.effectsRow() && !captureDisplay && SDL_GetTicks()<previewUntil){
        const auto& item=ui::items[panel.id()];
        int value=ui::opt[panel.id()];
        const std::wstring setting=panel.slider()?std::to_wstring(value)+L"%":item.values[value];
        ui::banner(renderer,w,h,std::wstring(item.name)+L"   \u00b7   "+setting);
    }
    if (captureDisplay) {
        save_display();
        captureDisplay=false;
    }
    if(!menuOpen)recording::indicator(renderer,w,h);
    SDL_RenderPresent(renderer);
}

void host_present(const Frame& frame) {
    if (!g_win || checkpoint::loading) return;
    g_last = &frame;
    const bool loaded=checkpoint::just_loaded;
    if (loaded) {
        checkpoint::just_loaded=false;
        // Keep the host devices. Discard only data derived from the old
        // timeline before the first upload, including any queued samples.
        gpu::reset();
        dialogue::begin(false);
        if(world_view::enabled && frame.w==352 && frame.h==240 && gpu::restore_held()){
            Frame held;
            vdp2_compose(held);
        }
        ui::clear_startup();
        confirmUntil=0;
        captureDisplay=false;
        const auto source=checkpoint::source;
        const bool failed=source==checkpoint::Source::Recovery;
        if (!failed) {
            menuOpen=false;
            panel.clear();
        }
        resumePrompt=!failed && ui::opt[ui::PauseOnLoad];
        auto message=std::wstring(source==checkpoint::Source::Backup ? L"Backup " : L"Slot ")+
                     std::to_wstring(checkpoint::slot)+L" loaded";
        if (source==checkpoint::Source::Undo) message=L"Load undone";
        if (failed) message=L"State rejected. Current game kept.";
        if (resumePrompt) message+=ui::opt.recordShortcut()
            ? L"   \u00b7   Space/A play   \u00b7   F8 record" : L"   \u00b7   Space or A to resume";
        notice(std::move(message),resumePrompt ? 0 : failed ? 2700 : 1200);
        if (g_audio) {
            SDL_ClearAudioStream(g_audio);
            audio_silence(2205);
        }
    }
    upload(frame);
    if (loaded) {
        // Only a direct command-line launch starts with a hidden window.
        if ((SDL_GetWindowFlags(g_win)&SDL_WINDOW_HIDDEN) && !SDL_getenv("DS_TEST_WINDOW")) {
            SDL_ShowWindow(g_win);
            SDL_RaiseWindow(g_win);
        }
        g_base = Clock::now() - std::chrono::nanoseconds(sat_now());
    }
    events(loaded);
    if (!menuOpen && !resumePrompt && SDL_GetTicks()>=toastUntil) {
        if (const auto title=achievements::next_notice())
            notice(std::wstring(L"Achievement test   \u00b7   ")+title,3000);
    }
    // One clean video frame per guest field. Paused redraws, F12 and the
    // PC interface never advance or appear in a recording.
    if(recording::active)recording::video(renderer,draw_game);
    draw_display();
}
