// Private hidden-window test host. Only this test reads a GPU texture
// back to the CPU, and only on explicitly requested capture fields.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <SDL3/SDL.h>
#include "video.h"
#include "sh2.h"
#include "stair_camera.h"
#include "gpu_scene.h"
#include <fstream>
#include <map>
#include <memory>
static bool SDLCALL inspect(SDL_Renderer*);
#define SDL_RenderPresent inspect
#define host_open usual_open
#define host_pace usual_pace
#define host_pad usual_pad
#include "build/runtime/host.cpp"
#undef host_pad
#undef host_pace
#undef SDL_RenderPresent
#undef host_open

// Keep original-renderer comparisons and experimental filters isolated
// from player settings, including INI files written by older builds.
bool host_open(){
    if(!usual_open())return false;
    textureFilters.characters=SDL_getenv("DS_TEST_FILTER_ACTORS")!=nullptr;
    textureFilters.environments=SDL_getenv("DS_TEST_FILTER_WORLD")!=nullptr;
    world_view::fixDepth=!SDL_getenv("DS_TEST_ORIGINAL_DEPTH");
    world_view::continuousWater=!SDL_getenv("DS_TEST_LOCAL_WATER");
    return true;
}

using Microsoft::WRL::ComPtr;
static Uint64 start_ns,read_ns;
static unsigned read_count;
static ComPtr<ID3D11DeviceContext> context;
static ComPtr<ID3D11Query> marker;
static int pending=-1;

void host_pace(uint64_t now) {
    if(SDL_getenv("DS_PACED"))usual_pace(now);
    start_ns=SDL_GetTicksNS();
}
uint16_t host_pad(){
    if(marker)pending=int(context->GetData(marker.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK);
    usual_pad();
    read_ns=SDL_GetTicksNS();
    ++read_count;
    return 0;
}

static Frame capture(SDL_Renderer* renderer,const char* prefix="gpu-"){
    auto tex=enhanced;
    if(!tex){sat_note("GPU: native display at field %llu",sat_vblanks());return {};}
    auto d=static_cast<ID3D11Device*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
            SDL_PROP_RENDERER_D3D11_DEVICE_POINTER,nullptr));
    auto b=static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(SDL_GetTextureProperties(tex),
            SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER,nullptr));
    D3D11_TEXTURE2D_DESC desc;
    b->GetDesc(&desc);
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> copy;
    if(FAILED(d->CreateTexture2D(&desc,nullptr,&copy)))sat_fatal("Cannot create staging texture");
    ComPtr<ID3D11DeviceContext> ctx;d->GetImmediateContext(&ctx);
    ctx->CopyResource(copy.Get(),b);
    D3D11_MAPPED_SUBRESOURCE map{};
    if(FAILED(ctx->Map(copy.Get(),0,D3D11_MAP_READ,0,&map)))sat_fatal("GPU test readback failed");
    Frame f;
    f.w=tex->w;f.h=tex->h;f.px.resize(size_t(f.w)*f.h);
    for(int y=0;y<f.h;y++){
        auto row=static_cast<uint8_t*>(map.pData)+y*map.RowPitch;
        for(int x=0;x<f.w;x++,row+=4)f.px[y*f.w+x]=(row[0]<<16)|(row[1]<<8)|row[2];
    }
    ctx->Unmap(copy.Get(),0);
    write_png(g_cfg.out+"/"+prefix+std::to_string(sat_vblanks())+".png",f);
    return f;
}

// Capture the composed picture, including display-resolution text. The
// underlying GPU surface alone intentionally contains only the clean panel.
static void sample_screen(SDL_Renderer* r,const char* prefix){
    SDL_Surface* pixels=SDL_RenderReadPixels(r,nullptr);
    SDL_Surface* rgb=pixels?SDL_ConvertSurface(pixels,SDL_PIXELFORMAT_XRGB8888):nullptr;
    if(!rgb)sat_fatal("Screen capture: %s",SDL_GetError());
    Frame f;
    f.w=rgb->w;f.h=rgb->h;f.px.resize(f.w*f.h);
    for(int y=0;y<f.h;++y)
        std::memcpy(f.px.data()+y*f.w,static_cast<uint8_t*>(rgb->pixels)+y*rgb->pitch,4*f.w);
    write_png(g_cfg.out+"/"+prefix+std::to_string(sat_vblanks())+".png",f);
    SDL_DestroySurface(rgb);
    SDL_DestroySurface(pixels);
}
static void font_sample(SDL_Renderer* r,const char* prefix){
    int w=(352+2*visible_border())*4;
    SDL_Texture* target=SDL_CreateTexture(r,SDL_PIXELFORMAT_XRGB8888,SDL_TEXTUREACCESS_TARGET,w,960);
    if(!target || !SDL_SetRenderTarget(r,target))sat_fatal("Font test target: %s",SDL_GetError());
    // Compare glyphs in raw texture coordinates, including the guard columns.
    // verify_wide checks the separate display fit on an actual window.
    const SDL_FRect area{0,0,float(w),960};
    SDL_RenderTexture(r,enhanced?enhanced:image,nullptr,&area);
    dialogue::draw(r,area,visible_border(),ui::opt[ui::Brightness],ui::opt[ui::Colour]);
    sample_screen(r,prefix);
    SDL_SetRenderTarget(r,nullptr);
    SDL_DestroyTexture(target);
    sat_note("Font sample %s: mapped=%d enabled=%d",prefix,dialogue::page.visible,dialogue::page.enabled);
}

// Crops at render resolution from the very same paused field.
static void pair_preview(const Frame& original,const Frame& hd,bool scenery){
    if(!original.w || original.w!=hd.w || original.h!=hd.h)return;
    int width=scenery?original.w/3:original.h*2/5, height=original.h/2;
    int left=scenery?original.w/10:(original.w-width)/2;
    Frame pair;
    pair.w=width*2+4;pair.h=height;
    pair.px.resize(size_t(pair.w)*pair.h);
    for(int y=0;y<height;++y){
        int from=(y+(original.h-height)/2)*original.w+left;
        auto dest=pair.px.begin()+y*pair.w;
        std::copy_n(original.px.begin()+from,width,dest);
        std::copy_n(hd.px.begin()+from,width,dest+width+4);
    }
    write_png(g_cfg.out+"/pair-"+std::to_string(sat_vblanks())+".png",pair);
}

// Use the same held display list and preview handler as the F1 controls.
static void effects_samples(SDL_Renderer* r,bool individual){
    const auto initial=ui::opt;
    auto preview=[&](const ui::Options& value,const std::string& prefix){
        const auto previous=ui::opt;
        ui::opt=value;
        apply_changes(previous);
        capture(r,(prefix+"-").c_str());
    };
    auto opt=initial;
    opt[ui::HD2D]=hd2d::Light;
    preview(opt,"light");
    opt[ui::HD2D]=hd2d::Full;
    preview(opt,"full");
    opt[ui::HD2D]=hd2d::Custom;
    preview(opt,"custom");
    std::fill_n(opt.values.begin()+ui::HDShading,hd2d::Count,0);
    preview(opt,"zero");
    if(individual)for(int i=ui::HDShading;i<=ui::HDVignette;++i){
        opt.values[i]=100;
        preview(opt,ui::items[i].key);
        opt.values[i]=0;
    }
    preview(initial,"back");
    sat_note("HD-2D: focus depth %u",gpu::layers.scene->focusDepth);
}

// Isolated reference draws of this exact field. Remove mesh surfaces, then
// draw them solid, so the expected blend can be checked independently of
// the transparency shader. Keep the game's original scene and clock intact.
static void transparency_samples(SDL_Renderer* renderer){
    auto& layers=gpu::layers;
    const auto* original=layers.scene;
    const auto before=ui::opt;
    const auto travel=layers.motion;
    ui::opt[ui::Transparency]=0;
    apply_changes(before);
    capture(renderer,"mesh-");
    auto sample=std::make_unique<gpu::Scene>(*original);
    layers.scene=sample.get();
    sample->serial=~original->serial;
    for(auto& q:sample->commands)q.mode&=~256u;
    upload(*g_last);
    capture(renderer,"solid-");
    for(size_t i=sample->commands.size();i-->0;){
        if(!(original->commands[i].mode&256))continue;
        sample->commands.erase(sample->commands.begin()+i);
        sample->anchors.erase(sample->anchors.begin()+i);
        if(!travel.empty())layers.motion.erase(layers.motion.begin()+i);
    }
    --sample->serial;
    upload(*g_last);
    capture(renderer,"under-");
    layers.scene=original;
    layers.motion=travel;
    upload(*g_last);
    auto off=ui::opt;
    ui::opt=before;
    apply_changes(off);
    capture(renderer,"restored-");
}

// The views used for pack tests have a static pier. Model an animated
// material swapping texels at a fixed address on a copy of that draw.
// No write reaches the game's video memory or a saved machine state.
static void animated_material(SDL_Renderer* r){
    auto& scene=gpu::layers.scene;
    auto original=scene;
    auto frame=std::make_unique<gpu::Scene>(*original);
    std::array<bool,65536> changed{};
    for(auto& q:frame->commands)if((q.ctrl&gpu::worldTexture) && q.src<frame->texture.size()){
        if(!changed[q.src/8])frame->texture[q.src]^=0x11;
        changed[q.src/8]=true;
    }
    frame->serial=~original->serial;
    scene=frame.get();
    upload(*g_last);
    capture(r,"animated-");
    auto before=ui::opt;
    apply_changes(before);
    capture(r,"animated-native-");
    scene=original;
    auto off=ui::opt;
    ui::opt=before;
    apply_changes(off);
    capture(r,"animated-restored-");
}

// Keep the draw order and original cutout coverage alongside a room view.
// The atlas can then test overlapping faces offline without replaying it.
static void depth_sample(const gpu::Scene& s,uint64_t field){
    std::ofstream out(g_cfg.out+"/layers-"+std::to_string(field)+".csv");
    out<<(s.location>>16)<<','<<s.exploring<<','<<s.focal;
    for(int v:s.eye)out<<','<<v;
    for(int v:s.basis)out<<','<<v;
    out<<'\n';
    std::map<unsigned,unsigned> written;
    for(size_t i=0;i<s.commands.size();++i){
        const auto& q=s.commands[i];
        const auto& a=s.anchors[i];
        if(!a.actor && !(q.ctrl&gpu::worldTexture))continue;
        if(!q.w || !q.h || q.src+q.w*q.h/2>s.texture.size())continue;
        const auto owner=uint32_t(a.key>>32);
        out<<i<<','<<owner<<','<<uint32_t(a.key)<<','<<q.ctrl<<','<<q.overlap<<','<<a.actor
           <<','<<q.src<<','<<q.w<<','<<q.h<<','<<q.mode<<','<<bool(q.inverse[0]);
        for(int j=0;j<4;++j)out<<','<<q.p[j].x<<','<<q.p[j].y<<','<<a.depth[j];
        out<<',';
        // The same source can be read as scenery or as an end-coded
        // character, and several faces can use different sized slices.
        const unsigned maskKey=q.w*q.h*2+unsigned(a.actor);
        if(written[q.src]!=maskKey){
            written[q.src]=maskKey;
            const auto* p=s.texture.data()+q.src;
            for(unsigned t=0;t<q.w*q.h/2;t+=2){
                unsigned bits=0;
                for(unsigned k=0;k<4;++k){
                    const int code=(p[t+k/2]>>(k&1?0:4))&15;
                    if(code && (!a.actor || code!=15))bits|=1<<k;
                }
                out<<"0123456789abcdef"[bits];
            }
        }
        out<<'\n';
    }
}

// A route file is consumed only by this private test executable. Ask the
// game's own loader to enter a room on a copy of the test checkpoint.
// Keep these visits separate from natural walk-through evidence.
static void test_route(SDL_Renderer* renderer,uint64_t field){
    static std::ifstream route(g_cfg.out+"/route.txt");
    static std::ofstream trace(g_cfg.out+"/route.csv");
    static uint64_t at=0;
    static int room=0,x=0,y=0,z=0;
    static const bool atlas=SDL_getenv("DS_TEST_ATLAS")!=nullptr;
    // Keep an optional second view above the floor if a scripted room
    // normally requires an actor or moving platform for the entry.
    static const bool holdHeight=SDL_getenv("DS_TEST_ATLAS_HOLD")!=nullptr;
    static uint64_t start=0;
    static int stable=0;
    auto s=gpu::layers.scene;
    if(!atlas){
        // Sample neighbouring camera poses without repeatedly loading the
        // whole map. Only the private graphics probe consumes positions.
        static std::ifstream path(g_cfg.out+"/positions.txt");
        static int next=0,px=0,py=0,pz=0;
        if((next || path>>next>>px>>py>>pz) && int(field)>=next){
            st16(0x060def00,px);st16(0x060def02,py);st16(0x060def04,pz);
            next=0;
        }
        static std::ofstream camera(g_cfg.out+"/camera.csv");
        auto word=[](unsigned a){return int16_t(ld16(a));};
        const auto& plane=gpu::layers.plane;
        camera<<field<<','<<word(0x60def02)<<','<<word(0x60def5a)<<','<<word(0x60def5c)
              <<','<<int(ld8(0x60def81))<<','<<int(ld8(0x60def83))<<','<<word(0x60fdd4e)
              <<','<<word(0x60fdd48)<<','<<word(0x60de03a)<<','<<int(stair_camera::pending)
              <<','<<int(stair_camera::height)<<','<<(s?s->eye[1]:0)<<','<<(s?s->serial:0)
              <<','<<plane.activeSide()<<','<<plane.pose.u[3]<<','<<plane.pose.v[3]
              <<','<<plane.pose.centre<<','<<plane.pose.slope<<','<<(s?s->neighbour:-1)
              <<','<<(s?s->correction:0)<<','<<int(s?s->water:gpu::Water::Local)<<','<<(s?s->origin[0]:0)
              <<','<<(s?s->origin[1]:0)<<','<<(s?s->origin[2]:0)<<','<<(s?s->eye[0]:0)
              <<','<<(s?s->eye[2]:0)<<'\n'<<std::flush;
    }
    if(start){
        bool loaded=ld16(0x060fdd3e)==room && !ld16(0x060fdd44) && s && enhanced &&
                    int(s->location>>16)==room && !s->commands.empty();
        stable=loaded?stable+1:0;
        if(holdHeight && loaded && int16_t(ld16(0x060def02))<y)
            st16(0x060def02,y);
        if(stable>=56 || field>start+300){
            static std::ofstream index(g_cfg.out+"/visits.csv");
            unsigned actors=0,faces=0,effects=0,joins=0,overlaps=0;
            if(loaded){
                capture(renderer,"map-");
                if(SDL_getenv("DS_TEST_DEPTH_SCAN"))depth_sample(*s,field);
                for(size_t i=0;i<s->commands.size();++i){
                    const auto& q=s->commands[i];
                    actors+=s->anchors[i].actor;
                    faces+=bool(q.ctrl&gpu::worldTexture);
                    effects+=bool(q.mode&256);
                    joins+=s->anchors[i].lid>=0;
                    overlaps+=q.overlap!=0;
                }
            }
            index<<room<<','<<field<<','<<int(loaded)<<','<<actors<<','<<faces<<','<<effects
                 <<','<<joins<<','<<overlaps<<','<<int16_t(ld16(0x060def00))<<','
                 <<int16_t(ld16(0x060def02))<<','<<int16_t(ld16(0x060def04))<<'\n'<<std::flush;
            start=0;
            stable=0;
        }
    }
    if(!start && !at && !(route>>at>>room>>x>>y>>z)){
        at=0;
        if(atlas && g_cfg.stop_vblanks>field+1)g_cfg.stop_vblanks=field+1;
    }
    if(at && field>=at){
        if(room>=0 && room<0x32c && x>=0 && x<=4095 && z>=0 && z<=4095 && y>=-512 && y<=4095){
            st16(0x060fdd7a,room);st16(0x060fdd7c,x);st16(0x060fdd7e,y);st16(0x060fdd80,z);
            st16(0x060fdd44,1);
            if(atlas)start=field;
        }
        at=0;
    }
    trace<<field<<','<<ld16(0x060fdd3e)<<','<<ld16(0x060fdd40)<<','<<ld16(0x060fdd44)
         <<','<<int16_t(ld16(0x060def00))<<','<<int16_t(ld16(0x060def02))<<','<<int16_t(ld16(0x060def04))
         <<','<<(s?s->location>>16:65535)<<','<<(s?s->commands.size():0)<<'\n'<<std::flush;
}

// Exercise the real capture path, including keyboard autorepeat, the paused
// event loop, controller confirmation and closing the game mid-take.
static void recording_test(SDL_Renderer* r){
    static int step=0, count=0, redraws=0;
    static Uint64 start=0;
    auto key=[](SDL_Scancode code,bool repeat=false){
        SDL_Event e{};
        e.type=SDL_EVENT_KEY_DOWN;
        e.key.scancode=code;
        e.key.repeat=repeat;
        SDL_PushEvent(&e);
    };
    auto confirm=[]{
        SDL_Event e{};
        e.type=SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        e.gbutton.button=SDL_GAMEPAD_BUTTON_SOUTH;
        SDL_PushEvent(&e);
    };
    switch(step){
    case 0:
        if(sat_vblanks()<std::strtoull(SDL_getenv("DS_TEST_RECORD"),nullptr,10))break;
        key(SDL_SCANCODE_F8);
        key(SDL_SCANCODE_F8,true);
        start=SDL_GetTicks();
        ++step;
        break;
    case 1:
        if(!recording::active)sat_fatal("First recording stopped early");
        if(menuOpen){
            if(++redraws==4)key(SDL_SCANCODE_F1);
            break;
        }
        if(++count==10)sample_screen(r,"local-");
        if(count%60==0)sat_note("Recording test at %d after %llu ms",count,(unsigned long long)(SDL_GetTicks()-start));
        if(count==30)key(SDL_SCANCODE_F1);
        if(count==90)SDL_SetWindowSize(g_win,1024,576);
        if(count==240){
            sat_note("Capture test: %d fields, %d paused redraws in %llu ms",count,redraws,
                     (unsigned long long)(SDL_GetTicks()-start));
            key(SDL_SCANCODE_F8);
            ++step;
        }
        break;
    case 2:
        if(recording::active)sat_fatal("F8 failed to stop capture");
        if(recording::finishing())break;
        key(SDL_SCANCODE_F1);
        key(SDL_SCANCODE_O);
        for(int i=0;i<3;++i)key(SDL_SCANCODE_DOWN);
        ++step;
        break;
    case 3:
        if(!menuOpen || !panel.recordRow())sat_fatal("Missing recording command");
        sample_screen(r,"start-");
        confirm();
        count=0;
        ++step;
        break;
    case 4:
        if(!recording::active || menuOpen)sat_fatal("Controller start did not resume");
        if(++count==60){
            key(SDL_SCANCODE_F1);key(SDL_SCANCODE_O);
            for(int i=0;i<3;++i)key(SDL_SCANCODE_DOWN);
            ++step;
        }
        break;
    case 5:
        if(!menuOpen || !panel.recordRow())sat_fatal("Recording selection lost");
        sample_screen(r,"stop-");
        confirm();
        ++step;
        break;
    case 6:
        if(recording::active)sat_fatal("Controller stop failed");
        if(recording::finishing())break;
        key(SDL_SCANCODE_F8);
        count=0;
        ++step;
        break;
    case 7:
        if(!recording::active || menuOpen)sat_fatal("Could not restart capture");
        if(SDL_getenv("DS_TEST_RECORD_LOAD") && count==29){
            key(SDL_SCANCODE_F9);
            key(SDL_SCANCODE_F9);
            ++step;
            break;
        }
        if(++count==40){key(SDL_SCANCODE_ESCAPE);key(SDL_SCANCODE_RIGHT);confirm();}
        break;
    case 8:
        if(recording::active)sat_fatal("State load did not end recording");
        if(recording::finishing())break;
        key(SDL_SCANCODE_F8);
        count=0;
        ++step;
        break;
    case 9:
        if(!recording::active || menuOpen)sat_fatal("Could not record after loading");
        if(++count==40){key(SDL_SCANCODE_ESCAPE);key(SDL_SCANCODE_RIGHT);confirm();}
        break;
    }
}

static bool SDLCALL inspect(SDL_Renderer* renderer){
    if(SDL_getenv("DS_TEST_RECORD")){
        recording_test(renderer);
        return SDL_RenderPresent(renderer);
    }
    const auto n=sat_vblanks();
    if((SDL_getenv("DS_TEST_PACK") || SDL_getenv("DS_TEST_F12")) &&
       (","+g_cfg.shots+",").find(","+std::to_string(n+1)+",")!=std::string::npos){
        SDL_Event f12{};
        f12.type=SDL_EVENT_KEY_DOWN;
        f12.key.scancode=SDL_SCANCODE_F12;
        if(SDL_getenv("DS_TEST_PACK"))f12.key.mod=SDL_KMOD_SHIFT;
        f12.key.down=true;
        SDL_PushEvent(&f12);
    }
    if(const char* size=SDL_getenv("DS_TEST_STARTUP")){
        static bool resized=false;
        if(!resized){
            int w=0,h=0;
            if(std::sscanf(size,"%dx%d",&w,&h)==2 && w>0 && h>0){
                SDL_SetWindowSize(g_win,w,h);
                SDL_SyncWindow(g_win);
            }
            resized=true;
        }
        if((","+g_cfg.shots+",").find(","+std::to_string(n)+",")!=std::string::npos){
            sample_screen(renderer,"startup-");
            const int saved=ui::opt[ui::StartupStyle];
            ui::opt[ui::StartupStyle]=0;
            int w,h;
            SDL_GetCurrentRenderOutputSize(renderer,&w,&h);
            if(ui::draw_startup(renderer,w,h,*g_last))sat_fatal("Original startup intercepted");
            SDL_SetRenderDrawColor(renderer,0,0,0,255);
            SDL_RenderClear(renderer);
            auto area=picture(w,h,*g_last);
            draw_picture(area);
            scanlines(area,g_last->h);
            sample_screen(renderer,"original-");
            ui::opt[ui::StartupStyle]=saved;
            ui::draw_startup(renderer,w,h,*g_last);
        }
    }
    if(SDL_getenv("DS_TEST_ROUTE"))test_route(renderer,n);
    if(SDL_getenv("DS_GPU_TRACE") && gpu::layers.scene) {
        auto& scene=*gpu::layers.scene;
        static std::ofstream dump(g_cfg.out+"/geometry.csv");
        int faces=0,sides=0,rects=0;
        for(auto& q:scene.commands){
            if(q.ctrl&gpu::extraFace)++sides;
            else if((q.ctrl&15)==2)++faces;
            else ++rects;
        }
        const auto& q=scene.commands.front();
        dump<<n<<','<<scene.serial<<','<<faces<<','<<sides<<','<<rects<<','<<q.ctrl<<','<<q.mode<<','<<q.p[0].x<<','<<q.p[0].y<<','<<q.p[2].x<<','<<q.p[2].y<<','<<scene.exploring<<'\n'<<std::flush;
        if((","+g_cfg.shots+",").find(","+std::to_string(n)+",")!=std::string::npos){
            if(SDL_getenv("DS_TEST_DEPTH_SCAN"))depth_sample(scene,n);
            std::ofstream file(g_cfg.out+"/list-"+std::to_string(n)+".txt");
            std::ofstream depth(g_cfg.out+"/depth-"+std::to_string(n)+".csv");
            for(const auto& s:scene.commands){
                const auto& a=scene.anchors[&s-scene.commands.data()];
                depth<<(a.key>>32)<<','<<uint32_t(a.key)<<','<<s.overlap<<','<<s.ctrl;
                for(auto z:a.depth)depth<<','<<z;
                depth<<'\n';
                file<<std::hex<<s.ctrl<<' '<<s.mode<<' '<<s.src<<' '<<s.color<<std::dec<<' '<<s.w<<'x'<<s.h;
                for(auto p:s.p)file<<' '<<p.x<<','<<p.y;
                file<<'\n';
            }
        }
    }
    static std::ofstream samples(g_cfg.out+"/cost.csv");
    // Dismiss both load modes after the initial native frame so timed
    // notifications cannot change later fullscreen comparisons.
    resumePrompt=false;
    toastUntil=0;
    auto before=SDL_GetTicksNS();
    if(SDL_getenv("DS_PACED")) {
        if(!context){
            auto d=static_cast<ID3D11Device*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
                SDL_PROP_RENDERER_D3D11_DEVICE_POINTER,nullptr));
            if(d){
                d->GetImmediateContext(&context);
                D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT,0};
                d->CreateQuery(&desc,&marker);
            }
        }
        // A non-blocking progress marker after the draw. Query it at the
        // next input latch, without forcing a flush or waiting on the GPU.
        if(marker){SDL_FlushRenderer(renderer);context->End(marker.Get());}
    }
    bool ok=SDL_RenderPresent(renderer);
    auto end=SDL_GetTicksNS();
    // A display refresh can show the same scene a second time. Record
    // submissions separately from presentations and controller sampling.
    const auto scene=gpu::layers.scene;
    const bool half=enhanced && ui::opt[ui::MotionRate] && !gpu::layers.motion.empty();
    if(scene && SDL_getenv("DS_PLANE_TRACE")){
        const auto& plane=gpu::layers.plane;
        static std::ofstream trace(g_cfg.out+"/planes.csv");
        trace<<n<<','<<scene->location<<','<<plane.activeSide()<<','<<int(half)<<','<<int(enhanced!=nullptr)<<'\n'<<std::flush;
        if(plane.activeSide() && enhanced){
            static std::ofstream steps(g_cfg.out+"/steps.csv");
            const auto& pose=half ? plane.half : plane.pose;
            steps<<n<<','<<(half ? gpu::layers.eighths : 0)<<','<<pose.u[3]<<','<<pose.v[3]<<'\n'<<std::flush;
        }
        if(half && gpu::layers.next && scene->location!=gpu::layers.next->location){
            static std::ofstream transitions(g_cfg.out+"/transitions.csv");
            int moving=0;
            for(const auto& face:gpu::layers.motion)
                moving+=std::any_of(face.begin(),face.end(),[](gpu::Point d){return d.x || d.y;});
            transitions<<n<<','<<moving<<','<<plane.activeSide()<<','<<plane.half.u[3]<<','<<plane.half.v[3]
                       <<','<<plane.half.centre<<','<<plane.half.slope<<'\n'<<std::flush;
        }
    }
    if(start_ns) samples<<n<<','<<int(enhanced!=nullptr)<<','<<read_count<<','<<(end-start_ns)<<','<<(end-before)<<','<<(read_ns?end-read_ns:0)<<','<<video_raster_writes().size()<<','<<pending<<','<<(scene?scene->serial:0)<<','<<int(half)<<'\n'<<std::flush;
    if(scene && SDL_getenv("DS_MOTION_TRACE")){
        static std::ofstream trace(g_cfg.out+"/poses.csv");
        for(size_t i=0;i<scene->commands.size();++i){
            const auto& a=scene->anchors[i];
            const auto& q=scene->commands[i];
            auto step=half?gpu::layers.motion[i]:gpu::Travel{};
            // Keep the existing trace in half pixels, including on longer holds.
            auto delta=[](int v){return std::lround(v*gpu::layers.eighths*.25);};
            trace<<n<<','<<scene->serial<<','<<half<<','<<a.key<<','<<q.src<<','<<q.ctrl;
            for(int c=0;c<4;++c)
                trace<<','<<2*q.p[c].x+delta(step[c].x)<<','<<2*q.p[c].y+delta(step[c].y);
            trace<<'\n';
        }
        trace.flush();
    }
    read_count=0;read_ns=0;
    if(g_cfg.shots.size() && (","+g_cfg.shots+",").find(","+std::to_string(n)+",")!=std::string::npos){
        const Frame current=capture(renderer);
        if(enhanced && scene && SDL_getenv("DS_TEST_HD2D"))
            effects_samples(renderer,SDL_getenv("DS_TEST_SLIDERS")!=nullptr);
        if(enhanced && SDL_getenv("DS_TEST_PACK_CYCLE"))animated_material(renderer);
        if(enhanced && SDL_getenv("DS_TEST_PACK")){
            const auto before=ui::opt;
            apply_changes(before);
            capture(renderer,"unpacked-");
            const auto off=ui::opt;
            ui::opt=before;
            apply_changes(off);
            capture(renderer,"reloaded-");
        }
        if(SDL_getenv("DS_TEST_DIALOGUE")){
            font_sample(renderer,"text-");
            const auto before=ui::opt;
            ui::opt[ui::HDDialogue]^=1;
            apply_changes(before);
            font_sample(renderer,"toggle-");
            const auto after=ui::opt;
            ui::opt=before;
            apply_changes(after);
            font_sample(renderer,"return-");
        }
        if(enhanced && scene && SDL_getenv("DS_TEST_TRANSPARENCY"))transparency_samples(renderer);
        const bool scenery=SDL_getenv("DS_TEST_ENVIRONMENTS")!=nullptr;
        if(enhanced && scene && (scenery || SDL_getenv("DS_TEST_CHARACTERS"))){
            auto& filter=scenery?textureFilters.environments:textureFilters.characters;
            filter=!filter;
            upload(*g_last);
            const Frame switched=capture(renderer,"switch-");
            if(!filter)pair_preview(switched,current,scenery);
            else pair_preview(current,switched,scenery);
            filter=!filter;
            upload(*g_last);
            capture(renderer,"back-");
        }
        if(enhanced && SDL_getenv("DS_TEST_BACKGROUNDS")){
            const auto before=ui::opt;
            ui::opt[ui::Backgrounds]^=1;
            apply_changes(before);
            capture(renderer,"toggle-");
            const auto after=ui::opt;
            ui::opt=before;
            apply_changes(after);
            capture(renderer,"return-");
        }
        if(enhanced && SDL_getenv("DS_TEST_DISTANCE")){
            // Same paused scene, using the menu's real change handler.
            auto before=ui::opt;
            ui::opt[ui::CameraDistance]=2;
            apply_changes(before);
            capture(renderer,"far-");
            auto after=ui::opt;
            ui::opt=before;
            apply_changes(after);
            capture(renderer,"back-");
        }
    }
    return ok;
}
