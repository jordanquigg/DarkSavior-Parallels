#include "bindings.h"
#include "actions.h"
#include <algorithm>
#include <charconv>
#include <ostream>

namespace settings::bindings {
namespace {
// The last stage translates the same virtual buttons for either device.
// This preserves the existing action tags, emulated pad and snapshot format.
struct Control {
    const char* key;
    const wchar_t *original,*modern;
    uint16_t bit;
    SDL_Scancode originalKey,modernKey;
    int pad,alternate=0;
};
constexpr Control controls[]={
    {"south",L"A   Talk / attack / pick up",L"Jump / talk / confirm",0x0400,SDL_SCANCODE_Z,SDL_SCANCODE_Z,button(SDL_GAMEPAD_BUTTON_SOUTH)},
    {"west",L"X   Notebook",L"Attack / pick up / reveal",0x0040,SDL_SCANCODE_A,SDL_SCANCODE_X,button(SDL_GAMEPAD_BUTTON_WEST)},
    {"north",L"Y   Reveal text",L"Notebook",0x0020,SDL_SCANCODE_S,SDL_SCANCODE_A,button(SDL_GAMEPAD_BUTTON_NORTH)},
    {"east",L"B   Jump / cancel",L"Jump only / cancel",0x0100,SDL_SCANCODE_X,SDL_SCANCODE_S,button(SDL_GAMEPAD_BUTTON_EAST)},
    {"run",L"C   Run",L"Run",0x0200,SDL_SCANCODE_C,SDL_SCANCODE_C,button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)},
    {"camera_l",L"L   Camera",L"Camera L",0x0008,SDL_SCANCODE_Q,SDL_SCANCODE_Q,axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER,true)},
    {"camera_r",L"R   Camera",L"Camera R",0x0080,SDL_SCANCODE_W,SDL_SCANCODE_W,axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,true)},
    {"start",L"Start / pause",L"Start / pause",0x0800,SDL_SCANCODE_RETURN,SDL_SCANCODE_RETURN,button(SDL_GAMEPAD_BUTTON_START)},
    {"extra",L"Z   Saturn Z",L"Saturn Z",0x0010,SDL_SCANCODE_D,SDL_SCANCODE_D,button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)},
    {"up",L"Move up",L"Move up",0x1000,SDL_SCANCODE_UP,SDL_SCANCODE_UP,button(SDL_GAMEPAD_BUTTON_DPAD_UP),axis(SDL_GAMEPAD_AXIS_LEFTY,false)},
    {"down",L"Move down",L"Move down",0x2000,SDL_SCANCODE_DOWN,SDL_SCANCODE_DOWN,button(SDL_GAMEPAD_BUTTON_DPAD_DOWN),axis(SDL_GAMEPAD_AXIS_LEFTY,true)},
    {"left",L"Move left",L"Move left",0x4000,SDL_SCANCODE_LEFT,SDL_SCANCODE_LEFT,button(SDL_GAMEPAD_BUTTON_DPAD_LEFT),axis(SDL_GAMEPAD_AXIS_LEFTX,false)},
    {"right",L"Move right",L"Move right",0x8000,SDL_SCANCODE_RIGHT,SDL_SCANCODE_RIGHT,button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT),axis(SDL_GAMEPAD_AXIS_LEFTX,true)}
};
static_assert(std::size(controls)==Commands);
constexpr Map defaults(Device d,Layout l){
    Map m{};
    for(int i=0;i<Commands;i++){
        const auto& c=controls[i];
        m[2*i]=d==Controller ? c.pad : int(l==ModernLayout ? c.modernKey : c.originalKey);
        if(d==Controller)m[2*i+1]=c.alternate;
    }
    return m;
}
std::string prefix(Device d,Layout l) {
    return std::string(d==Keyboard?"key_":"pad_")+(l==OriginalLayout?"original_":"modern_");
}
template<class Pressed>
uint16_t sample(const Map& m,Layout l,Pressed pressed){
    uint16_t bits=0;
    for(int i=0;i<Commands;i++){
        int a=m[2*i],b=m[2*i+1];
        if((a && pressed(a)) || (b && pressed(b)))bits|=controls[i].bit;
    }
    return l==ModernLayout ? actions::modern(bits) : bits;
}
}

const Map& preset(Device d,Layout l){
    static constexpr Map maps[DeviceCount][LayoutCount]={
        {defaults(Keyboard,OriginalLayout),defaults(Keyboard,ModernLayout)},
        {defaults(Controller,OriginalLayout),defaults(Controller,ModernLayout)}
    };
    return maps[d][l];
}
const wchar_t* action(Layout l,int command){
    return l==ModernLayout ? controls[command].modern : controls[command].original;
}
bool allowed(Device d,int code){
    if(d==Keyboard){
        switch(code){
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_F1: case SDL_SCANCODE_F5:
        case SDL_SCANCODE_F6: case SDL_SCANCODE_F9: case SDL_SCANCODE_F10:
        case SDL_SCANCODE_F11: case SDL_SCANCODE_F12: return false;
        }
        return code>0 && code<SDL_SCANCODE_COUNT && *SDL_GetScancodeName(SDL_Scancode(code));
    }
    if(code>=axisBase)
        return code<axisBase+2*SDL_GAMEPAD_AXIS_COUNT &&
               (code<axisBase+2*SDL_GAMEPAD_AXIS_LEFT_TRIGGER || (code&1));
    return code>0 && code<=SDL_GAMEPAD_BUTTON_COUNT && code!=button(SDL_GAMEPAD_BUTTON_BACK) &&
           code!=button(SDL_GAMEPAD_BUTTON_GUIDE);
}
std::wstring name(Device d,int code){
    if(!code)return L"\u2014";
    if(d==Keyboard){
        if(code==SDL_SCANCODE_RETURN)return L"Enter";
        const char* s=SDL_GetKeyName(SDL_GetKeyFromScancode(SDL_Scancode(code),SDL_KMOD_NONE,false));
        if(!*s)s=SDL_GetScancodeName(SDL_Scancode(code));
        auto* text=reinterpret_cast<wchar_t*>(SDL_iconv_string("UTF-16LE","UTF-8",s,SDL_strlen(s)+1));
        std::wstring result=text ? text : L"?";
        SDL_free(text);
        return result;
    }
    static constexpr const wchar_t* names[]={
        L"A  (South)",L"B  (East)",L"X  (West)",L"Y  (North)",L"Back",L"Guide",L"Start",
        L"L stick click",L"R stick click",L"LB",L"RB",L"D-pad up",L"D-pad down",L"D-pad left",L"D-pad right",
        L"Misc 1",L"R paddle 1",L"L paddle 1",L"R paddle 2",L"L paddle 2",L"Touchpad",
        L"Misc 2",L"Misc 3",L"Misc 4",L"Misc 5",L"Misc 6"
    };
    static_assert(std::size(names)==SDL_GAMEPAD_BUTTON_COUNT);
    static constexpr const wchar_t* axes[]={L"L stick left",L"L stick right",L"L stick up",L"L stick down",
        L"R stick left",L"R stick right",L"R stick up",L"R stick down",L"",L"LT",L"",L"RT"};
    static_assert(std::size(axes)==SDL_GAMEPAD_AXIS_COUNT*2);
    return code>=axisBase ? axes[code-axisBase] : names[code-1];
}
Profiles::Profiles(){
    for(auto d:{Keyboard,Controller})for(auto l:{OriginalLayout,ModernLayout})maps[d][l]=preset(d,l);
}
void Profiles::load(const std::map<std::string,std::string>& entries){
    // Accept a complete, unique mapping or keep the preset. Never hand
    // malformed indices from an edited settings file to an SDL input API.
    for(auto d:{Keyboard,Controller})for(auto l:{OriginalLayout,ModernLayout}){
        Map m{};
        bool valid=true;
        for(int i=0;i<Commands && valid;++i){
            auto item=entries.find(prefix(d,l)+controls[i].key);
            if(item==entries.end()){valid=false;break;}
            const auto& s=item->second;
            const char *p=s.data(),*end=p+s.size();
            for(int j=2*i;j<=2*i+1;++j){
                auto [next,err]=std::from_chars(p,end,m[j]);
                if(err!=std::errc{} || (j%2 ? next!=end : next==end || *next!=',') ||
                   (m[j] && (!allowed(d,m[j]) || std::find(m.begin(),m.begin()+j,m[j])!=m.begin()+j))){
                    valid=false;break;
                }
                if(j%2==0)p=next+1;
            }
        }
        if(valid)maps[d][l]=m;
    }
}
void Profiles::save(std::ostream& out)const{
    for(auto d:{Keyboard,Controller})for(auto l:{OriginalLayout,ModernLayout}){
        const auto& m=maps[d][l];
        for(int i=0;i<Commands;++i)
            out<<prefix(d,l)<<controls[i].key<<'='<<m[2*i]<<','<<m[2*i+1]<<'\n';
    }
}
uint16_t keyboard(const Map& m,Layout l,const bool* keys,bool alt){
    return sample(m,l,[&](int k){return keys[k] && !(alt && k==SDL_SCANCODE_RETURN);});
}
uint16_t controller(const Map& m,Layout l,SDL_Gamepad* pad,int deadzone){
    if(!pad)return 0;
    int axes[SDL_GAMEPAD_AXIS_COUNT];
    for(int i=0;i<SDL_GAMEPAD_AXIS_COUNT;++i)axes[i]=SDL_GetGamepadAxis(pad,SDL_GamepadAxis(i));
    return sample(m,l,[&](int code){
        if(code<axisBase)return SDL_GetGamepadButton(pad,SDL_GamepadButton(code-1));
        int a=(code-axisBase)/2;
        int threshold=a>=SDL_GAMEPAD_AXIS_LEFT_TRIGGER?16000:deadzone*32767/100;
        return (code&1 ? axes[a] : -axes[a])>threshold;
    });
}
}
