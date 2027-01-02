#pragma once
#include <SDL3/SDL.h>
#include "checkpoint.h"
#include "bindings.h"
#include "hd2d.h"
#include <algorithm>
#include <array>
#include <string>

struct Frame;

namespace settings {
enum Tab { Game, Video, Audio, Controls, States, Tabs };
enum Option {
    Pause, Capture, RecordClip, Skip, StartupStyle,
    Fullscreen, Aspect, Filter, Lines, Brightness, StairCamera, CameraDistance, Sync, Resolution, MotionRate,
    Transparency, HDDialogue, Crossings, Colour, Backgrounds, HD2D,
    HDShading, HDRim, HDContact, HDOcclusion, HDLights, HDBloom, HDHaze, HDTone, HDFocus, HDVignette,
    Master, Disc, Channels, Mute, MuteAway, RecordAudio,
    Deadzone, KeyboardLayout, ControllerLayout,
    QuickSlot, PauseOnLoad, SaveProfile,
    // UI-only rows. Keep INI section boundaries independent of menu order.
    InactiveMode, Renderer, EditEffects, MoreVideo, TakeShot, ShotFolder, ClipFolder, Count
};
static_assert(Master-HDShading==hd2d::Count);
enum Kind { Toggle, Choices, Slider, Button };
struct Item {
    const char* key;
    const wchar_t *name, *hint;
    int initial;
    Kind kind = Toggle;
    int low = 0, high = 1;
    const wchar_t* values[8] = {};
};
extern const Item items[Count];
inline constexpr int first[Tabs+1] = {Pause, Fullscreen, Master, Deadzone, QuickSlot, InactiveMode};
inline constexpr const wchar_t* titles[] = {L"Game", L"Video", L"Audio", L"Controls", L"Save / Load"};

struct Options {
    std::array<int,Count> values;
    bindings::Profiles profiles;
    std::array<std::wstring,checkpoint::profile_count> names{};
    std::wstring profile() const;
    hd2d::Mix effects() const;
    Layout layout(Device d) const { return Layout(values[d==Keyboard?KeyboardLayout:ControllerLayout]); }
    bindings::Map& mapping(Device d) { return profiles.maps[d][layout(d)]; }
    bool recordShortcut() const {
        const auto& m=profiles.maps[Keyboard][layout(Keyboard)];
        return std::find(m.begin(),m.end(),int(SDL_SCANCODE_F8))==m.end();
    }
    int& operator[](Option id) { return values[id]; }
    int operator[](Option id) const { return values[id]; }
    Options();
    // While in software mode the renderer sees native values, but the user's
    // chosen GPU presentation is still available to the menu and launcher.
    static constexpr Option gpuOptions[]={Resolution,Aspect,CameraDistance,MotionRate,Transparency,HD2D};
    std::array<int,std::size(gpuOptions)> gpuPreferences{};
    int preferred(Option id) const;
    void use_software();
    void use_gpu();
    void load(const std::string& file);
    bool save(const std::string& file) const;
};
extern Options opt;
void banner(SDL_Renderer* r, int w, int h, const std::wstring& message);
void clear_banner();
bool draw_startup(SDL_Renderer* r,int w,int h,const Frame& frame);
bool at_title(const Frame& frame);
void clear_startup();

// Layout and hit testing use the same coordinates. The menu fits the output
// independently of the Saturn picture's geometry, including in fullscreen.
struct Panel {
    static constexpr int width = 656, inset = 26;
    static constexpr int tabX[Tabs+1]={26,138,250,362,488,630};
    static constexpr int tabY = 77, tabH = 48, rowY = 139, rowH = 44;
    static constexpr int slideL = 360, slideR = 534, left = 348, right = 598;
    static constexpr int settingH=38, cardY=rowY+settingH+8, cardW=196, cardStep=204, cardH=318;
    static constexpr int actionY=cardY+196, actionH=39;
    enum Action { Load, Save, Backup, SlotSetting, PauseSetting, ProfileSetting, Undo, Resume, None,
                  ToggleRecording, OpenRecordings, Screenshot, OpenScreenshots, Quit };
    static constexpr int settingsY=cardY+cardH;
    static constexpr bool stateOption(int i) { return i>=SlotSetting && i<Undo; }
    static constexpr int bottom() { return settingsY+2*settingH; }
    static constexpr int height() { return bottom()+119; }
    int card=0;
    Action command=None;
    checkpoint::Preview slots[3][2];
    void refresh(int which=-1);
    void focus(int slot,int action);
    bool available(int slot,int action) const;
    int tab = Game, row = 0, drag = -1;
    enum Page { Main, CapturePage, More, Effects, Shortcuts } page=Main;
    int parentRow=0, parentOffset=0;
    bool hasDiscAudio=true, casualWarning=false, quitSelected=false;
    const wchar_t* shotResult=nullptr;
    void open(Page child);
    void back();
    void auxiliary();
    bool controls() const { return tab==Controls && page==Main; }
    bool canPreview() const { return tab==Video || (tab==Game && page==Main); }
    bool disabled(Option option) const;
    const wchar_t* title() const;
    const wchar_t* resetLabel() const;
    int value(Option option) const;
    // The Controls device and preset stay visible above the scrolling rows.
    static constexpr int deviceRow=0, presetRow=1, deadzoneRow=2;
    int bindingRow() const { return deadzoneRow+int(device==Controller); }
    static constexpr int cellX=306,cellW=151, barX=612;
    Device device=Keyboard;
    int column=0;
    enum Mode { Browse, Listening, Conflict, Rename, ChooseProfile, ConfirmQuit } mode=Browse;
    static constexpr int profileY=rowY+74, profileH=70;
    static constexpr int quitX=(width-328)/2;
    static constexpr int quitY() { return height()/2+16; }
    int profileCursor=0;
    std::array<checkpoint::ProfileInfo,checkpoint::profile_count> profileInfo{};
    void startRename();
    bool canSwitch=false;
    std::wstring edit;
    bool rename(const SDL_Event& e);
    int duplicate=-1;
    bool reserved=false;
    bool ready[SDL_GAMEPAD_AXIS_COUNT]{};
    bool binding() const { return controls() && row>=bindingRow() && row<size(); }
    int slot() const { return (row-bindingRow())*2+column; }
    void listen(SDL_Gamepad* pad);
    void bind(int code);
    bool capture(const SDL_Event& e);
    void cancel();
    int offset=0;
    float grab=0, wheel=0;
    int start() const { return controls() ? bindingRow() : 0; }
    int listY() const { return rowY+(controls() ? start()*rowH+32 : 0); }
    // Short lists use the same body for two groups with inline help.
    // Longer lists automatically switch to the scrolling layout.
    bool grouped() const { return (tab==Game || tab==Audio || page==More) && size()<=6; }
    int secondGroup() const { return page==CapturePage ? 3 : tab==Audio ? 2 : 3; }
    int rowHeight() const {
        if(tab==States)return settingH;
        return grouped() ? (bottom()-rowY-80)/size() : rowH;
    }
    int rowTop(int i) const {
        if(tab==States)return i==ProfileSetting ? rowY : settingsY+(i-SlotSetting)*settingH;
        if(grouped())return rowY+(i<secondGroup()?40:80)+i*rowHeight();
        return listY()+(i-start()-offset)*rowH;
    }
    int visible() const { return std::min((bottom()-listY())/rowH,size()-start()); }
    int limit() const { return size()-start()-visible(); }
    int thumbH() const { return std::max(24,visible()*rowH*visible()/(size()-start())); }
    int thumbY() const { return listY()+(limit()?offset*(visible()*rowH-thumbH())/limit():0); }
    void reveal();
    void scroll(int delta);
    SDL_Scancode held=SDL_SCANCODE_UNKNOWN;
    SDL_Scancode capturedKey=SDL_SCANCODE_UNKNOWN;
    Uint64 repeatAt=0;
    void tick();
    int axisX = 0, axisY = 0;
    bool gamepad = false, preview = false, armed = false, dirty = true;
    bool failed = false;
    SDL_FRect rect{};
    SDL_Texture* texture = nullptr;
    struct Rows { const Option* options; int count; };
    Rows rows() const;
    int size() const;
    Option id(int i) const;
    Option id() const { return id(row); }
    bool effectsRow() const { return tab==Video && row<size() && (id()==HD2D || page==Effects); }
    bool recordRow() const { return page==CapturePage && row<size() && id()==RecordClip; }
    bool folderRow() const { return page==Main && tab==Game; }
    bool slider() const {
        if(controls())return device==Controller && row==deadzoneRow;
        return row<size() && tab!=States && page!=Shortcuts && items[id()].kind==Slider && !disabled(id());
    }
    void layout(int w, int h);
    void show(SDL_Renderer* r, int w, int h);
    void clear();
    void select(int t, int i);
    // Returns false when the user wants to resume the game.
    bool handle(const SDL_Event& event);
    bool move(SDL_Scancode key, bool shift = false);
    void adjust(int delta);
    bool pointer(float x, float y, bool click, bool remove=false);
    bool confirm();
    void dragTo(float x);
};
} // namespace settings
