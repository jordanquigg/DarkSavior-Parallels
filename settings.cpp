#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "settings.h"
#include "stair_camera.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>

extern bool ds_commit_save(const char*, const char*);

namespace settings {
const Item items[Count] = {
    {"pause_inactive", L"Pause when inactive", L"Stop the game and its timers when you switch windows.", 1},
    {"screenshot", L"F12 screenshots", L"Save the original frame or the full display with video effects.", 0,
        Choices, 0, 1, {L"Original", L"As displayed"}},
    {"skip_intro", L"Skip opening movie", L"Go straight to the title sequence on the next launch.", 0},
    {"startup_style", L"Startup style", L"Choose the original title and file menu or the PC redesign.", 1,
        Choices, 0, 1, {L"Original", L"Parallels"}},
    {"fullscreen", L"Display mode", L"Switch with F11 or Alt + Enter. Drag a window edge to resize.", 0,
        Choices, 0, 1, {L"Windowed", L"Fullscreen"}},
    {"aspect", L"Aspect ratio", L"Widescreen extends 3D scenes. Movies keep their original framing.", 0,
        Choices, 0, 7, {L"Original NTSC", L"4:3", L"Square pixels", L"Integer scale", L"Stretch", L"Widescreen 16:9",
            L"Ultrawide 21:9", L"Ultrawide 32:9"}},
    {"filter", L"Pixel filter", L"Scale2x smooths pixel edges while keeping solid colours crisp.", 0,
        Choices, 0, 2, {L"Sharp", L"Smooth", L"Scale2x"}},
    {"scanlines", L"CRT scanlines", L"Darken the spaces between scan lines on larger displays.", 0, Slider, 0, 100},
    {"brightness", L"Brightness", L"Adjust the game picture. The original brightness is 100%.", 100, Slider, 50, 150},
    {"stair_smoothing", L"Stair camera smoothing", L"Full rises evenly. Normal catches up sooner. Jumps stay quick.",
        stair_camera::Full, Choices, stair_camera::Off, stair_camera::Full, {L"Off", L"Normal", L"Full"}},
    {"camera_distance", L"Camera distance", L"Show more of the level while exploring. Fights stay close.", 0,
        Choices, 0, 4, {L"Original", L"+10%", L"+15%", L"+20%", L"+25%"}},
    {"vsync", L"Vertical sync", L"Off favours fast input. Turn on to reduce screen tearing.", 0},
    {"internal_resolution", L"Internal resolution", L"GPU sharpens 3D scenery. Software uses the original screen width.", 0,
        Choices, 0, 4, {L"Software 1x", L"GPU 1x", L"GPU 2x", L"GPU 3x", L"GPU 4x"}},
    {"motion_rate", L"3D motion", L"60 FPS smooths movement on the GPU. Game speed stays the same.",
        0, Choices, 0, 1, {L"Original", L"60 FPS"}},
    {"true_transparency", L"True transparency", L"Blend reflections, glass and lights. Off keeps the checkerboard.", 0},
    {"hd_dialogue", L"HD dialogue font", L"Use MFB Oldstyle for dialogue and choices. Off keeps the original.", 0},
    {"map_crossings", L"Connected scenery", L"Show adjacent scenery on the GPU. Takes effect when you resume.", 1},
    {"colour_preset", L"Colour preset", L"Adjust the game colours. Original leaves the palette unchanged.", 0,
        Choices, 0, 4, {L"Original", L"Warm", L"Cool", L"Vivid", L"Soft"}},
    {"smooth_backgrounds", L"Smooth backgrounds", L"Smooth lava, water and mist at GPU resolution. Linked water stays on.", 1},
    {"hd2d", L"HD-2D", L"Hold preview and tap left or right to compare. Custom opens sliders.", hd2d::Off,
        Choices, hd2d::Off, hd2d::Custom, {L"Off", L"Light", L"Full", L"Custom"}},
    {"hd2d_shading", L"Soft lighting", L"Light characters and angled scenery from above and to the left.", hd2d::full[hd2d::Shading], Slider, 0, 100},
    {"hd2d_rim", L"Rim light", L"Pick out the sunlit edges inside character silhouettes.", hd2d::full[hd2d::Rim], Slider, 0, 100},
    {"hd2d_contact", L"Soft shadows", L"Adjust soft character shadows. Zero restores the original artwork.", hd2d::full[hd2d::Contact], Slider, 0, 100},
    {"hd2d_occlusion", L"Ambient occlusion", L"Shade creases where nearby 3D surfaces meet during exploration.", hd2d::full[hd2d::Occlusion], Slider, 0, 100},
    {"hd2d_lights", L"Local lights", L"Adjust halos and light cast by lamps, flames and neon signs.", hd2d::full[hd2d::Lights], Slider, 0, 100},
    {"hd2d_bloom", L"Bloom", L"Let bright scenery cast a soft glow onto its surroundings.", hd2d::full[hd2d::Bloom], Slider, 0, 100},
    {"hd2d_haze", L"Distance haze", L"Fade distant scenery into the air behind Garian as you explore.", hd2d::full[hd2d::Haze], Slider, 0, 100},
    {"hd2d_tone", L"Colour grading", L"Cool the shadows and warm the highlights in the scene.", hd2d::full[hd2d::Tone], Slider, 0, 100},
    {"hd2d_focus", L"Depth of field", L"Soften distant scenery in all 3D scenes. Characters stay sharp.", hd2d::full[hd2d::Focus], Slider, 0, 100},
    {"hd2d_vignette", L"Vignette", L"Shade the outer corners of the scene.", hd2d::full[hd2d::Vignette], Slider, 0, 100},
    {"texture_pack", L"Use texture pack", L"Replace game art with PNGs from Textures. Shift+F12 saves a guide.", 0},
    {"volume", L"Master volume", L"Adjust the volume of all game audio.", 100, Slider, 0, 100},
    {"cd_volume", L"CD audio volume", L"Controls the separate audio track when playing from a CUE.", 100, Slider, 0, 100},
    {"mono", L"Output", L"Mono combines both sound channels and plays them on both sides.", 0,
        Choices, 0, 1, {L"Stereo", L"Mono"}},
    {"mute", L"Mute all audio", L"Silence the game without changing the volume settings.", 0},
    {"mute_inactive", L"Mute when inactive", L"Silence background play when automatic pause is off.", 1},
    {"deadzone", L"Stick dead zone", L"Lower for quicker movement. Raise it if a stick drifts.", 30, Slider, 10, 90},
    {"keyboard_layout", L"Keyboard layout", L"", ModernLayout, Choices, OriginalLayout, ModernLayout},
    {"controller_layout", L"Controller layout", L"", ModernLayout, Choices, OriginalLayout, ModernLayout},
    {"quick_slot", L"Save state slot", L"F5 saves here. F6 changes slot. Press F9 twice to load.", 0,
        Choices, 0, 2, {L"Slot 1", L"Slot 2", L"Slot 3"}},
    {"pause_on_load", L"Pause after loading", L"Wait for A, Space, Enter or a click before resuming a loaded state.", 0},
    {"save_profile", L"Save profile", L"Left / Right switches files. Enter or A renames this profile.", 0,
        Choices, 0, checkpoint::profile_count-1}
};

Options opt;
namespace {
// Labels never form part of a path. The numeric profile is permanent,
// even when a name changes, is cleared, or matches a different name.
constexpr int maxName=16;
std::wstring decode_name(const std::string& value){
    if(value.empty() || value.size()>256)return {};
    wchar_t text[256];
    const int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),int(value.size()),text,256);
    std::wstring name;
    for(int i=0;i<count && name.size()<maxName;++i){
        if(text[i]>=32 && text[i]!=127)name+=text[i];
    }
    if(!name.empty() && IS_HIGH_SURROGATE(name.back()))name.pop_back();
    return name;
}
std::string encode_name(const std::wstring& name){
    char text[4*maxName];
    int n=WideCharToMultiByte(CP_UTF8,0,name.data(),int(name.size()),text,sizeof text,nullptr,nullptr);
    return std::string(text,n);
}
}
std::wstring Options::profile() const{
    int id=values[SaveProfile];
    auto number=std::to_wstring(id+1);
    if(names[id].empty())return id?L"Profile "+number:L"1   Default";
    return number+L"   "+names[id];
}
Options::Options() {
    for (int i = 0; i < Count; ++i) values[i] = items[i].initial;
}
void Options::load(const std::string& path) {
    *this=Options{};
    std::ifstream file(path);
    std::string line;
    std::map<std::string,std::string> entries;
    bool hasLayout=false, hasSmoothing=false, hasMotion=false, hasTransparency=false;
    while (std::getline(file, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        entries[line.substr(0,eq)]=line.substr(eq+1);
        int value;
        const char* end = line.data() + line.size();
        auto result = std::from_chars(line.data() + eq + 1, end, value);
        if (result.ec != std::errc{} || result.ptr != end) continue;
        // Saved choices from the earlier toggle use the same 0/1 ordering.
        if (!hasLayout && line.compare(0,eq,"xbox_actions")==0 && (value==0 || value==1))
            values[ControllerLayout]=value;
        if (!hasSmoothing && line.compare(0,eq,"stair_camera")==0 && (value==0 || value==1))
            values[StairCamera]=value ? stair_camera::Full : stair_camera::Off;
        // Former Inspect mode also loaded replacements. Guide capture is
        // now a one-shot command, independent of the player's pack choice.
        if (line.compare(0,eq,"texture_pack")==0 && value==2) value=1;
        for (int i = 0; i < Count; ++i) {
            const auto& item = items[i];
            if (line.compare(0, eq, item.key) == 0 && value >= item.low && value <= item.high) {
                values[i] = value;
                if (i==ControllerLayout) hasLayout=true;
                if (i==StairCamera) hasSmoothing=true;
                if (i==MotionRate) hasMotion=true;
                if (i==Transparency) hasTransparency=true;
            }
        }
    }
    // Previous players always used Saturn keys, even with a Modern pad.
    // Apply the old swap once, to the bindings the player actually used.
    if(!entries.count("keyboard_layout") && (entries.count("swap_ab") || hasLayout || entries.count("xbox_actions"))){
        values[KeyboardLayout]=OriginalLayout;
        if(entries["swap_ab"]=="1"){
            for(auto d:{Keyboard,Controller})if(layout(d)==OriginalLayout){
                auto& m=mapping(d);
                std::swap(m[bindings::South*2],m[bindings::East*2]);
            }
        }
    }
    // The first player with local lighting saved the old Light under 1.
    // Carry that look forward once, leaving all user slider values intact.
    if(!entries.count("hd2d_revision") && entries.count("hd2d_lights") && values[HD2D]==hd2d::Light)
        values[HD2D]=hd2d::Full;
    profiles.load(entries);
    for(int i=0;i<checkpoint::profile_count;++i)
        names[i]=decode_name(entries["profile_name_"+std::to_string(i+1)]);
    if((values[Aspect]>=5 || values[CameraDistance] || values[MotionRate] || values[Transparency] || values[Textures] || values[HD2D])
       && !values[Resolution])values[Resolution]=1;
    if(!hasMotion && values[Resolution])values[MotionRate]=1;
    if(!hasTransparency && values[Resolution])values[Transparency]=1;
}
hd2d::Mix Options::effects() const {
    if(values[HD2D]==hd2d::Light)return hd2d::light;
    if(values[HD2D]==hd2d::Full)return hd2d::full;
    hd2d::Mix mix{};
    if(values[HD2D]==hd2d::Custom)std::copy_n(values.begin()+HDShading,mix.size(),mix.begin());
    return mix;
}
bool Options::save(const std::string& path) const {
    const auto stage = path + ".tmp";
    std::ofstream file(stage, std::ios::trunc);
    if (!file) return false;
    const char* groups[Tabs] = {"Game", "Video", "Audio", "Controls", "Saves"};
    for (int t = 0; t < Tabs; ++t) {
        file << '[' << groups[t] << "]\n";
        if (t==Video) file<<"hd2d_revision=2\n";
        for (int i = first[t]; i < first[t+1]; ++i) file << items[i].key << '=' << values[i] << '\n';
        if (t==Controls) profiles.save(file);
    }
    file<<"[Save profiles]\n";
    for(int i=0;i<checkpoint::profile_count;++i)
        file<<"profile_name_"<<i+1<<'='<<encode_name(names[i])<<'\n';
    file.close();
    return bool(file) && ds_commit_save(stage.c_str(), path.c_str());
}

void Panel::refresh(int which) {
    for (int n=0;n<3;++n) if (which<0 || which==n)
        for (int b=0;b<2;++b) slots[n][b]=checkpoint::inspect(n+1,b!=0);
    dirty=true;
    armed=false;
}
bool Panel::available(int n,int action) const {
    if (action==Resume || stateOption(action)) return true;
    if (action==Undo) return checkpoint::can_undo();
    if (action==Save) return slots[n][0].status!=checkpoint::Status::Incompatible &&
                              slots[n][0].status!=checkpoint::Status::Unreadable;
    return slots[n][action==Backup].ready();
}
void Panel::focus(int n,int action) {
    if (card==n && row==action) return;
    card=n;
    row=action;
    dirty=true;
    armed=false;
}
void Panel::cancel(){
    mode=Browse;
    duplicate=-1;
    reserved=armed=false;
    held=SDL_SCANCODE_UNKNOWN;
    drag=-1;
    dirty=true;
}
void Panel::listen(SDL_Gamepad* pad){
    // A stick used to navigate has to return to centre before it can bind.
    for(int i=0;i<SDL_GAMEPAD_AXIS_COUNT;++i)
        ready[i]=!pad || std::abs(int(SDL_GetGamepadAxis(pad,SDL_GamepadAxis(i))))<10000;
    held=SDL_SCANCODE_UNKNOWN;
    reserved=false;
    dirty=true;
}
void Panel::bind(int code){
    if(!binding())return;
    auto& m=opt.mapping(device);
    if(code){
        if(!bindings::allowed(device,code)){reserved=dirty=true;return;}
        auto it=std::find(m.begin(),m.end(),code);
        if(it!=m.end() && it!=m.begin()+slot()){
            duplicate=int(it-m.begin());
            mode=Conflict;
            dirty=true;
            return;
        }
    }
    m[slot()]=code;
    cancel();
}
bool Panel::rename(const SDL_Event& e){
    bool commit=false;
    if(e.type==SDL_EVENT_TEXT_INPUT && e.text.text){
        edit+=decode_name(e.text.text);
        if(edit.size()>maxName)edit.resize(maxName);
        if(!edit.empty() && IS_HIGH_SURROGATE(edit.back()))edit.pop_back();
    }else if(e.type==SDL_EVENT_KEY_DOWN){
        auto key=e.key.scancode;
        if(key==SDL_SCANCODE_ESCAPE || key==SDL_SCANCODE_F1)cancel();
        if(key==SDL_SCANCODE_DELETE)edit.clear();
        if(key==SDL_SCANCODE_BACKSPACE && !edit.empty()){
            edit.pop_back();
            if(!edit.empty() && IS_HIGH_SURROGATE(edit.back()))edit.pop_back();
        }
        commit=!e.key.repeat && (key==SDL_SCANCODE_RETURN || key==SDL_SCANCODE_KP_ENTER);
    }else if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN){
        if(e.gbutton.button==SDL_GAMEPAD_BUTTON_EAST || e.gbutton.button==SDL_GAMEPAD_BUTTON_BACK)cancel();
        commit=e.gbutton.button==SDL_GAMEPAD_BUTTON_SOUTH;
    }else if(e.type==SDL_EVENT_MOUSE_BUTTON_DOWN && rect.w>0 && rect.h>0){
        float x=(e.button.x-rect.x)*width/rect.w,y=(e.button.y-rect.y)*height()/rect.h;
        if(y>=bottom()+54 && y<bottom()+96){
            if(x>=333 && x<474)commit=true;
            if(x>=490 && x<630)cancel();
        }
    }else return true;
    if(commit){
        auto start=edit.find_first_not_of(L' ');
        opt.names[opt[SaveProfile]]=start==edit.npos ? L"" : edit.substr(start,edit.find_last_not_of(L' ')-start+1);
        cancel();
    }
    dirty=true;
    return true;
}
bool Panel::capture(const SDL_Event& e){
    if(mode==Rename)return rename(e);
    if(e.type==SDL_EVENT_KEY_DOWN){
        if(e.key.repeat)return true;
        auto key=e.key.scancode;
        if(mode==Listening)capturedKey=key;
        if(key==SDL_SCANCODE_ESCAPE || key==SDL_SCANCODE_F1){cancel();return true;}
        if(mode==Conflict){
            if(key==SDL_SCANCODE_RETURN || key==SDL_SCANCODE_KP_ENTER || key==SDL_SCANCODE_Z)confirm();
            else if(key==SDL_SCANCODE_X)cancel();
        }else if(device==Keyboard){
            if(key==SDL_SCANCODE_RETURN && (e.key.mod&SDL_KMOD_ALT))reserved=dirty=true;
            else bind(key);
        }
    }else if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN){
        int b=e.gbutton.button;
        if(b==SDL_GAMEPAD_BUTTON_BACK)cancel();
        else if(mode==Conflict){
            if(b==SDL_GAMEPAD_BUTTON_SOUTH)confirm();
            else if(b==SDL_GAMEPAD_BUTTON_EAST)cancel();
        }else if(device==Controller)bind(bindings::button(b));
    }else if(e.type==SDL_EVENT_GAMEPAD_AXIS_MOTION && device==Controller && mode==Listening){
        int a=e.gaxis.axis,v=e.gaxis.value;
        if(a<SDL_GAMEPAD_AXIS_COUNT){
            if(std::abs(v)<10000)ready[a]=true;
            if(ready[a] && std::abs(v)>22000)bind(bindings::axis(a,v>0));
        }
    }else if(e.type==SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button==SDL_BUTTON_RIGHT)cancel();
    else if(e.type==SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button==SDL_BUTTON_LEFT && rect.w>0 && rect.h>0){
        float x=(e.button.x-rect.x)*width/rect.w,y=(e.button.y-rect.y)*height()/rect.h;
        if(y>=bottom()+54 && y<bottom()+96){
            if(x>=490 && x<630)cancel();
            else if(x>=333 && x<473){
                if(mode==Conflict)confirm();
                else bind(0);
            }
        }
    }
    return true;
}
void Panel::reveal(){
    if(tab==States)return;
    int old=offset;
    if(row<start())offset=0;
    else if(row<size())offset=std::clamp(offset,row-start()-visible()+1,row-start());
    offset=std::clamp(offset,0,limit());
    if(old!=offset)dirty=true;
}
void Panel::scroll(int delta){
    if(tab==States || !limit())return;
    int next=std::clamp(offset+delta,0,limit());
    if(next==offset)return;
    offset=next;
    row=std::clamp(row,start()+offset,start()+offset+visible()-1);
    armed=false;
    dirty=true;
}
void Panel::select(int t, int i) {
    if (t==States) {
        if (tab!=States) refresh();
        card=opt[QuickSlot];
        i=available(card,Load) ? Load : Save;
    }
    if (tab == t && row == i) return;
    if(tab!=t){
        offset=0;
        wheel=0;
        if(t==Controls){
            device=gamepad?Controller:Keyboard;
            column=0;
        }
        held=SDL_SCANCODE_UNKNOWN;
    }
    tab = t;
    row = i;
    drag = -1;
    armed = false;
    dirty = true;
    reveal();
}
void Panel::adjust(int delta) {
    if (row >= size()) {
        select(tab, row == size() ? size()+1 : size());
        return;
    }
    if(tab==Controls && !slider()){
        if(row==deviceRow){
            device=device==Keyboard ? Controller : Keyboard;
            column=offset=0;
        }else if(row==presetRow){
            opt[device==Keyboard?KeyboardLayout:ControllerLayout]^=1;
        }else column^=1;
        dirty=true;
        return;
    }
    if(id()==SaveProfile && !canSwitch)return;
    const auto& item = items[id()];
    int& v = opt[id()];
    if (item.kind == Slider) v = std::clamp(v + delta * 5, item.low, item.high);
    else v = (v + delta + item.high + 1) % (item.high + 1);
    if (id()==QuickSlot) card=v;
    if (id()==HD2D) {
        if(v==hd2d::Custom)offset=row;
        reveal();
    }
    dirty = true;
}
bool Panel::confirm() {
    if(mode==Conflict){
        auto& m=opt.mapping(device);
        std::swap(m[slot()],m[duplicate]);
        cancel();
        return true;
    }
    if (tab==States && !stateOption(row)) {
        if (row==Resume) return false;
        if (!available(card,row)) return true;
        dirty=true;
        if (!armed && (row!=Save || slots[card][0].status!=checkpoint::Status::Empty)) {
            armed=true;
            return true;
        }
        armed=false;
        if (row!=Undo) opt[QuickSlot]=card;
        command=Action(row);
        return true;
    }
    if (row == size()+1) return false;
    if (row == size()) {
        if (armed) {
            if(tab==Controls)opt.mapping(device)=bindings::preset(device,opt.layout(device));
            else for (int i = first[tab]; i < first[tab+1]; ++i)
                opt.values[i] = items[i].initial;
            row=size();
            reveal();
            armed = false;
        } else armed = true;
        dirty = true;
    } else if(id()==SaveProfile){
        mode=Rename;
        edit=opt.names[opt[SaveProfile]];
        held=SDL_SCANCODE_UNKNOWN;
        dirty=true;
    } else if(binding()){
        mode=Listening;
        dirty=true;
    } else if(!slider()) adjust(1);
    return true;
}
bool Panel::move(SDL_Scancode code, bool shift) {
    if (tab==States) {
        if (code==SDL_SCANCODE_LEFT || code==SDL_SCANCODE_RIGHT) {
            if (stateOption(row)) {
                adjust(code==SDL_SCANCODE_LEFT ? -1 : 1);
                return true;
            }
            if (row>=Undo && checkpoint::can_undo()) {
                focus(card,row==Undo ? Resume : Undo);
                return true;
            }
            int n=(card+(code==SDL_SCANCODE_LEFT ? 2 : 1))%3;
            int target=row>=Undo ? Load : row;
            focus(n,available(n,target) ? target : available(n,Load) ? Load : Save);
            return true;
        }
        if (code==SDL_SCANCODE_UP || code==SDL_SCANCODE_DOWN) {
            int next=row;
            do { next=(next+(code==SDL_SCANCODE_UP ? Resume : 1))%(Resume+1); } while (!available(card,next));
            focus(card,next);
            return true;
        }
        if(code==SDL_SCANCODE_HOME) { focus(card,available(card,Load)?Load:Save); return true; }
        if(code==SDL_SCANCODE_END) { focus(card,ProfileSetting); return true; }
    }
    if (code==SDL_SCANCODE_O && textureRow()) { command=OpenTextures; return true; }
    switch (code) {
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_X:
        if (armed) { armed = false; dirty = true; break; }
        return false;
    case SDL_SCANCODE_Q: case SDL_SCANCODE_E: case SDL_SCANCODE_TAB:
        select((tab + Tabs + (code == SDL_SCANCODE_Q || (code == SDL_SCANCODE_TAB && shift) ? -1 : 1)) % Tabs, 0);
        break;
    case SDL_SCANCODE_UP: select(tab, row == 0 ? size()+1 : row >= size() ? size()-1 : row-1); break;
    case SDL_SCANCODE_DOWN: select(tab, row >= size() ? 0 : row == size()-1 ? size()+1 : row+1); break;
    case SDL_SCANCODE_HOME: if(tab!=States)select(tab,0);break;
    case SDL_SCANCODE_END: if(tab!=States)select(tab,size()-1);break;
    case SDL_SCANCODE_PAGEUP: if(tab!=States)select(tab,std::max(0,row-visible()));break;
    case SDL_SCANCODE_PAGEDOWN: if(tab!=States)select(tab,std::min(size()-1,row+visible()));break;
    case SDL_SCANCODE_DELETE: if(binding())bind(0);break;
    case SDL_SCANCODE_LEFT: adjust(-1); break;
    case SDL_SCANCODE_RIGHT: adjust(1); break;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_Z: return confirm();
    default: break;
    }
    return true;
}

void Panel::dragTo(float x) {
    const auto& item = items[id()];
    float portion = std::clamp((x - slideL) / (slideR - slideL), 0.f, 1.f);
    opt[id()] = item.low + 5 * int(std::lround(portion * (item.high - item.low) / 5));
    dirty = true;
}
bool Panel::pointer(float px, float py, bool click, bool remove) {
    if (!rect.w || !rect.h) return true;
    float x = (px - rect.x) * width / rect.w, y = (py - rect.y) * height() / rect.h;
    if (drag >= 0) { dragTo(x); return true; }
    if(drag==-2){
        if(limit())scroll(int(std::lround((y-listY()-grab)*limit()/(visible()*rowH-thumbH())))-offset);
        return true;
    }
    if (x < inset || x >= tabX[Tabs]) return true;
    auto activate=[&] {
        if (!click) return true;
        if (items[id()].kind==Slider) {
            if (x>=slideL-14 && x<=slideR+14) { drag=row; dragTo(x); }
        } else if (id()==SaveProfile && x>left+18 && x<right-18) return confirm();
        else if (items[id()].kind==Choices) adjust(x>=left-24 && x<(left+right)/2 ? -1 : 1);
        else return confirm();
        return true;
    };
    if (y >= tabY && y < tabY + tabH) {
        if (click) select(int(std::upper_bound(tabX,tabX+Tabs,x)-tabX)-1,0);
    } else if (tab==States) {
        if (y>=settingsY && y<bottom()) {
            focus(card,SlotSetting+int(y-settingsY)/settingH);
            return activate();
        } else if (y>=rowY && y<rowY+cardH) {
            int n=int(x-inset)/cardStep;
            float dx=x-inset-n*cardStep;
            if (dx>=cardW) return true;
            if (y<actionY) {
                if (click) focus(n,available(n,Load) ? Load : Save);
                return true;
            }
            int action=int(y-actionY)/actionH;
            if (action>=SlotSetting || dx<8 || dx>=cardW-8 || int(y-actionY)%actionH>=34) return true;
            focus(n,action);
            if (click) return confirm();
        } else if (y>=bottom()+54 && y<bottom()+96) {
            if (x>=490) focus(card,Resume);
            else if (x>=333 && x<473 && checkpoint::can_undo()) focus(card,Undo);
            else return true;
            if (click) return confirm();
        }
    } else if(tab==Controls && y>=rowY && y<rowY+2*rowH){
        int i=int(y-rowY)/rowH;
        select(tab,i);
        if(click && i==deviceRow){
            if(device!=(x<width/2?Keyboard:Controller))adjust(1);
        }else if(click)adjust(1);
    } else if (y >= listY() && y < bottom()) {
        if(limit() && x>=barX){
            if(click){
                if(y<thumbY())scroll(-visible());
                else if(y>=thumbY()+thumbH())scroll(visible());
                else {drag=-2;grab=y-thumbY();dirty=true;}
            }
            return true;
        }
        int i=start()+offset;
        const int end=i+visible();
        for(; i<end; ++i)if(y>=rowTop(i) && y<rowTop(i)+rowHeight())break;
        if(i==end)return true;
        select(tab,i);
        if(binding()){
            if(x>=cellX){
                int col=int(x>=cellX+cellW);
                if(column!=col){column=col;dirty=true;}
                if(remove)bind(0);
                else if(click)return confirm();
            }
            return true;
        }
        return activate();
    } else if (textureRow() && y>=bottom()+54 && y<bottom()+96 && x>=145 && x<319) {
        if (click) command=OpenTextures;
    } else if (y >= bottom()+54 && y < bottom()+96 && x >= 333) {
        if (x < 474) select(tab, size());
        else if (x >= 490) select(tab, size()+1);
        else return true;
        if (click) return confirm();
    }
    return true;
}

void Panel::tick(){
    if(held==SDL_SCANCODE_UNKNOWN || mode!=Browse || preview || tab==States)return;
    auto now=SDL_GetTicks();
    if(now>=repeatAt){
        move(held);
        repeatAt=now+95;
    }
}

bool Panel::handle(const SDL_Event& e) {
    if(e.type==SDL_EVENT_WINDOW_FOCUS_LOST || e.type==SDL_EVENT_GAMEPAD_REMOVED){
        cancel();
        preview=false;
        axisX=axisY=0;
    }
    if(e.type==SDL_EVENT_MOUSE_BUTTON_UP && e.button.button==SDL_BUTTON_LEFT){
        if(drag==-2)dirty=true;
        drag=-1;
    }
    // The tail of a captured input must not also navigate the options.
    if(e.type==SDL_EVENT_KEY_UP && e.key.scancode==capturedKey)capturedKey=SDL_SCANCODE_UNKNOWN;
    if(e.type==SDL_EVENT_KEY_DOWN && e.key.scancode==capturedKey){
        if(e.key.repeat)return true;
        capturedKey=SDL_SCANCODE_UNKNOWN;
    }
    if(mode!=Browse && e.type==SDL_EVENT_GAMEPAD_AXIS_MOTION && e.gaxis.axis<=SDL_GAMEPAD_AXIS_LEFTY){
        int& axis=e.gaxis.axis==SDL_GAMEPAD_AXIS_LEFTX ? axisX : axisY;
        if(std::abs(int(e.gaxis.value))<10000)axis=0;
        else if(std::abs(int(e.gaxis.value))>=20000)axis=e.gaxis.value;
    }
    if (e.type == SDL_EVENT_KEY_UP && e.key.scancode == SDL_SCANCODE_SPACE) preview = false;
    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_UP && e.gbutton.button == SDL_GAMEPAD_BUTTON_NORTH) preview = false;
    if (e.type==SDL_EVENT_GAMEPAD_BUTTON_UP &&
        (e.gbutton.button==SDL_GAMEPAD_BUTTON_DPAD_UP || e.gbutton.button==SDL_GAMEPAD_BUTTON_DPAD_DOWN))
        held=SDL_SCANCODE_UNKNOWN;
    if(mode!=Browse)return capture(e);
    if (preview) {
        // Compare on the held picture. Keep focus locked to this row so
        // the hidden menu cannot scroll or activate an unrelated option.
        if(effectsRow()){
            if(e.type==SDL_EVENT_KEY_DOWN && (!e.key.repeat || slider())){
                if(e.key.scancode==SDL_SCANCODE_LEFT)adjust(-1);
                if(e.key.scancode==SDL_SCANCODE_RIGHT)adjust(1);
            }else if(e.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN){
                if(e.gbutton.button==SDL_GAMEPAD_BUTTON_DPAD_LEFT)adjust(-1);
                if(e.gbutton.button==SDL_GAMEPAD_BUTTON_DPAD_RIGHT)adjust(1);
            }
        }
        return true;
    }
    auto navigate=[&](SDL_Scancode key){
        held=key;
        repeatAt=SDL_GetTicks()+390;
        return move(key);
    };
    if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        if (e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
            if (e.gaxis.axis > SDL_GAMEPAD_AXIS_LEFTY) return true;
            bool horiz = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX;
            int& axis = horiz ? axisX : axisY;
            if (std::abs(int(e.gaxis.value)) < 10000) {
                if(!horiz && axis)held=SDL_SCANCODE_UNKNOWN;
                axis = 0; return true;
            }
            if (std::abs(int(e.gaxis.value)) < 20000 || axis) return true;
            axis = e.gaxis.value;
            if (!gamepad) dirty = gamepad = true;
            if(horiz)return move(axis < 0 ? SDL_SCANCODE_LEFT : SDL_SCANCODE_RIGHT);
            return navigate(axis < 0 ? SDL_SCANCODE_UP : SDL_SCANCODE_DOWN);
        }
        held=SDL_SCANCODE_UNKNOWN;
        if (!gamepad) dirty = gamepad = true;
        switch (e.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return navigate(SDL_SCANCODE_UP);
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return navigate(SDL_SCANCODE_DOWN);
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return move(SDL_SCANCODE_LEFT);
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return move(SDL_SCANCODE_RIGHT);
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return move(SDL_SCANCODE_Q);
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return move(SDL_SCANCODE_E);
        case SDL_GAMEPAD_BUTTON_SOUTH: return confirm();
        case SDL_GAMEPAD_BUTTON_EAST: return move(SDL_SCANCODE_ESCAPE);
        case SDL_GAMEPAD_BUTTON_WEST:
            if(binding())bind(0);
            else if(textureRow())command=OpenTextures;
            break;
        case SDL_GAMEPAD_BUTTON_NORTH: preview = tab == Video; break;
        }
    } else if (e.type == SDL_EVENT_KEY_DOWN) {
        held=SDL_SCANCODE_UNKNOWN;
        auto code = e.key.scancode;
        if (e.key.repeat && !(code == SDL_SCANCODE_UP || code == SDL_SCANCODE_DOWN ||
            ((code == SDL_SCANCODE_LEFT || code == SDL_SCANCODE_RIGHT) && slider())))
            return true;
        if (gamepad) { gamepad = false; dirty = true; }
        if (code == SDL_SCANCODE_SPACE) preview = tab == Video;
        else return move(code, e.key.mod & SDL_KMOD_SHIFT);
    } else if (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_WHEEL) {
        held=SDL_SCANCODE_UNKNOWN;
        if (gamepad) { gamepad = false; dirty = true; }
        if (e.type == SDL_EVENT_MOUSE_MOTION) return pointer(e.motion.x, e.motion.y, false);
        if(tab!=States && e.type==SDL_EVENT_MOUSE_WHEEL && drag==-1){
            wheel+=e.wheel.y*(e.wheel.direction==SDL_MOUSEWHEEL_FLIPPED ? 1 : -1);
            int lines=int(wheel);
            wheel-=lines;
            if(lines)scroll(lines);
        }
        if(e.type==SDL_EVENT_MOUSE_BUTTON_DOWN && (e.button.button==SDL_BUTTON_LEFT || e.button.button==SDL_BUTTON_RIGHT))
            return pointer(e.button.x,e.button.y,e.button.button==SDL_BUTTON_LEFT,e.button.button==SDL_BUTTON_RIGHT);
    }
    return true;
}
} // namespace settings
