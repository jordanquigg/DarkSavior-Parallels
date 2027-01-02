// Generate the interface in memory with Windows fonts. The cached texture
// only needs repainting when the selection, a value or the output size changes.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "settings.h"
#include "recording.h"
#include "gpu.h"
#include "saturn.h"
#include "video.h"
#include "sh2.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace settings {
namespace {
using Ink = unsigned; // 0xRRGGBB
constexpr Ink cream=0xfff2cd, bright=0xffdd91, brass=0xc4995a, gold=0xe5be78;
constexpr Ink shadow=0x060c15, deep=0x0e1a2b, ink=0x162232, water=0x82e3d8;
constexpr Ink paper=0xe9eced, muted=0xb4c7d3, divider=0x314257;
COLORREF rgb(Ink c) { return RGB(c>>16, c>>8, c); }
Ink blend(Ink a, Ink b, int p, int total) {
    auto channel = [&](int bit) { return ((((a>>bit)&255)*(total-p) + ((b>>bit)&255)*p)/total)<<bit; };
    return channel(16) | channel(8) | channel(0);
}
struct Point { int x,y; };
struct Canvas {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    uint32_t* bits = nullptr;
    int s,w,h;
    Canvas(int factor, int ww, int hh) : s(factor), w(ww), h(hh) {
        BITMAPINFO bi{};
        auto& header = bi.bmiHeader;
        header.biSize = sizeof header;
        header.biWidth = w*s;
        header.biHeight = -h*s;
        header.biPlanes = 1;
        header.biBitCount = 32;
        header.biCompression = BI_RGB;
        if (!dc) return;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
        if (!bmp) return;
        old = SelectObject(dc, bmp);
        SetBkMode(dc, TRANSPARENT);
    }
    ~Canvas() {
        if (old) SelectObject(dc,old);
        if (bmp) DeleteObject(bmp);
        if (dc) DeleteDC(dc);
    }
    void box(int x,int y,int dx,int dy,Ink colour) {
        RECT r{x*s,y*s,(x+dx)*s,(y+dy)*s};
        SetDCBrushColor(dc,rgb(colour));
        FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
    }
    void rect(int x,int y,int dx,int dy,Ink colour,int t=1) {
        box(x,y,dx,t,colour); box(x,y+dy-t,dx,t,colour);
        box(x,y,t,dy,colour); box(x+dx-t,y,t,dy,colour);
    }
    void gradient(int x,int y,int dx,int dy,Ink top,Ink bottom) {
        for (int j=0; j<dy; ++j) box(x,y+j,dx,1,blend(top,bottom,j,dy-1));
    }
    void line(int x,int y,int a,int b,Ink colour,int thick=1) {
        auto pen = CreatePen(PS_SOLID,thick*s,rgb(colour));
        auto prev = SelectObject(dc,pen);
        MoveToEx(dc,x*s,y*s,nullptr);
        LineTo(dc,a*s,b*s);
        SelectObject(dc,prev);
        DeleteObject(pen);
    }
    void poly(std::initializer_list<Point> v, Ink colour) {
        POINT p[24];
        int n=0;
        for (auto pt:v) p[n++] = {pt.x*s,pt.y*s};
        auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc,rgb(colour));
        Polygon(dc,p,n);
        SelectObject(dc,pen);
        SelectObject(dc,brush);
    }
    void diamond(int x,int y,int d,Ink colour) {
        poly({{x-d,y},{x,y-d},{x+d,y},{x,y+d}},colour);
    }
    void label(int x,int y,int maxWidth,const wchar_t* value,int size,Ink colour,
               int align=DT_LEFT,bool serif=false,bool bold=true) {
        auto font=CreateFontW(-s*size,0,0,0,bold ? (serif ? FW_BOLD : FW_SEMIBOLD) : FW_NORMAL,
            0,0,0,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,
            DEFAULT_PITCH,serif ? L"Georgia" : L"Segoe UI");
        auto saved=SelectObject(dc,font);
        if (align==DT_CENTER) x-=maxWidth/2;
        if (align==DT_RIGHT) x-=maxWidth;
        RECT r{x*s,(y-size)*s,(x+maxWidth)*s,(y+size)*s};
        SetTextColor(dc,rgb(colour));
        DrawTextW(dc,value,-1,&r,align|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS);
        SelectObject(dc,saved);
        DeleteObject(font);
    }
    void star(int x,int y,int d) {
        diamond(x,y,d-2,brass);
        diamond(x,y,d-3,deep);
        poly({{x,y-d-3},{x+2,y-2},{x+d,y},{x+2,y+2},{x,y+d+3},{x-2,y+2},{x-d,y},{x-2,y-2}},gold);
        diamond(x,y,3,cream);
    }
    void header(const Panel& p) {
        // Layered frame, with small cut-gold ornaments in the corners.
        gradient(0,0,w,h,0x192d41,0x0b1322);
        gradient(8,8,w-16,68,0x253954,0x132135);
        for (int x=14; x<w-42; x+=14) {
            int len=std::min(45,w-12-x);
            line(x,12,x+len,12+len,0x22364c);
            line(x,12+len,x+len,12,0x22364c);
        }
        rect(0,0,w,h,shadow,3);
        rect(2,2,w-4,h-4,brass,2);
        rect(3,3,w-6,h-6,bright);
        rect(4,4,w-8,h-8,shadow,3);
        rect(7,7,w-14,h-14,0x97794f);
        for (int i:{-1,1}) for (int j:{-1,1}) {
            int x=i<0?w-8:8, y=j<0?h-8:8;
            poly({{x,y},{x+32*i,y},{x+23*i,y+3*j},{x+9*i,y+3*j},{x+3*i,y+9*j},
                {x+3*i,y+23*j},{x,y+32*j}},brass);
            diamond(x+7*i,y+7*j,5,bright);
            diamond(x+7*i,y+7*j,3,0x286279);
            diamond(x+7*i,y+7*j,1,cream);
        }
        for (int dir:{-1,1}) {
            int start=w/2+dir*109;
            line(start,44,w/2+dir*262,44,brass);
            line(start+dir*15,48,w/2+dir*218,48,0x816647);
            star(start,44,11);
            diamond(start+dir*18,44,4,bright);
            diamond(w/2+dir*264,44,4,brass);
        }
        label(w/2+1,45,206,p.title(),p.page==Panel::Main?36:30,shadow,DT_CENTER,true);
        label(w/2,43,206,p.title(),p.page==Panel::Main?36:30,cream,DT_CENTER,true);
    }
    void icon(int tab,int x,int y,Ink c,Ink bg) {
        if (tab==Game) {
            poly({{x-15,y+7},{x-12,y-7},{x-9,y-10},{x-5,y-10},{x-3,y-8},{x+3,y-8},
                  {x+5,y-10},{x+9,y-10},{x+12,y-7},{x+15,y+7},{x+12,y+10},{x+9,y+9},
                  {x+5,y+4},{x-5,y+4},{x-9,y+9},{x-12,y+10}},c);
            box(x-10,y-3,7,2,bg); box(x-8,y-5,2,7,bg);
            diamond(x+5,y,2,bg); diamond(x+9,y-4,2,bg);
        } else if (tab==Video) {
            rect(x-13,y-10,26,18,c,2);
            box(x-1,y+8,2,2,c); box(x-7,y+10,14,2,c);
        } else if(tab==Controls) {
            for(int i=-1;i<=1;++i){
                box(x-10,y+i*7-1,21,2,c);
                box(x+(i==0?3:-6),y+i*7-3,4,6,c);
            }
        } else if (tab==States) {
            poly({{x-11,y-11},{x+6,y-11},{x+11,y-6},{x+11,y+11},{x-11,y+11}},c);
            box(x-7,y-10,11,7,bg); box(x,y-9,2,5,c);
            box(x-7,y+1,14,9,bg); box(x-4,y+4,8,1,c); box(x-4,y+7,8,1,c);
        } else {
            poly({{x-12,y-4},{x-7,y-4},{x,y-11},{x,y+11},{x-7,y+4},{x-12,y+4}},c);
            for (int i:{5,10}) {
                int j=i-1;
                line(x+i-2,y-j,x+i+1,y,c,2); line(x+i+1,y,x+i-2,y+j,c,2);
            }
        }
    }
    void tabs(const Panel& p) {
        box(25,p.tabY-1,605,p.tabH+2,shadow);
        for (int t=0;t<Tabs;++t) {
            int x=p.tabX[t], y=p.tabY, tabW=p.tabX[t+1]-x, mid=x+tabW/2;
            bool on=p.tab==t;
            Ink fg=on ? ink : muted;
            gradient(x,y,tabW-1,p.tabH,on ? 0xffe3a4 : 0x1d3147,on ? 0xd3a55e : 0x101e30);
            rect(x,y,tabW-1,p.tabH,on ? cream : divider);
            if (on) {
                rect(x+3,y+3,tabW-7,p.tabH-6,0xc69657);
                poly({{mid-8,y+p.tabH},{mid+8,y+p.tabH},{mid,y+p.tabH+7}},gold);
            }
            icon(t,mid-(t==States?51:t==Controls?42:34),y+24,fg,on ? bright : deep);
            label(mid+15,y+23,tabW-34,titles[t],t==States?17:t==Controls?18:19,fg,DT_CENTER);
        }
    }
    void arrow(int x,int y,int dir,Ink colour) {
        line(x-3*dir,y-6,x+3*dir,y,colour,2);
        line(x+3*dir,y,x-3*dir,y+6,colour,2);
    }
    void group(const Panel& p,int i) {
        const auto title=p.page==Panel::CapturePage ? (i?L"VIDEO CLIPS":L"SCREENSHOTS") :
            p.page==Panel::More ? (i?L"SCENERY & COMPATIBILITY":L"PICTURE") :
            p.tab==Game ? (i?L"GENERAL":L"CAMERA & DIALOGUE") : (i?L"PLAYBACK":L"VOLUME");
        int y=p.rowTop(i)-20;
        const int end=std::wcslen(title)>14 ? 244 : 158;
        label(36,y-1,end-38,title,15,gold);
        box(end,y,624-end,1,divider);
    }
    void rowBackground(const Panel& p,int i,int y) {
        const int rh=p.rowHeight(),cy=y+rh/2,span=p.limit() && i>=p.start()?p.barX-p.inset-3:604;
        bool on=p.row==i;
        if (on) {
            gradient(26,y,span,rh,0x264c61,0x19374c);
            rect(26,y,span,rh,0x67818b);
            box(26,y,3,rh,bright);
            diamond(45,cy,7,gold); diamond(45,cy,4,cream);
        } else {
            box(26,y,span,rh-1,i%2 ? 0x101d30 : 0x132135);
            box(26,y+rh-1,span,1,divider);
        }
    }
    void option(const Panel& p,int i,int y) {
        int cy=y+p.rowHeight()/2;
        bool on=p.row==i;
        auto id=p.id(i);
        const Item& it=items[id];
        int val=p.value(id);
        rowBackground(p,i,y);
        const bool blocked=p.disabled(id);
        const auto detail=blocked ? (id==Disc?L"No CD audio track on this disc.":L"Requires GPU rendering.") : it.hint;
        if(p.grouped() && detail && *detail){
            label(63,cy+14,550,detail,16,on?paper:muted,DT_LEFT,false,false);
            cy-=12;
        }
        label(63,cy-1,270,it.name,20,blocked?0x8999ac:on?cream:paper);
        if(blocked){
            const wchar_t* status=id==Disc ? L"Unavailable" : it.kind==Choices ? it.values[val] : val ? L"On" : L"Off";
            label(473,cy-1,220,status,19,muted,DT_CENTER);
            return;
        }
        if(it.kind==Button && id!=RecordClip){
            auto text=id==MoreVideo ? (opt[Resolution]?L"GPU":L"Software") : id==TakeShot ? L"F12" :
                      id==EditEffects ? L"10 effects" : L"Folder";
            label(572,cy-1,190,text,18,water,DT_RIGHT);
            arrow(594,cy,1,on?bright:water);
            return;
        }
        if (it.kind==Button) {
            const auto accent=recording::active ? 0xff9386 : water;
            box(373,cy-15,226,30,deep);
            rect(373,cy-15,226,30,on?gold:divider);
            label(486,cy-1,212,recording::active?L"Stop recording":recording::finishing()?L"Saving...":L"Start recording",
                  18,accent,DT_CENTER);
        } else if (it.kind==Toggle) {
            label(534,cy-1,66,val ? L"On" : L"Off",19,val ? water : muted,DT_RIGHT);
            box(551,cy-10,45,20,val ? 0x28665f : shadow);
            rect(551,cy-10,45,20,val ? 0x63b9ab : 0x718298);
            box(val ? 575 : 554,cy-7,18,14,val ? water : muted);
        } else if (it.kind==Choices) {
            bool edit=id==SaveProfile && p.mode==Panel::Rename;
            if(id!=SaveProfile){
                arrow(p.left,cy,-1,on ? bright : 0x8da4b7);
                arrow(p.right,cy,1,on ? bright : 0x8da4b7);
            }
            if(edit){
                box(226,cy-17,372,34,shadow);
                rect(226,cy-17,372,34,brass);
                label(236,cy-1,352,(p.edit+L"|").c_str(),18,cream);
            }else if(id==SaveProfile){
                box(205,cy-15,407,30,deep);
                rect(205,cy-15,407,30,on?gold:divider);
                label(216,cy-1,289,opt.profile().c_str(),17,on?bright:paper);
                label(588,cy-1,82,p.canSwitch?L"Change":L"View",16,water,DT_RIGHT);
                arrow(600,cy,1,water);
            }else label((p.left+p.right)/2,cy-1,214,it.values[val],20,on ? bright : paper,DT_CENTER);
        } else {
            int width=p.slideR-p.slideL, cut=(val-it.low)*width/(it.high-it.low);
            box(p.slideL,cy-3,width,6,0x3c5369);
            box(p.slideL,cy-3,cut,6,on ? gold : 0x65b5b5);
            diamond(p.slideL+cut,cy,10,shadow);
            diamond(p.slideL+cut,cy,8,on ? bright : water);
            auto value=std::to_wstring(val)+L"%";
            label(604,cy-1,65,value.c_str(),19,on ? bright : paper,DT_RIGHT);
        }
    }
    void controlsHeader(const Panel& p){
        for(auto d:{Keyboard,Controller}){
            int x=p.inset+302*d, y=p.rowY;
            bool active=d==p.device,focused=active && p.row==p.deviceRow;
            gradient(x,y,301,41,active?0x26546a:0x182d43,active?0x19394e:0x122035);
            rect(x,y,301,41,focused?bright:active?0x679f9c:divider,focused?2:1);
            if(active)diamond(x+24,y+20,6,focused?bright:water);
            label(x+151,y+19,230,d==Keyboard?L"Keyboard":L"Controller",20,active?cream:muted,DT_CENTER);
        }
        int y=p.rowY+p.rowH,cy=y+p.rowH/2;
        rowBackground(p,p.presetRow,y);
        const auto l=opt.layout(p.device);
        bool edited=opt.mapping(p.device)!=bindings::preset(p.device,l);
        label(63,cy-1,138,L"Preset",19,p.row==p.presetRow?cream:paper);
        if(edited){
            box(136,cy-11,64,22,0x164341);
            label(168,cy-1,60,L"EDITED",14,water,DT_CENTER);
        }
        arrow(p.left,cy,-1,gold);
        arrow(p.right,cy,1,gold);
        label((p.left+p.right)/2,cy-1,210,l==ModernLayout?L"Modern":L"Original",20,
              p.row==p.presetRow?bright:paper,DT_CENTER);
        if(p.device==Controller)option(p,p.deadzoneRow,p.rowY+p.deadzoneRow*p.rowH);
        cy=p.listY()-16;
        label(63,cy,110,L"ACTION",14,muted);
        label(p.cellX+p.cellW/2,cy,140,L"PRIMARY",14,muted,DT_CENTER);
        label(p.cellX+p.cellW*3/2,cy,140,L"ALTERNATE",14,muted,DT_CENTER);
    }
    void binding(const Panel& p,int i,int y){
        rowBackground(p,i,y);
        int cmd=i-p.bindingRow(),cy=y+p.rowH/2;
        label(61,cy-1,241,bindings::action(opt.layout(p.device),cmd),18,p.row==i?cream:paper);
        for(int col=0;col<2;col++){
            const int x=p.cellX+col*p.cellW,code=opt.mapping(p.device)[2*cmd+col];
            bool on=p.row==i && p.column==col;
            auto text=bindings::name(p.device,code);
            if(on && p.mode==Panel::Listening)text=p.device==Keyboard?L"Press a key":L"Press input";
            if(on && p.mode==Panel::Conflict)text=bindings::name(p.device,opt.mapping(p.device)[p.duplicate]);
            box(x+3,y+5,p.cellW-6,p.rowH-10,on?(p.mode==Panel::Browse?bright:water):deep);
            rect(x+3,y+5,p.cellW-6,p.rowH-10,on?cream:0x43566b);
            label(x+p.cellW/2,cy-1,p.cellW-12,text.c_str(),17,on?ink:code?paper:muted,DT_CENTER);
        }
    }
    void scrollbar(const Panel& p){
        if(!p.limit())return;
        int y=p.thumbY(),height=p.thumbH();
        box(p.barX+3,p.listY(),12,p.visible()*p.rowH,shadow);
        box(p.barX+3,y,12,height,p.drag==-2?bright:0x86a8b4);
        for(int i=-1;i<=1;i++)box(p.barX+6,y+height/2+4*i,6,1,deep);
    }
    void shortcut(const Panel& p,int i,int y){
        static const wchar_t* labels[]={L"Settings",L"Quick save",L"Cycle quick slot",L"Record clip",L"Quick load",
            L"Pixel filter",L"Fullscreen",L"Screenshot",L"Preview settings",L"Quit confirmation"};
        static const wchar_t* keys[]={L"F1 / Back",L"F5",L"F6",L"F8",L"F9 twice",L"F10",L"F11 / Alt + Enter",
            L"F12",L"Hold Space / Y",L"Esc in game"};
        rowBackground(p,i,y);
        label(63,y+21,270,labels[i],19,i==p.row?cream:paper);
        label(592,y+21,260,i==3 && !opt.recordShortcut()?L"Game > Capture":keys[i],18,water,DT_RIGHT);
    }
    void quit(const Panel& p){
        int x=p.quitX,y=p.quitY();
        gradient(x-50,y-116,428,202,0x20364b,0x101e30);
        rect(x-49,y-115,426,200,brass,2);
        rect(x-45,y-111,418,192,gold);
        label(x+164,y-75,396,L"Quit Dark Savior?",28,cream,DT_CENTER,true);
        label(x+164,y-34,396,L"Unsaved progress will be lost.",18,paper,DT_CENTER);
        for(int i=0;i<2;i++){
            int left=x+i*178;
            bool on=p.quitSelected==bool(i);
            box(left,y,150,46,on?gold:deep);
            rect(left,y,150,46,on?bright:muted);
            label(left+75,y+22,140,i?L"Quit":L"Resume",19,on?ink:paper,DT_CENTER);
        }
    }
    void stateCard(const Panel& p,int n) {
        using S=checkpoint::Status;
        const int x=p.inset+n*p.cardStep,y=p.cardY,m=x+p.cardW/2;
        const bool selected=p.card==n && p.row<Panel::SlotSetting;
        const bool older=selected && p.row==Panel::Backup && p.slots[n][1].ready();
        const auto& view=p.slots[n][older];
        const bool quick=n==opt[QuickSlot];
        box(x,y,p.cardW,p.cardH,0x101c2c);
        gradient(x+1,y+1,p.cardW-2,33,selected?0x28516a:0x20364b,selected?0x1c394e:0x142638);
        rect(x,y,p.cardW,p.cardH,selected?gold:divider,selected?2:1);
        if (selected) diamond(x+14,y+17,5,bright);
        auto title=L"Slot "+std::to_wstring(n+1);
        label(x+24,y+16,76,title.c_str(),20,selected?cream:paper);
        if (older || quick) {
            const int bw=older?80:59;
            box(x+p.cardW-bw-9,y+7,bw,21,older?0x533723:0x164341);
            label(x+p.cardW-bw/2-9,y+16,bw,older?L"BACKUP":L"F5 / F9",14,older?bright:water,DT_CENTER);
        }
        int dx=x+8,dy=y+35,pw=p.cardW-16,ph=124;
        box(dx,dy,pw,ph,shadow);
        if (view.ready() && !view.pixels.empty()) {
            BITMAPINFO info{};
            auto& b=info.bmiHeader;
            b.biSize=sizeof b; b.biWidth=view.w; b.biHeight=-view.h;
            b.biPlanes=1; b.biBitCount=32; b.biCompression=BI_RGB;
            SetStretchBltMode(dc,COLORONCOLOR);
            StretchDIBits(dc,dx*s,dy*s,pw*s,ph*s,0,0,view.w,view.h,
                          view.pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
        } else {
            star(m,dy+46,13);
            const auto text=view.status==S::Empty?L"Empty slot":view.status==S::Invalid?L"Damaged state":
                view.status==S::Incompatible?L"Incompatible":view.status==S::Unreadable?L"Cannot read":L"No preview";
            label(m,dy+83,pw-4,text,18,view.status==S::Empty?muted:bright,DT_CENTER);
        }
        rect(dx-1,dy-1,pw+2,ph+2,older?gold:divider);
        label(m,y+176,pw+8,view.ready()?view.time.c_str():view.status==S::Empty?L"No save yet":L"Unavailable",
              16,older?bright:muted,DT_CENTER);
        for (int a=0;a<Panel::SlotSetting;++a) {
            bool on=selected && p.row==a, enabled=p.available(n,a);
            const int by=p.actionY+a*p.actionH;
            const wchar_t* name=a==Panel::Save ? L"Save here" : a==Panel::Load ? L"Load state" : L"Load backup";
            if (on && p.armed) name=a==Panel::Save ? L"Overwrite?" : L"Confirm load";
            if (on && enabled) {
                gradient(dx,by,pw,34,0xffe7ab,0xd8ac66);
                rect(dx,by,pw,34,cream);
                diamond(dx+13,by+17,4,ink);
            } else {
                box(dx,by,pw,34,enabled ? 0x1c344a : deep);
                rect(dx,by,pw,34,on ? gold : enabled?0x567488:0x28374a);
            }
            label(m,by+16,pw-22,name,17,!enabled?0x788797:on?ink:a==Panel::Backup?water:paper,DT_CENTER);
        }
    }
    void profiles(const Panel& p){
        label(38,160,566,p.canSwitch?L"Choose a save profile":L"Save profiles",24,cream);
        label(38,190,580,p.canSwitch?L"Each profile has its own saves and three slots.":
              L"View only during play. Switch profiles at Press Start.",17,p.canSwitch?muted:gold);
        for(int i=0;i<checkpoint::profile_count;++i){
            const bool focus=i==p.profileCursor, active=i==opt[SaveProfile];
            const auto info=p.profileInfo[i];
            const int y=p.profileY+i*p.profileH, cy=y+31;
            gradient(26,y,604,62,focus?0x28465e:0x182c41,focus?0x1c364b:0x101e30);
            rect(26,y,604,62,focus?gold:divider,focus?2:1);
            if(focus)diamond(42,cy,5,bright);
            label(58,cy-1,102,(L"Profile "+std::to_wstring(i+1)).c_str(),19,focus?bright:paper);
            const auto& name=opt.names[i];
            label(165,cy-1,194,name.empty() && !i?L"Default":name.c_str(),18,cream);
            if(info.bank || info.states){
                auto count=std::to_wstring(info.states)+(info.states==1?L" state file":L" state files");
                label(378,cy-(info.bank?12:1),136,count.c_str(),16,paper);
                if(info.bank)label(378,cy+10,136,L"In-game data",15,muted);
            }else label(378,cy-1,136,L"Empty",16,muted);
            if(active){
                box(526,cy-13,88,26,0x164341);
                label(570,cy-1,84,L"Active",16,water,DT_CENTER);
            }else if(focus && p.canSwitch)arrow(600,cy,1,bright);
        }
    }
    const wchar_t* stateHint(const Panel& p) {
        if(p.mode==Panel::ChooseProfile)
            return p.canSwitch?L"Select a profile to switch saves.":L"Switch profiles at Press Start.";
        if (p.row==Panel::ProfileSetting){
            return p.canSwitch?L"Change or rename your profile.":L"View or rename. Switch at Press Start.";
        }
        if (p.stateOption(p.row)) return items[p.id()].hint;
        if (p.row==Panel::Resume) return L"Resume play.";
        if(p.armed && p.row!=Panel::Save){
            if(recording::active && p.casualWarning)return L"Ends recording and switches achievements to Casual.";
            if(recording::active)return L"Loading ends the recording.";
            if(p.casualWarning)return L"Loading switches achievements to Casual.";
        }
        if (p.row==Panel::Undo) return p.armed ?
            L"Undo once and discard play since the load? Confirm or cancel." :
            L"Return to the moment before the last load.";
        if (!p.available(p.card,p.row))
            return p.row==Panel::Backup ? L"No usable backup. Saving over a slot keeps one previous state." :
                   p.row==Panel::Save ? L"This file is protected. Choose a different slot." : L"No usable state in this slot.";
        if (p.armed) return p.row==Panel::Save ?
            L"Overwrite this slot? The previous state becomes the backup." :
            L"Confirm again to load. Undo load restores this moment.";
        if (p.row==Panel::Backup) return L"Loading a backup preserves the current save.";
        if (p.row==Panel::Save) return L"Each slot keeps one backup.";
        return opt[PauseOnLoad] ? L"Pause after loading." :
                                  L"Resume immediately after loading.";
    }
    void key(int x,int y,int dx,const wchar_t* name) {
        box(x,y-12,dx,25,0x1a2b3f);
        rect(x,y-12,dx,25,0x697c90);
        label(x+dx/2,y-1,dx-2,name,15,paper,DT_CENTER);
    }
    std::wstring controlHint(const Panel& p){
        if(p.mode==Panel::Conflict){
            auto owner=bindings::action(opt.layout(p.device),p.duplicate/2);
            return std::wstring(L"Already used by ")+owner+(opt.mapping(p.device)[p.slot()]?L". Swap bindings?":L". Move it here?");
        }
        if(p.mode==Panel::Listening){
            if(p.reserved)return L"Reserved shortcut. Choose another input or cancel.";
            return p.device==Keyboard ? L"Press a keyboard key. Esc cancels." :
                L"Press a button, pull a trigger or move a stick. Back cancels.";
        }
        if(p.row==p.deviceRow)return L"Each device has its own bindings.";
        if(p.row==p.presetRow)return L"Each preset keeps your edits.";
        if(p.row==p.size())return std::wstring(p.armed?L"Reset ":L"Restore ")+
            (opt.layout(p.device)==ModernLayout?L"Modern":L"Original")+
            (p.device==Keyboard?L" keyboard":L" controller")+(p.armed?L" bindings?":L" bindings.");
        if(p.row>p.size())return L"Save settings and return to the game.";
        if(p.slider())return items[Deadzone].hint;
        const int command=p.row-p.bindingRow();
        const bool modern=opt.layout(p.device)==ModernLayout;
        if(command==(modern?bindings::West:bindings::South))
            return modern ? L"Reveal dialogue. Hold to charge, then tap at Capture Chance." :
                L"Hold to charge, then tap at Capture Chance.";
        if(command==bindings::East || (modern && command==bindings::South))
            return modern && command==bindings::South ? L"Also confirms. Hold to keep jumping in combat." : L"Hold to keep jumping in combat.";
        return p.gamepad ? L"Left / Right selects a slot. A assigns. X clears. B resumes." :
            L"Left / Right selects a slot. Enter assigns. Del or right-click clears.";
    }
    void footer(const Panel& p) {
        int y=p.bottom(), cy=y+75;
        auto controls=p.controls()?controlHint(p):std::wstring{};
        auto hint=p.failed ? L"Could not save settings. Close again to use them for this session."
                 : p.mode==Panel::Rename ? L"Delete clears the name. Leave blank for the default."
                 : p.tab==States ? stateHint(p)
                 : p.page==Panel::Shortcuts ? L"Fixed shortcuts"
                 : p.controls() ? controls.c_str()
                 : p.row==p.size() ? (p.armed ? L"Confirm reset. Move away to cancel." : L"Restore defaults on this page.")
                 : p.row>p.size() ? (p.page==Panel::Main?L"Save settings and resume.":L"Back to the previous page.")
                 : p.recordRow() ? (p.gamepad ? L"A starts or stops recording." :
                    opt.recordShortcut()?L"F8 starts or stops recording.":L"Use Enter. F8 is bound to a game control.")
                 : p.page==Panel::CapturePage && p.shotResult ? p.shotResult
                 : p.page==Panel::CapturePage ? L"Loading a state ends the recording."
                 : p.disabled(p.id()) && p.id()!=Disc ? L"Enable GPU rendering under Video > More video."
                 : p.page==Panel::More ? (p.gamepad?L"B returns to Video.":L"Esc returns to Video.")
                 : p.id()==HD2D ?
                    (p.gamepad?L"Hold Y and tap Left or Right to compare.":L"Hold Space and tap Left or Right to compare.")
                 : p.tab==Game && p.row<3 ? (p.gamepad?L"Hold Y to preview.":L"Hold Space to preview.")
                 : p.grouped() ? (p.gamepad ? L"D-pad to adjust. B saves and resumes." : L"Click or use arrow keys. Esc saves and resumes.")
                 : p.id()==EditEffects ? (p.gamepad?L"A opens the custom mix.":L"Enter opens the custom mix.")
                 : items[p.id()].hint;
        label(328,y+21,602,hint,17,p.failed ? 0xffaa89 : p.mode!=Panel::Browse?bright:muted,DT_CENTER,false,false);
        box(26,y+42,604,1,0x625943);
        if(p.mode!=Panel::Browse){
            if(p.mode==Panel::ChooseProfile){
                key(30,cy,56,p.gamepad?L"B":L"Esc");
                label(96,cy-1,96,L"Back",16,muted);
                if(p.canSwitch){
                    key(151,cy,56,p.gamepad?L"A":L"Enter");
                    label(213,cy-1,86,L"Select",16,muted);
                }
                box(306,cy-21,167,42,0x1c3047);
                rect(306,cy-21,167,42,divider);
                key(314,cy,30,p.gamepad?L"X":L"R");
                label(354,cy-1,115,L"Rename active",16,paper);
                box(490,cy-21,140,42,0x1c3047);
                rect(490,cy-21,140,42,gold);
                label(560,cy-1,132,L"Back",18,bright,DT_CENTER);
                return;
            }
            if(p.mode==Panel::Rename){
                key(30,cy,48,L"Esc");
                label(89,cy-1,164,L"Cancel",16,muted);
                for(int i=0;i<2;++i){
                    int x=i?490:333;
                    box(x,cy-21,140,42,i?0x1c3047:0x17333f);
                    rect(x,cy-21,140,42,i?gold:water);
                    label(x+70,cy-1,134,i?L"Cancel":L"Save name",18,i?bright:water,DT_CENTER);
                }
                return;
            }
            bool conflict=p.mode==Panel::Conflict;
            key(30,cy,60,conflict?(p.gamepad?L"A":L"Enter"):(p.gamepad?L"Back":L"Esc"));
            label(100,cy-1,174,conflict?L"Confirm change":L"Cancel",16,muted);
            auto change=conflict?(opt.mapping(p.device)[p.slot()]?L"Swap":L"Move"):L"Clear binding";
            for(int i=0;i<2;++i){
                int x=i?490:333;
                box(x,cy-21,140,42,i?0x17333f:0x1c3047);
                rect(x,cy-21,140,42,i?water:gold);
                label(x+70,cy-1,134,i?L"Cancel":change,18,i?water:bright,DT_CENTER);
            }
            return;
        }
        key(30,cy,p.gamepad?68:42,p.gamepad?L"LB / RB":L"Tab");
        label(p.gamepad?107:81,cy-1,57,L"Tabs",16,muted);
        if (p.tab==States) {
            key(160,cy,p.gamepad?30:55,p.gamepad?L"A":L"Enter");
            label(p.gamepad?198:223,cy-1,85,L"Confirm",16,muted);
            if (!checkpoint::can_undo()) {
                key(310,cy,40,p.gamepad?L"B":L"Esc");
                label(358,cy-1,95,p.armed?L"Cancel":L"Resume",16,muted);
            }
        } else if (p.folderRow() || p.controls()) {
            box(145,cy-21,174,42,0x1c3047);
            rect(145,cy-21,174,42,0x64748a);
            key(155,cy,29,p.gamepad?(p.controls()?L"Y":L"X"):L"O");
            label(195,cy-1,117,p.controls()?L"PC shortcuts":L"Capture",17,paper);
        } else if (p.tab==Video) {
            key(149,cy,p.gamepad?29:58,p.gamepad?L"Y":L"Space");
            label(p.gamepad?186:215,cy-1,110,L"Hold to view",16,muted);

        } else {
            key(170,cy,38,p.gamepad?L"B":L"Esc");
            label(217,cy-1,92,p.page==Panel::Main?L"Resume":L"Back",16,muted);
        }
        for (int n=(p.tab==States && !checkpoint::can_undo()) || p.page==Panel::Shortcuts?1:0; n<2; ++n) {
            bool on=p.tab==States ? p.row==(n?Panel::Resume:Panel::Undo) : p.row==p.size()+n;
            int x=n ? 490 : 333;
            gradient(x,cy-21,140,42,on ? bright : n?0x264b54:0x1c3047,on ? brass : n?0x17333f:0x122136);
            rect(x,cy-21,140,42,on ? cream : n ? 0x68a9a7:0x64748a);
            label(x+70,cy-1,134,n?(p.page==Panel::Main?L"Resume":L"Back"):p.tab==States?(on && p.armed?L"Confirm undo":L"Undo load"):
                  p.armed?L"Confirm reset":p.resetLabel(),
                  18,on?ink:n?water:paper,DT_CENTER);
        }
    }
};
} // namespace

#include "startup.inc"

static SDL_Texture* toast;
void clear_banner() {
    if (toast) SDL_DestroyTexture(toast);
    toast=nullptr;
}
void banner(SDL_Renderer* r,int w,int h,const std::wstring& message) {
    constexpr int wide=460, tall=48;
    static std::wstring last;
    if (!toast || last!=message) {
        if (!toast) toast=SDL_CreateTexture(r, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STATIC, 2*wide, 2*tall);
        Canvas c(2,wide,tall);
        if (!c.bits || !toast) return;
        c.gradient(0,0,wide,tall,0x213b52,deep);
        c.rect(0,0,wide,tall,shadow,2);
        c.rect(2,2,wide-4,tall-4,brass);
        c.diamond(20,tall/2,5,gold);
        c.diamond(wide-20,tall/2,5,gold);
        c.label(wide/2,tall/2-1,wide-56,message.c_str(),18,cream,DT_CENTER);
        GdiFlush();
        SDL_UpdateTexture(toast,nullptr,c.bits,wide*8);
        last=message;
    }
    float s=std::min((w-8.f)/wide,std::max(1.f,h/800.f));
    SDL_FRect box{(w-wide*s)/2,6*s,wide*s,tall*s};
    SDL_RenderTexture(r,toast,nullptr,&box);
}

void Panel::layout(int w,int h) {
    // Every tab uses the same canvas. Only a window resize changes its bounds.
    float scale=std::min({float(w-8)/width,float(h-8)/height(),std::max(1.f,std::min(w/960.f,h/720.f))});
    scale=std::max(.1f,scale);
    float a=std::round(width*scale), b=std::round(height()*scale);
    rect={std::floor((w-a)/2),std::floor((h-b)/2),a,b};
}

void Panel::clear() {
    if (texture) SDL_DestroyTexture(texture);
    texture=nullptr;
    if(page!=Main)back();
    cancel();
    axisX=axisY=0;
    preview=armed=false;
    dirty=true;
}

void Panel::show(SDL_Renderer* r,int w,int h) {
    layout(w,h);
    int s=std::clamp(int(std::ceil(rect.w/width)),2,4);
    // A bilinear sample skips fine strokes when shrinking by more than 2x.
    const bool small=rect.w<width;
    int tw=small ? int(rect.w) : width*s, th=small ? int(rect.h) : height()*s;
    if (texture && (texture->w!=tw || texture->h!=th)) {
        SDL_DestroyTexture(texture);
        texture=nullptr;
    }
    if (!texture) {
        texture=SDL_CreateTexture(r,SDL_PIXELFORMAT_XRGB8888,SDL_TEXTUREACCESS_STATIC,tw,th);
        if (!texture) sat_fatal("Settings texture: %s",SDL_GetError());
        SDL_SetTextureScaleMode(texture,SDL_SCALEMODE_LINEAR);
        dirty=true;
    }
    if (dirty) {
        Canvas c(s,width,height());
        if (!c.bits) sat_fatal("Cannot create settings canvas");
        c.header(*this);
        c.tabs(*this);
        if(mode==ConfirmQuit)c.quit(*this);
        else if(mode==ChooseProfile)c.profiles(*this);
        else if (tab==States) {
            for (int i=0;i<3;++i) c.stateCard(*this,i);
            for (int i=SlotSetting;i<Undo;++i) c.option(*this,i,rowTop(i));
        }
        else {
            if(controls())c.controlsHeader(*this);
            for(int j=0;j<visible();++j){
                int i=start()+offset+j,y=rowTop(i);
                if(grouped() && (i==0 || i==secondGroup()))c.group(*this,i);
                if(controls())c.binding(*this,i,y);
                else if(page==Shortcuts)c.shortcut(*this,i,y);
                else c.option(*this,i,y);
            }
            c.scrollbar(*this);
        }
        if(mode!=ConfirmQuit)c.footer(*this);
        GdiFlush();
        if (small) {
            Canvas thumb(1,tw,th);
            if (!thumb.bits) sat_fatal("Cannot create small settings canvas");
            SetStretchBltMode(thumb.dc,HALFTONE);
            SetBrushOrgEx(thumb.dc,0,0,nullptr);
            StretchBlt(thumb.dc,0,0,tw,th,c.dc,0,0,width*s,height()*s,SRCCOPY);
            GdiFlush();
            if (!SDL_UpdateTexture(texture,nullptr,thumb.bits,tw*4)) sat_fatal("Settings upload: %s",SDL_GetError());
        } else if (!SDL_UpdateTexture(texture,nullptr,c.bits,tw*4)) sat_fatal("Settings upload: %s",SDL_GetError());
        dirty=false;
    }
    SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r,0,4,14,119);
    SDL_RenderFillRect(r,nullptr);
    if(mode==ConfirmQuit){
        SDL_FRect from{(quitX-50)*float(tw)/width,(quitY()-116)*float(th)/height(),428.f*tw/width,202.f*th/height()};
        SDL_FRect to{rect.x+(quitX-50)*rect.w/width,rect.y+(quitY()-116)*rect.h/height(),428*rect.w/width,202*rect.h/height()};
        SDL_RenderTexture(r,texture,&from,&to);
        return;
    }
    SDL_FRect shade{rect.x+4,rect.y+6,rect.w,rect.h};
    SDL_SetRenderDrawColor(r,0,0,0,145);
    SDL_RenderFillRect(r,&shade);
    SDL_RenderTexture(r,texture,nullptr,&rect);
}
} // namespace settings
