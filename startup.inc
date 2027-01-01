// PC presentation for the US title and internal save selector. The game's
// button handling, selection, timers, file operations and native framebuffer
// remain authoritative. Unknown screens always go through the normal display.
namespace startup {
enum Screen { Native, Prompt, Menu, Loading, Action, Choose, ConfirmErase, Opening };
struct File {
    int route=0,hours=0,minutes=0;
    std::wstring place;
    bool operator==(const File&) const = default;
};
struct Page {
    Screen screen=Native;
    bool erase=false,yes=false;
    int slot=0;
    std::array<File,3> files{};
    std::wstring profile;
    std::array<int,4> keys{};
    bool operator==(const Page&) const = default;
};
struct Artwork {
    SDL_Texture* texture=nullptr;
    Page page{};
    int width=0,scale=0;
    std::vector<Ink> backdrop;
    void clear(){
        if(texture)SDL_DestroyTexture(texture);
        *this={};
    }
} screenArt,videoArt;

// The read-only mirror of P004's file summaries (002A0CB4), including
// the story flag that conceals the parallel until its reveal. Use the
// current in-memory bank, never the unvalidated file on disk.
bool read_files(Page& p){
    if(ld32(0x0600c0d0)!=0x06017d40 || ld32(0x002920d8)!=0x002a0cb4 || ld8(0x002fba14))return false;
    for(int i=0;i<3;++i){
        if(!ld8(0x002e1028+i))continue;
        const unsigned base=0x002e1104+i*0x240;
        auto& out=p.files[i];
        out.hours=std::min(99u,ld16(base+0x1bb));
        out.minutes=ld16(base+0x1bd);
        const auto flags=ld32(base+0x1c1);
        out.route=flags&0x40000000 ? 1 : flags&0x20000000 ? 2 : flags&0x10000000 ? 3 : flags&0x08000000 ? 2 : 0;
        if(!(ld8(base+45)&32) && out.route!=3)out.route=5;

        // P002 maps the room to a name index. P506 stores a sequence of
        // byte-counted strings, with the font's period in the '8' position.
        const unsigned room=ld16(base+6);
        if(room>=1024 || out.minutes>=60)return false;
        const unsigned place=ld8(0x06020348+room*8+5);
        if(place>19)return false;
        unsigned address=0x06055280;
        for(unsigned j=0;j<=place;++j){
            const unsigned bytes=ld16(address);
            if(!bytes || bytes>48 || (bytes&1) || ld16(address+2+bytes))return false;
            if(j==place)for(unsigned k=2;k<=bytes;k+=2){
                const unsigned ch=ld16(address+k);
                if(ch<32 || ch>126)return false;
                out.place+=ch=='8'?L'.':wchar_t(ch);
            }
            address+=bytes+4;
        }
    }
    return true;
}

bool identify(const Frame& f,Page& p,int& light){
    if(f.w==704 && f.h==480){
        const auto phase=ld32(0x060efb4c),choice=ld32(0x060efb48);
        if(phase<4 || phase>7 || choice>1)return false;
        // BOOT remains resident during Sound Test, and gets replaced
        // before its loading picture goes away. Check the picture too.
        if(phase!=7 && (ld32(0x06010000)!=0xa0070009 || ld32(0x06010004)!=0xa0320009))return false;
        const auto anchor=f.px[219*704+390];
        const int fade=208-int(anchor>>16);
        auto match=[&](int x,int y,int r,int g,int b){
            return f.px[y*704+x]==unsigned((std::max(0,r-fade)<<16)|(std::max(0,g-fade)<<8)|std::max(0,b-fade));
        };
        if(fade<0 || fade>=208 || !match(390,219,208,200,168) || !match(332,168,176,80,0) ||
            !match(445,112,208,200,152) || !match(117,275,176,80,0))return false;
        if(fade && screenArt.page.screen!=Menu && screenArt.page.screen!=Prompt)return false;
        p.screen=phase==4 ? Prompt : phase==5 ? Menu : Loading;
        p.slot=choice;
        light=(208-fade)*255/208;
    }else if(f.w==352 && f.h==240){
        if(ld32(0x06030000)!=0xa0020009 || ld32(0x06030004)!=0xa0120009 ||
           ld32(0x0603665c)!=0x0603076c || ld32(0x06036634)!=0)return false;
        const auto stage=ld32(0x06036630);
        // Stage 8 is the internal-device erase prompt. Keep unknown
        // prompts, device errors and other devices on the native path.
        if(stage!=0 && stage!=1 && stage!=4 && stage!=8 && stage!=10)return false;
        const bool hasSlot=stage==4 || stage==8 || stage==10;
        if(ld32(0x0603663c)>1 || (hasSlot && ld32(0x06036638)>=3))return false;
        p.erase=ld32(0x0603663c)==1;
        p.slot=hasSlot ? int(ld32(0x06036638)) : 0;
        if(!read_files(p))return false;
        const bool empty=p.files[0].place.empty() && p.files[1].place.empty() && p.files[2].place.empty();
        if(stage==8){
            if(!p.erase || ld32(0x06036640)>1)return false;
            // The bank can refresh during the write, one field before
            // the dispatcher returns to Begin. Never offer Yes on a blank.
            p.screen=p.files[p.slot].place.empty()?Choose:ConfirmErase;
            p.yes=ld32(0x06036640)==0;
        }else p.screen=stage==10 ? Opening : (stage==4 || (stage==0 && empty)) ? Choose : Action;
        if(stage==0 || stage==10){
            // Use the original internal-device panel to follow its fade.
            light=std::min(255u,(f.px[24*352+16]&255)*255/126);
        }
    }else return false;
    int n=0;
    if(opt[SaveProfile] || !opt.names[0].empty())p.profile=opt.profile();
    for(auto cmd:{bindings::Start,bindings::South})for(auto device:{Keyboard,Controller}){
        const auto& map=opt.mapping(device);
        p.keys[n++]=map[2*cmd]?map[2*cmd]:map[2*cmd+1];
    }
    return true;
}

std::wstring buttons(const Page& p,int pos){
    std::wstring hint;
    for(auto d:{Keyboard,Controller}){
        if(!p.keys[pos+d])continue;
        auto name=bindings::name(d,p.keys[pos+d]);
        const auto suffix=name.find(L"  (");
        if(suffix!=name.npos)name.resize(suffix);
        if(!hint.empty())hint+=L"  /  ";
        hint+=name;
    }
    return hint.empty() ? L"F1   Controls" : hint;
}

// Keep the logo and the desert painted by BOOT, sampled only from
// the player's current picture. Feather the horizon into a wider sky.
// The source text begins at y=340. It is replaced by PC-size type.
void sky(Canvas& c,const Frame& f,bool title){
    const int mid=c.w*c.s/2;
    const int edge=mid-325*c.s;
    for(int y=0;y<c.h*c.s;++y){
        int row=y/c.s;
        Ink night=blend(0x182d47,0x060c19,std::min(220,std::max(0,row-315)),220);
        if(!title){
            int glow=std::max(0,185-std::abs(330-row));
            night=blend(0x0a172b,0x533448,glow,185);
        }
        auto pixels=c.bits+y*c.w*c.s;
        if(!title || row>370){
            std::fill_n(pixels,c.w*c.s,night);
            continue;
        }
        // The first letters start seven rows into the picture.
        const int v=y<37*c.s ? 48*c.s+y*6/37 : y+17*c.s;
        const auto* src=f.px.data()+(v/c.s)*704;
        auto sample=[&](int x){return blend(src[x],src[704+x],v%c.s,c.s);};
        const int top=std::clamp(37-row,0,37);
        const int bottom=std::clamp(row-276,0,94);
        for(int x=0;x<c.w*c.s;++x){
            int u=x-mid+352*c.s;
            // Extend the sunset outwards without pulling the logo or
            // the original prompt into the edges of a wide viewport.
            const int dist=std::max(0,std::abs(x-mid)-310*c.s);
            if(dist){
                int d=dist*42*c.s/std::max(42*c.s,edge+15*c.s);
                u=352*c.s+(x<mid?-1:1)*(310*c.s+std::min(40*c.s,d));
            }
            Ink tone;
            if(dist){
                const int spread=std::max(0,dist-20*c.s);
                // Fan the receding clouds about the horizon. Only the
                // sky strips outside the lettering take part.
                const int sy=std::clamp(v-(v-248*c.s)*spread/(520*c.s+spread),48*c.s,389*c.s);
                const auto* skyRow=f.px.data()+(sy/c.s)*704;
                auto horizontal=[&](const uint32_t* start){
                    return blend(start[u/c.s],start[u/c.s+1],u%c.s,c.s);
                };
                tone=blend(horizontal(skyRow),horizontal(skyRow+704),sy%c.s,c.s);
            }else tone=blend(sample(u/c.s),sample(u/c.s+1),u%c.s,c.s);
            int radius=std::abs(x-mid)/c.s;
            int centre=std::clamp(262-radius,0,116);
            int low=std::clamp((row-292)*9,0,255);
            int shade=std::max({top*255/37,(low*centre+bottom*255/94*(116-centre))/116,
                std::min(229,dist*229/std::max(edge+15*c.s,82*c.s))});
            pixels[x]=blend(tone,night,shade,255);
        }
    }

    // Three receding ridgelines, generated in logical coordinates so
    // that changing output resolution never moves the horizon.
    for(int layer=0;layer<3;++layer){
        int seed=17+layer*101;
        auto nudge=[&](int range){seed=(seed*251+83)%65521;return seed%range;};
        int a=-1,b=0;
        for(int x=0;x<c.w;++x){
            int dx=std::abs(x-c.w/2);
            int slope=std::clamp((dx-100)*80/std::max(1,c.w/2-100),0,80);
            if(x==0)b=400-slope;
            if(x>=a){
                int gap=4+nudge(17);
                int z=(title?414:351)+layer*54-slope+nudge(32)-16;
                if(!x)b=z;
                const Ink ridge=layer==0 ? 0x15263c : layer==1 ? 0x0e1b31 : 0x091326;
                for(int u=0;u<gap && x+u<c.w;++u){
                    int top=b+(z-b)*u/gap+nudge(3);
                    c.box(x+u,top,1,c.h-top,ridge);
                }
                b=z;
                a=x+gap;
            }
        }
    }
    c.gradient(0,561,c.w,39,0x091326,0x040a14);
    unsigned rng=751;
    for(int i=0;i<c.w/2;++i){
        auto next=[&](){rng=rng*1664525u+1013904223u;return rng>>8;};
        const int x=next()%c.w,y=next()%(title?410:246);
        if(title && std::abs(x-c.w/2)<325 && y>26)continue;
        if(!title && std::abs(x-c.w/2)<175 && y>31 && y<204)continue;
        if(i%41==0){
            c.line(x-3,y,x+4,y,0x8e9fb0);
            c.line(x,y-4,x,y+5,0x9ba5aa);
        }
        c.box(x,y,1,1,i%9 ? 0x62758e : 0xfde4a3);
    }
}

void rule(Canvas& c,int gap,int reach,int y){
    for(int dir:{1,-1}){
        int x=c.w/2+dir*gap,end=c.w/2+dir*reach;
        c.poly({{x,y-1},{end,y},{x,y+2}},brass);
        c.line(x+dir*8,y+4,end-dir*22,y+4,0x76553b);
        c.diamond(x,y,5,gold);
        c.diamond(x,y,2,deep);
        c.diamond(x-dir*10,y,2,cream);
    }
}

void choice(Canvas& c,int x,int y,int half,const wchar_t* text,bool focus,bool erase=false){
    const int l=x-half,r=x+half;
    Ink accent=erase ? 0xff9887 : bright;
    if(focus){
        c.poly({{l-16,y},{l+4,y-20},{r-4,y-20},{r+16,y},{r-4,y+20},{l+4,y+20}},accent);
        c.poly({{l-13,y},{l+5,y-18},{r-5,y-18},{r+13,y},{r-5,y+18},{l+5,y+18}},erase?0x572532:0x253e54);
        c.gradient(l+6,y-17,2*half-12,34,erase?0x7d3a3e:0x325369,erase?0x441929:0x122338);
        for(int a:{-1,1}){
            c.diamond(x+(half-4)*a,y,6,accent);
            c.diamond(x+(half-4)*a,y,3,shadow);
            c.diamond(x+(half+23)*a,y,3,accent);
        }
    }
    c.label(x,y-1,2*half-20,text,22,focus?cream:muted,DT_CENTER,true);
}

void title_page(Canvas& c,const Page& p){
    const int x=c.w/2;
    rule(c,161,299,349);
    c.label(x,351,316,L"P A R A L L E L S",30,shadow,DT_CENTER,true);
    c.label(x,349,316,L"P A R A L L E L S",30,bright,DT_CENTER,true);
    if(p.screen==Prompt){
        choice(c,x,429,137,L"Press Start",true);
        c.label(x,474,530,buttons(p,0).c_str(),18,cream,DT_CENTER);
    }else if(p.screen==Menu){
        choice(c,x,411,137,L"Start Game",p.slot==0);
        choice(c,x,457,137,L"Sound Test",p.slot==1);
        c.label(x,501,580,(buttons(p,2)+L"    Confirm").c_str(),16,muted,DT_CENTER);
    }else{
        c.star(x,410,11);
        c.label(x,453,360,L"Loading",22,cream,DT_CENTER,true);
    }
    auto settings=p.profile.empty()?L"F1    Settings":L"F1    Settings     \u00b7     "+p.profile;
    c.label(x,542,540,settings.c_str(),16,gold,DT_CENTER);
    c.label(x,575,705,L"\u00a9 CLIMAX 1996     \u00b7     DISTRIBUTED BY SEGA ENTERPRISES, LTD.",13,muted,DT_CENTER,false,false);
}

void file_row(Canvas& c,int x,int y,const File& file,int i,bool focus,bool erase){
    constexpr int w=421;
    const Ink edge=focus ? (erase?0xff9585:bright) : 0x65738a;
    c.box(x+3,y+4,w,88,0x060d19);
    c.gradient(x,y,w,88,focus?(erase?0x65303b:0x31516a):0x192d46,focus?(erase?0x331727:0x112238):0x0d192d);
    c.rect(x,y,w,88,edge,focus?2:1);
    if(focus){
        c.rect(x+4,y+4,w-8,80,erase?0x9b5760:0x957e5b);
        c.diamond(x,y+44,10,edge);
        c.diamond(x,y+44,5,deep);
        c.diamond(x,y+44,2,cream);
    }
    c.label(x+43,y+43,53,(L"0"+std::to_wstring(i+1)).c_str(),28,focus?cream:gold,DT_CENTER,true);
    c.box(x+78,y+17,1,54,edge);
    if(file.place.empty()){
        c.label(x+101,y+43,w-118,L"New Game",22,focus?cream:paper,DT_LEFT,true);
        return;
    }
    const wchar_t* routes[]={L"I",L"II",L"III",L"IV",L"V",L"?"};
    c.label(x+100,y+29,199,(std::wstring(L"Parallel ")+routes[file.route]).c_str(),22,focus?cream:paper,DT_LEFT,true);
    c.label(x+101,y+59,235,file.place.c_str(),18,focus?paper:muted);
    std::wstring clock=std::to_wstring(file.hours)+(file.minutes<10?L":0":L":")+std::to_wstring(file.minutes);
    c.label(x+w-24,y+29,91,L"PLAY TIME",13,focus?bright:gold,DT_RIGHT);
    c.label(x+w-24,y+56,90,clock.c_str(),21,paper,DT_RIGHT);
}

void file_page(Canvas& c,const Page& p){
    int x=c.w/2;
    c.star(x,44,12);
    rule(c,158,272,82);
    c.label(x,82,310,L"DARK SAVIOR    /    PARALLELS",17,gold,DT_CENTER);
    c.label(x,130,600,L"Game Files",38,cream,DT_CENTER,true);
    bool active=p.screen==Action;
    bool empty=p.files[0].place.empty() && p.files[1].place.empty() && p.files[2].place.empty();
    const bool confirm=p.screen==ConfirmErase;
    const std::wstring hint=confirm ? L"Erase File 0"+std::to_wstring(p.slot+1)+L"? This cannot be undone." :
        p.screen==Opening?L"Loading game" : active?L"Choose an action" :
        p.erase?L"Choose a file to erase":empty?L"Choose a file for your new game":L"Choose a file to play";
    c.label(x,181,630,hint.c_str(),19,p.erase?0xffb5a1:paper,DT_CENTER);
    if(!empty){
        if(confirm){
            choice(c,x-232,334,68,L"Yes",p.yes,true);
            choice(c,x-232,388,68,L"No",!p.yes);
        }else if(active){
            choice(c,x-232,334,68,L"Begin",!p.erase);
            choice(c,x-232,388,68,L"Erase",p.erase,true);
        }else{
            c.star(x-232,327,12);
            c.label(x-232,362,178,p.erase?L"Erase":L"Begin",24,p.erase?0xffb5a1:cream,DT_CENTER,true);
            c.label(x-232,395,178,(L"File 0"+std::to_wstring(p.slot+1)).c_str(),17,muted,DT_CENTER);
        }
    }
    for(int i=0;i<3;++i)
        file_row(c,x+(empty?-210:-98),213+i*103,p.files[i],i,!active && i==p.slot,p.erase);
    c.diamond(x,539,4,brass);
    c.line(x-257,539,x-12,539,0x5c5147);
    c.line(x+12,539,x+257,539,0x5c5147);
    auto suffix=p.profile.empty()?L"":L"      \u00b7      "+p.profile;
    c.label(x,566,690,(buttons(p,2)+L"    Confirm      \u00b7      F1    Settings"+suffix).c_str(),17,muted,DT_CENTER);
}
} // namespace startup

bool at_title(const Frame& f){
    if(f.w!=704 || f.h!=480)return false;
    startup::Page page;
    int light=255;
    return startup::identify(f,page,light) && light==255 &&
           (page.screen==startup::Prompt || page.screen==startup::Menu);
}

void clear_startup(){
    startup::screenArt.clear();
    startup::videoArt.clear();
}

bool draw_startup(SDL_Renderer* r,int w,int h,const Frame& f){
    using namespace startup;
    Page page;
    int light=255;
    if(!opt[StartupStyle] || !identify(f,page,light)){
        if(screenArt.texture || videoArt.texture)clear_startup();
        return false;
    }
    // A recording may have a different shape and DPI from the player.
    // Alternating between them must not rebuild the title every field.
    auto& cached=SDL_GetRenderTarget(r) ? videoArt : screenArt;
    if(!recording::active && videoArt.texture)videoArt.clear();
    const int width=std::clamp(int(std::round(300.*w/h))*2,720,2160);
    const int scale=h>700 ? 2:1;
    if(cached.width!=width || cached.scale!=scale)cached.clear();
    if(!cached.texture || !(cached.page==page)){
        if(&cached==&screenArt && (page.screen==ConfirmErase || cached.page.screen==ConfirmErase))
            sat_note("File menu: %s at field %llu",page.screen!=ConfirmErase ? "left erase prompt" :
                     page.yes ? "erase Yes" : "erase No",sat_vblanks());
        Canvas c(scale,width,600);
        if(!c.bits)return false;
        const bool title=page.screen<=Loading;
        if(cached.backdrop.empty() || (cached.page.screen<=Loading)!=title){
            sky(c,f,title);
            GdiFlush();
            cached.backdrop.assign(c.bits,c.bits+width*600*scale*scale);
        }else std::copy(cached.backdrop.begin(),cached.backdrop.end(),c.bits);
        if(title)title_page(c,page);
        else file_page(c,page);
        GdiFlush();
        if(!cached.texture){
            cached.texture=SDL_CreateTexture(r,SDL_PIXELFORMAT_XRGB8888,SDL_TEXTUREACCESS_STATIC,width*scale,600*scale);
            if(!cached.texture)return false;
            SDL_SetTextureScaleMode(cached.texture,SDL_SCALEMODE_LINEAR);
        }
        if(!SDL_UpdateTexture(cached.texture,nullptr,c.bits,4*scale*width)){
            cached.clear();
            return false;
        }
        cached.page=page;
        cached.width=width;
        cached.scale=scale;
    }
    SDL_SetTextureColorMod(cached.texture,light,light,light);
    float k=std::min(float(w)/width,float(h)/600);
    SDL_FRect area{(w-width*k)/2,(h-600*k)/2,width*k,600*k};
    return SDL_RenderTexture(r,cached.texture,nullptr,&area);
}
