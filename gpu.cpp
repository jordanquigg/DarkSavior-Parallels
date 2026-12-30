// Present the same field on SDL's existing device. Only the presentation
// data is uploaded. No CPU readback, deferred frame or second swap chain.
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include "gpu.h"
#include "colour.h"
#include "gpu_scene.h"
#include "texture_pack.h"
#include "dialogue.h"
#include "saturn.h"
#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <memory>
#include <cstring>
using Microsoft::WRL::ComPtr;

namespace gpu {
// Split only the CPU background and snapshot work for this field. Workers
// own disjoint rows. The master thread joins them before issuing D3D calls.
void parallel_rows(int height,const std::function<void(int,int)>& render){
    struct Job {
        const std::function<void(int,int)>& fn;
        int h;
        std::atomic<int> next{0};
        void run(){
            for(int y=next.fetch_add(24);y<h;y=next.fetch_add(24))
                fn(y,std::min(h,y+24));
        }
    } job{render,height};
    auto work=CreateThreadpoolWork([](PTP_CALLBACK_INSTANCE,void* ctx,PTP_WORK) {
        static_cast<Job*>(ctx)->run();
    },&job,nullptr);
    if(!work){render(0,height);return;}
    SubmitThreadpoolWork(work);
    SubmitThreadpoolWork(work);
    job.run();
    WaitForThreadpoolWorkCallbacks(work,FALSE);
    CloseThreadpoolWork(work);
}

namespace {
#include "gpu_programs.inc"
struct Input {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    bool create(ID3D11Device* dev,UINT stride,UINT count){
        D3D11_BUFFER_DESC desc{};
        desc.Usage=D3D11_USAGE_DEFAULT;
        desc.ByteWidth=stride*count;
        desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride=stride;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(dev->CreateBuffer(&desc,nullptr,&buffer)) &&
               SUCCEEDED(dev->CreateShaderResourceView(buffer.Get(),nullptr,&view));
    }
    void send(ID3D11DeviceContext* ctx,const void* src,UINT bytes){
        const D3D11_BOX box{0,0,0,bytes,1,1};
        ctx->UpdateSubresource(buffer.Get(),0,&box,src,0,0);
    }
};
// Repeating background artwork. The tower can be seen right up to its
// horizon, where one output pixel covers many texels along the plane.
struct PlaneTexture {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    unsigned width=0;
    bool update(ID3D11Device* dev,ID3D11DeviceContext* ctx,const uint32_t* data,
                unsigned w,unsigned h,bool mipmaps){
        if(width!=w){
            width=0;
            texture.Reset();
            view.Reset();
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=w;desc.Height=h;
            desc.ArraySize=desc.SampleDesc.Count=1;
            desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.MipLevels=mipmaps?0:1;
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|(mipmaps?D3D11_BIND_RENDER_TARGET:0);
            desc.MiscFlags=mipmaps?D3D11_RESOURCE_MISC_GENERATE_MIPS:0;
            if(FAILED(dev->CreateTexture2D(&desc,nullptr,&texture)) ||
               FAILED(dev->CreateShaderResourceView(texture.Get(),nullptr,&view)))return false;
            width=w;
        }
        ctx->UpdateSubresource(texture.Get(),0,nullptr,data,w*sizeof(uint32_t),0);
        if(mipmaps)ctx->GenerateMips(view.Get());
        return true;
    }
};
struct LocalLight {
    float x,y,z,radius;
    float r,g,b,glow;
    float dx,dy,dz,invLength2;
};
struct Params {
    unsigned w,h,scale,border,light,filter,transparency,count;
    PlanePose plane;
    float lens,inverseSide;
    unsigned overlaps,dialogueFont;
    unsigned first=0,reserved=0,scenery=0,sourceBorder=0;
    colour::Mix mix{};
    float effects[hd2d::Count]{},focusDepth=0,focal=0;
    float projection=0;
    unsigned sources=0,extendPlane=0,pad=0;
    LocalLight lights[128]{};
    unsigned bins[8][16][4]{};
};
static_assert(hd2d::Count==10 && sizeof(Params)==8416);

// Use the captured camera, including half-field motion. View space
// distances are in world units and do not change with resolution or zoom.
static void scene_lights(Params& p,const Scene& scene,const Scene* next){
    auto view=[](const Scene& s,const Fixture& l){
        const float x=l.x-s.eye[0],y=l.y-s.eye[1]+s.correction,z=l.z-s.eye[2];
        const auto& a=s.basis;
        const float u=l.alongX/65536.f,v=l.alongZ/65536.f;
        return LocalLight{(x*a[0]+y*a[3]+z*a[6])/65536.f,-(x*a[1]+y*a[4]+z*a[7])/65536.f,
                          (x*a[2]-y*a[5]+z*a[8])/65536.f,l.radius,l.r,l.g,l.b,l.glow,
                          u*a[0]+v*a[6],-u*a[1]-v*a[7],u*a[2]+v*a[8],
                          1.f/std::max(1,l.alongX*l.alongX+l.alongZ*l.alongZ)};
    };
    for(const auto& l:scene.lights){
        auto light=view(scene,l);
        if(next){
            Fixture other=l;
            if(next->location!=scene.location){
                other.x-=scene.shift[0];other.y-=scene.shift[1];other.z-=scene.shift[2];
            }
            auto b=view(*next,other);
            light.x=layers.between(light.x,b.x);light.y=layers.between(light.y,b.y);light.z=layers.between(light.z,b.z);
            light.dx=layers.between(light.dx,b.dx);light.dy=layers.between(light.dy,b.dy);light.dz=layers.between(light.dz,b.dz);
        }
        if(light.z<=0)continue;
        // A room can have over a hundred luminous faces. Bound each
        // segment and its spill in screen tiles before the pixel pass.
        const float r=std::max(light.radius,6*light.glow)+std::abs(l.alongX)+std::abs(l.alongZ);
        auto edge=[&](float v,unsigned pixels,int bins,bool upper){
            float side=v+(upper?r:-r);
            float z=std::max(1.f,light.z+(((side>0)==upper)?-r:r));
            return int(std::floor((.5f+(p.projection*side/z-.5f)/pixels)*bins));
        };
        int x0=std::max(0,edge(light.x,p.w,16,false)),x1=std::min(15,edge(light.x,p.w,16,true));
        int y0=std::max(0,edge(light.y,p.h,8,false)),y1=std::min(7,edge(light.y,p.h,8,true));
        if(x0>x1 || y0>y1)continue;
        if(p.sources==std::size(p.lights))break;
        const unsigned j=p.sources++;
        p.lights[j]=light;
        for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x)
            p.bins[y][x][j/32]|=1u<<(j%32);
    }
}

// Backdrops, combat scenery and sprites have a valid drawing distance
// even when they opt out of the terrain depth test. Fit reciprocal depth
// across both diagonals without changing any of their draw priorities.
static void receiver_plane(Quad& q,const Anchor& a,int scale){
    const auto& z=a.depth;
    if(*std::min_element(z.begin(),z.end())<16 || *std::max_element(z.begin(),z.end())>=3072)return;
    const float k=(q.ctrl&(1u<<17))?1.f:float(scale);
    const float ax=(q.p[2].x-q.p[0].x)*k,ay=(q.p[2].y-q.p[0].y)*k;
    const float bx=(q.p[3].x-q.p[1].x)*k,by=(q.p[3].y-q.p[1].y)*k;
    const float det=ax*by-bx*ay;
    if(std::abs(det)>=1){
        const float da=1.f/z[2]-1.f/z[0],db=1.f/z[3]-1.f/z[1];
        q.receiver[0]=(da*by-db*ay)/det;
        q.receiver[1]=(ax*db-bx*da)/det;
    }
    for(int j=0;j<4;++j)
        q.receiver[2]+=.25f*(1.f/z[j]-k*(q.p[j].x*q.receiver[0]+q.p[j].y*q.receiver[1]));
}
struct Device {
    SDL_Renderer* renderer=nullptr;
    SDL_Texture *texture=nullptr;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11ComputeShader> raster,composite,depthPass,compact;
    ComPtr<ID3D11ComputeShader> prepareScene,glowPass,focusPass,lightScene,scaleScene;
    ComPtr<ID3D11Buffer> constants,hits;
    ComPtr<ID3D11UnorderedAccessView> output,depth,meshDepth,actorDepth,closest;
    ComPtr<ID3D11UnorderedAccessView> resolved,lit,glow;
    ComPtr<ID3D11Texture2D> image,destination;
    Input commands,rows,texels,background,registers,cram;
    Input atlas;
    art::Pack pack;
    PlaneTexture planeMap,skyMap;
    ComPtr<ID3D11SamplerState> mapSampler;
    std::vector<Quad> list;
    std::vector<unsigned> spans;
    unsigned rowCapacity=65535;
    UINT capacity=0;
    struct Backing { unsigned before,first; };
    std::vector<Backing> backing;
    uint64_t last=0;
    unsigned lastScale=0,lastMargin=0;
    int lastView=0;
    bool lastMotion=false;
    int lastEighths=0;
    TextureFilters lastFilters;
    bool hasMesh=false,hasOverlaps=false,hasScenery=false,lastTransparency=false;
    bool lastSoftShadows=false;
    bool announced=false;
    ~Device(){if(texture)SDL_DestroyTexture(texture);}

    // Allocate optional layers on first use. Mesh needs colour and effects,
    // while an occlusion correction only needs the actor's colour and rank.
    bool createLayer(ComPtr<ID3D11UnorderedAccessView>& view,UINT planes,UINT pixels=0){
        D3D11_BUFFER_DESC desc{};
        hits->GetDesc(&desc);
        desc.ByteWidth=(pixels?pixels:capacity)*planes*sizeof(uint32_t);
        ComPtr<ID3D11Buffer> buffer;
        return SUCCEEDED(dev->CreateBuffer(&desc,nullptr,&buffer)) &&
               SUCCEEDED(dev->CreateUnorderedAccessView(buffer.Get(),nullptr,&view));
    }

    bool init(SDL_Renderer *r){
        renderer=r;
        dev=static_cast<ID3D11Device*>(SDL_GetPointerProperty(SDL_GetRendererProperties(r),
            SDL_PROP_RENDERER_D3D11_DEVICE_POINTER,nullptr));
        if(!dev || dev->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0)return false;
        dev->GetImmediateContext(&ctx);
        auto make=[&](const auto& code,ComPtr<ID3D11ComputeShader>& result) {
            return SUCCEEDED(dev->CreateComputeShader(code,sizeof code,nullptr,&result));
        };
        if(!make(rasterCode,raster) || !make(compositeCode,composite) ||
           !make(prepareSceneCode,prepareScene) || !make(glowPassCode,glowPass) ||
           !make(focusPassCode,focusPass) ||
           !make(lightSceneCode,lightScene) || !make(scaleSceneCode,scaleScene) ||
           !make(depthPassCode,depthPass) || !make(compactCode,compact))return false;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=sizeof(Params);
        desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(dev->CreateBuffer(&desc,nullptr,&constants)))return false;
        return commands.create(dev.Get(),sizeof(Quad),4096) && rows.create(dev.Get(),4,rowCapacity)
            && texels.create(dev.Get(),4,524288/4) && background.create(dev.Get(),sizeof(Background),maxWidth*height)
            && registers.create(dev.Get(),sizeof(Line),height) && cram.create(dev.Get(),4,2048);
    }

    // Size the depth and colour layers to the active render grid so the
    // larger formats add no clear cost to smaller windows.
    bool resize_layers(UINT pixels){
        if(capacity==pixels && depth)return true;
        meshDepth.Reset();actorDepth.Reset();closest.Reset();depth.Reset();hits.Reset();
        resolved.Reset();lit.Reset();glow.Reset();
        capacity=pixels;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=capacity*2*sizeof(uint32_t);
        desc.StructureByteStride=4;
        desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        if(FAILED(dev->CreateBuffer(&desc,nullptr,&hits)) ||
           FAILED(dev->CreateUnorderedAccessView(hits.Get(),nullptr,&depth)))return false;
        return true;
    }

    bool allocate(int w,int h){
        if(texture && texture->w==w && texture->h==h)return true;
        destination.Reset(); output.Reset(); image.Reset();
        if(texture)SDL_DestroyTexture(texture);
        texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STATIC,w,h);
        if(!texture)return false;
        destination=static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(SDL_GetTextureProperties(texture),
            SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER,nullptr));
        if(!destination)return false;
        D3D11_TEXTURE2D_DESC desc;
        destination->GetDesc(&desc);
        if(desc.Format!=DXGI_FORMAT_R8G8B8A8_UNORM || desc.Width!=unsigned(w) || desc.Height!=unsigned(h)) return false;
        desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        if(FAILED(dev->CreateTexture2D(&desc,nullptr,&image)) ||
           FAILED(dev->CreateUnorderedAccessView(image.Get(),nullptr,&output)))return false;
        SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_NONE);
        return true;
    }

    // Change the lens about the optical centre at render resolution.
    // Shared vertices stay identical, including after stair correction.
    static void reframe(Quad& q,int scale,int view,bool sprite,const Travel& travel){
        // Keep eighth pixels through the lens transform. Round only once,
        // at the selected internal resolution, including GPU 3x.
        for(int i=0;i<4;++i){
            q.p[i].x=q.p[i].x*8+travel[i].x*layers.eighths;
            q.p[i].y=q.p[i].y*8+travel[i].y*layers.eighths;
        }
        auto project=[&](int coord,int centre) {
            const int offset=(coord-centre*8)*scale*25;
            return centre*scale+(offset+(offset<0?-view:view))/(2*view);
        };
        if(sprite) {
            // Sprite bounds are inclusive. Preserve their full footprint
            // and the sign of each axis for mirrored frames.
            auto& [a,b,c,d]=q.p;
            const bool flipX=a.x>b.x,flipY=a.y>d.y;
            const int left=project(std::min(a.x,b.x),176);
            const int right=std::max(left,project(std::max(a.x,b.x)+8,176)-1);
            const int top=project(std::min(a.y,d.y),120);
            const int bottom=std::max(top,project(std::max(a.y,d.y)+8,120)-1);
            a.x=d.x=flipX?right:left;
            b.x=c.x=flipX?left:right;
            a.y=b.y=flipY?bottom:top;
            c.y=d.y=flipY?top:bottom;
        } else {
            for(auto& v:q.p){
                v.x=project(v.x,176)+scale/2;
                v.y=project(v.y,120)+scale/2;
            }
        }
    }

    // Only mix literal RGB555 colours. Indexed entries carry priority
    // and blending metadata that must pass through unchanged.
    static bool rgbTable(const Scene& input,const Quad& q,int lastEntry) {
        if(!q.w || !q.h || q.color*8+32>input.texture.size())return false;
        const auto palette=input.texture.data()+q.color*8;
        for(int entry=1;entry<=lastEntry;entry++)if(!(palette[2*entry]&128))return false;
        return true;
    }

    bool geometry(const Scene& input,int scale,int border,int view,bool motion,bool half,TextureFilters filters){
        list.clear();
        pack.visible.clear();
        pack.keys.clear();
        spans.clear();
        backing.clear();
        hasMesh=false;
        hasOverlaps=false;
        hasScenery=false;
        std::array<unsigned,4096> start;
        if(input.commands.size()>start.size())return false;
        for(size_t i=0;i<input.commands.size();++i){
            start[i]=unsigned(spans.size());
            Quad q=input.commands[i];
            const bool widen=view!=100 && (q.ctrl&projected);
            const int kind=q.ctrl&15;
            // Preserve material identity for a paused preset change. Bits
            // 24..27 already hold the terrain edge mask used by raster().
            if((q.ctrl&projected) && kind==1){
                const auto& a=input.anchors[i];
                if(a.actor)q.ctrl|=1u<<28;
                else if(a.key && uint32_t(a.key)==0 && (q.mode&0x8001))q.ctrl|=1u<<29;
            }
            const bool inspect=filters.guide || !pack.files.empty();
            const bool sprite=(filters.characters || inspect) && (q.ctrl&projected) && kind==1 &&
                             input.anchors[i].actor && (q.mode&~4u)==8 && rgbTable(input,q,14);
            // World faces have end codes disabled, so entry 15 is a colour.
            const bool surface=(filters.environments || inspect) && (q.ctrl&worldTexture) && rgbTable(input,q,15);
            const std::string* key=nullptr;
            if(inspect && (sprite || surface)){
                key=&pack.identify(input,q,sprite);
                auto entry=pack.files.find(*key);
                if(entry!=pack.files.end()){
                    q.replacement=entry->second;
                    if(!(sprite?filters.characters:filters.environments))q.replacement|=art::Pack::point;
                }
            }
            const bool actor=sprite && (filters.characters || q.replacement);
            const bool scenery=surface && (filters.environments || q.replacement);
            const bool project=actor || scenery || widen || (motion && (q.ctrl&projected));
            if(actor)q.ctrl|=1u<<20;
            if(!scenery)q.ctrl&=~worldTexture;
            if(q.ctrl&extraFace){
                if(widen)q.ctrl&=~extraFace;
                else if(!border)continue;
            }
            auto& [a,b,c,d]=q.p;
            const bool rect=a.y==b.y && c.y==d.y && a.x==d.x && b.x==c.x;
            const bool detail=project || (kind>=2 && kind<=4 && !rect);
            if(std::abs(b.x-a.x)+std::abs(c.x-d.x)>=std::abs(b.y-a.y)+std::abs(c.y-d.y))
                q.ctrl|=1u<<18;
            if(detail)q.ctrl|=1u<<17;
            q.limitX+=border*2;
            if(q.left!=0)q.left+=border;
            q.right+=q.right>=351?border*2:border;
            if(project)reframe(q,scale,view,kind==1 && rect,half?layers.motion[i]:Travel{});
            const int unit=project?scale:1;
            int l=32767,r=-32768,t=32767,bot=-32768;
            for(auto& v:q.p){
                v.x+=border*unit;
                l=std::min(l,v.x);r=std::max(r,v.x);
                t=std::min(t,v.y);bot=std::max(bot,v.y);
                if(detail && !project){v.x=v.x*scale+scale/2;v.y=v.y*scale+scale/2;}
            }
            if(l>=(352+2*border)*unit || r<0 || t>=height*unit || bot<0)continue;
            if((q.ctrl&projected) && (kind==1 || !q.inverse[0]))
                receiver_plane(q,input.anchors[i],scale);
            auto len=[](Point x,Point y){return std::max(std::abs(x.x-y.x),std::abs(x.y-y.y));};
            const int count=1+std::max(len(a,d),len(b,c));
            if(count>2048*scale+1)continue;
            if(key && filters.guide)pack.record(q,*key,detail?1:scale);
            unsigned id=unsigned(list.size())<<16;
            for(int i=0;i<count;i++)spans.push_back(id|i);
            hasMesh|=(q.mode&256)!=0;
            hasScenery|=q.inverse[0]>0;
            hasOverlaps|=q.overlap!=0 && kind==1;
            list.push_back(q);
            // A cutout lid can end a texel short of its supporting sides.
            // Repeat the upper row behind the lid and side in their own
            // draw order. Use final vertices, including the half step.
            const int lid=input.anchors[i].lid;
            if(scale>1 && detail && lid>=0 && q.h && q.w && list.size()+input.commands.size()-i<=4096){
                if(!(q.ctrl&32))q.src+=(q.h-1)*q.w/2;
                if(q.replacement)q.replacement|=art::Pack::strip;
                q.inverse={}; // join strip is backing, never an occluder
                q.h=1;
                a=d;b=c;
                c.y-=2*scale;d.y-=2*scale;
                q.light[0]=q.light[3];q.light[1]=q.light[2];
                backing.push_back({start[std::min(i,size_t(lid))],unsigned(list.size())<<16});
                list.push_back(q);
            }
        }
        // Insert from the back so earlier span offsets remain valid.
        const unsigned rowsPerStrip=2*scale+1;
        if(!backing.empty()){
            std::sort(backing.begin(),backing.end(),[](auto a,auto b){return a.before>b.before;});
            for(auto strip:backing){
                auto at=spans.insert(spans.begin()+strip.before,rowsPerStrip,0u);
                for(unsigned row=0;row<rowsPerStrip;++row)at[row]=strip.first|row;
            }
        }
        if(spans.size()>65535 && !backing.empty()){
            // A join strip was appended to list but inserted earlier in the
            // span stream. Make command numbers monotone before compaction.
            std::vector<Quad> ordered;
            ordered.reserve(list.size());
            unsigned previous=~0u;
            for(auto& ref:spans){
                const unsigned q=ref>>16;
                if(q!=previous){ordered.push_back(list[q]);previous=q;}
                ref=(unsigned(ordered.size()-1)<<16)|(ref&65535);
            }
            list.swap(ordered);
        }
        if(spans.size()>rowCapacity){
            Input larger;
            const unsigned count=std::max(rowCapacity*2,unsigned(spans.size()));
            if(!larger.create(dev.Get(),4,count))return false;
            rows=std::move(larger);
            rowCapacity=count;
        }
        return !spans.empty();
    }

    // F1 can change packs on the title screen before any 3D scene exists.
    void select_pack(int mode){
        if(pack.mode==mode)return;
        atlas={};
        last=0;
        try{
            auto pixels=pack.open(mode);
            if(!pack.files.empty()){
                if(atlas.create(dev.Get(),4,UINT(pixels.size())))
                    atlas.send(ctx.Get(),pixels.data(),UINT(pixels.size()*4));
                else {
                    sat_note("Texture pack unavailable. Using original artwork.");
                    pack.files.clear();
                }
            }
        }catch(const std::exception& e){
            pack.files.clear();
            sat_note("Texture pack unavailable: %s",e.what());
        }
    }

    SDL_Texture* draw(int s,int m,int light,int filter,int distance,bool motion,bool transparency,TextureFilters filters,int colourIndex,const hd2d::Mix& effects) {
        const Scene& scene=*layers.scene;
        const int view=scene.exploring && unsigned(distance)<viewPercent.size()?viewPercent[distance]:100;
        const int phase=motion ? layers.eighths : 0;
        const bool half=phase!=0;
        const bool changed=last!=scene.serial || s!=int(lastScale) || m!=int(lastMargin) ||
                         view!=lastView || motion!=lastMotion || phase!=lastEighths || filters!=lastFilters;
        if(changed && !geometry(scene,s,m,view,motion,half,filters)){
            // Never reuse the previous frame or submit a truncated list.
            if(!warned){sat_note("GPU: native frame for empty or oversized list");warned=true;}
            return nullptr;
        }
        unsigned w=(352+2*m)*s,h=height*s;
        if(!resize_layers(w*h)){
            sat_note("GPU: cannot allocate depth buffer");
            failed=true;return nullptr;
        }
        const bool alpha=transparency && hasMesh;
        const bool hd=scene.world && effects!=hd2d::Mix{};
        const bool bloom=hd && effects[hd2d::Bloom]>0;
        const bool focus=hd && scene.focusDepth && effects[hd2d::Focus]>0;
        const bool soft=hd && effects[hd2d::Contact]>0;
        const bool scale2x=hd && filter==2;
        if((hd && !resolved && !createLayer(resolved,2)) ||
           ((focus || scale2x) && !lit && !createLayer(lit,2)) ||
           (bloom && !glow && !createLayer(glow,1,maxWidth*height/4))){
            sat_note("GPU: cannot allocate HD-2D layers");
            failed=true;return nullptr;
        }
        if(hasScenery && !closest && !createLayer(closest,1)){
            sat_note("GPU: cannot allocate scenery depth buffer");
            failed=true;return nullptr;
        }
        if(alpha && !meshDepth && !createLayer(meshDepth,2)){
            sat_note("GPU: cannot allocate mesh buffer");
            failed=true;return nullptr;
        }
        if(hasOverlaps && !actorDepth && !createLayer(actorDepth,1)){
            sat_note("GPU: cannot allocate actor buffer");
            failed=true;return nullptr;
        }
        const bool dirty=changed || alpha!=lastTransparency || soft!=lastSoftShadows;
        Params params{w,h,unsigned(s),unsigned(m),unsigned(light),unsigned(filter),unsigned(alpha),unsigned(spans.size()),{},0,0,{}};
        params.sourceBorder=layers.side;
        params.mix=colour::preset(colourIndex);
        if(hd){
            for(int i=0;i<hd2d::Count;++i)params.effects[i]=effects[i]*.01f;
            params.focusDepth=scene.focusDepth;
            if(!focus)params.effects[hd2d::Focus]=0;
            if(!scene.exploring)params.effects[hd2d::Haze]=0;
            params.focal=std::clamp(scene.focal,64,4096);
            params.projection=params.focal*s*100.f/view;
            if(effects[hd2d::Lights])scene_lights(params,scene,half?layers.next:nullptr);
        }
        params.overlaps=hasOverlaps;
        params.scenery=hasScenery;
        // A held image uses the rank mapping from its last dispatch.
        if(!dirty && params.count>65535){
            params.reserved=4096;
            params.first=65535+((params.count-65536)/(65535-4096))*(65535-4096);
        }
        params.dialogueFont=dialogue::page.enabled;
        const int post=filter==2?2:1;
        if(!SDL_FlushRenderer(renderer) || !allocate(w*post,h*post)){
            failed=true;return nullptr;
        }
        SDL_SetTextureScaleMode(texture,filter==1?SDL_SCALEMODE_LINEAR:SDL_SCALEMODE_NEAREST);
        auto c=ctx.Get();
        if(changed){
            commands.send(c,list.data(),UINT(list.size()*sizeof(Quad)));
            rows.send(c,spans.data(),UINT(spans.size()*4));
            if(last!=scene.serial)texels.send(c,scene.texture.data(),UINT(scene.texture.size()));
        }
        background.send(c,layers.pixels,sizeof(Background)*layers.stride()*height);
        registers.send(c,layers.row,sizeof(layers.row));
        cram.send(c,layers.palette,sizeof(layers.palette));
        const auto& plane=layers.plane;
        if(plane.activeSide() && (s>1 || view!=100 || motion || plane.continuous)){
            if(!mapSampler){
                D3D11_SAMPLER_DESC desc{};
                desc.Filter=D3D11_FILTER_ANISOTROPIC;
                desc.MaxAnisotropy=8;
                desc.AddressU=desc.AddressV=desc.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
                desc.MaxLOD=D3D11_FLOAT32_MAX;
                desc.ComparisonFunc=D3D11_COMPARISON_NEVER;
                dev->CreateSamplerState(&desc,&mapSampler);
            }
            if(mapSampler && planeMap.update(dev.Get(),c,plane.rgb,plane.side,plane.side,plane.side!=128) &&
               (!plane.hasSky || skyMap.update(dev.Get(),c,plane.sky,RotationPlane::skyWidth,RotationPlane::skyHeight,false))){
                params.plane=half?plane.half:plane.pose;
                params.lens=view*.01f;
                params.inverseSide=1.f/plane.side;
                params.extendPlane=plane.extend;
                c->CSSetSamplers(0,1,mapSampler.GetAddressOf());
            }
        }
        c->UpdateSubresource(constants.Get(),0,nullptr,&params,0,0);
        c->CSSetConstantBuffers(0,1,constants.GetAddressOf());
        ID3D11ShaderResourceView* read[]={commands.view.Get(),rows.view.Get(),texels.view.Get(),
            background.view.Get(),registers.view.Get(),cram.view.Get(),params.lens?planeMap.view.Get():nullptr,
            params.lens && plane.hasSky?skyMap.view.Get():nullptr,atlas.view.Get()};
        c->CSSetShaderResources(0,9,read);
        ID3D11UnorderedAccessView* write[]={depth.Get(),output.Get(),alpha?meshDepth.Get():nullptr,
            hasOverlaps?actorDepth.Get():nullptr,hasScenery?closest.Get():nullptr,
            hd?resolved.Get():nullptr,(scale2x||focus)?lit.Get():nullptr,bloom?glow.Get():nullptr};
        c->CSSetUnorderedAccessViews(0,8,write,nullptr);
        if(dirty){
            UINT zero[4]{};
            c->ClearUnorderedAccessViewUint(depth.Get(),zero);
            if(alpha)c->ClearUnorderedAccessViewUint(meshDepth.Get(),zero);
            if(hasOverlaps)c->ClearUnorderedAccessViewUint(actorDepth.Get(),zero);
            if(hasScenery){
                c->ClearUnorderedAccessViewUint(closest.Get(),zero);
                c->CSSetShader(depthPass.Get(),nullptr,0);
                c->Dispatch(std::min(65535u,params.count),(params.count+65534)/65535,1);
            }
            // VDP1 spans use 16 rank bits beside the 16-bit colour.
            // Preserve the exact winning texel, then compact completed
            // spans to command ranks before submitting the next batch.
            for(;;){
                const unsigned count=std::min(65535-params.reserved,params.count-params.first);
                c->CSSetShader(raster.Get(),nullptr,0);
                c->Dispatch(count,1,1);
                if(params.first+count==params.count)break;
                c->CSSetShader(compact.Get(),nullptr,0);
                c->Dispatch((w+7)/8,(h+7)/8,1);
                params.first+=count;
                params.reserved=4096;
                c->UpdateSubresource(constants.Get(),0,nullptr,&params,0,0);
            }
            last=scene.serial;lastScale=s;lastMargin=m;lastView=view;
            lastMotion=motion;lastEighths=phase;
            lastFilters=filters;
            lastTransparency=alpha;
            lastSoftShadows=soft;
        }
        auto pass=[&](ID3D11ComputeShader* shader){
            c->CSSetShader(shader,nullptr,0);
            c->Dispatch((w+7)/8,(h+7)/8,1);
        };
        if(!hd)pass(composite.Get());
        else {
            pass(prepareScene.Get());
            if(bloom){
                c->CSSetShader(glowPass.Get(),nullptr,0);
                c->Dispatch((w/s+15)/16,(h/s+15)/16,1);
            }
            if(focus)pass(focusPass.Get());
            pass(lightScene.Get());
            if(scale2x)pass(scaleScene.Get());
        }
        ID3D11ShaderResourceView* empty[9]{};
        ID3D11UnorderedAccessView* none[8]{};
        ID3D11Buffer* clear=nullptr;
        c->CSSetShaderResources(0,9,empty);
        ID3D11SamplerState* noSampler=nullptr;
        c->CSSetSamplers(0,1,&noSampler);
        c->CSSetUnorderedAccessViews(0,8,none,nullptr);
        c->CSSetConstantBuffers(0,1,&clear);
        c->CSSetShader(nullptr,nullptr,0);
        c->CopyResource(destination.Get(),image.Get());
        if(!announced){
            sat_note("GPU: D3D11 compute %ux%u, %zu surfaces, %zu spans",w,h,list.size(),spans.size());
            announced=true;
        }
        return texture;
    }
    bool failed=false,warned=false;
};
std::unique_ptr<Device> device;
bool attempted=false;
}

void invalidate(){
    device.reset();attempted=false;
    world_view::enabled=false;
    reset();
}

void configure(SDL_Renderer *r,bool enable) {
    if(enable && !attempted){
        attempted=true;
        auto fresh=std::make_unique<Device>();
        if(fresh->init(r)){
            device=std::move(fresh);
            sat_note("GPU: Direct3D 11 compute available");
        } else sat_note("GPU: Direct3D 11 compute unavailable, using native software rendering");
    }
    const bool next=enable && device!=nullptr;
    if(next!=world_view::enabled)reset();
    world_view::enabled=next;
}
bool available(){return device!=nullptr;}
int texture_count(){return device ? int(device->pack.files.size()) : 0;}
void reload_textures(){
    if(device && device->pack.mode){
        device->select_pack(0);
        device->select_pack(1);
    }
}
void set_backgrounds(bool enable){smoothPlanes=enable;}
#include "texture_guide.inc"
void set_margin(int border){
    captureMargin=std::clamp(border,standardMargin,maxMargin);
}
SDL_Texture* present(int scale,int border,int light,int filter,int distance,bool motion,bool transparency,TextureFilters filters,int colourIndex,const hd2d::Mix& effects){
    if(device)device->select_pack(world_view::enabled ? filters.pack : 0);
    if(!world_view::enabled || !device || !layers.scene)return nullptr;
    if(scale<2)filters.characters=filters.environments=false;
    // A paused preview can ask for a wider picture than the last field.
    // Keep it intact until the wider background has been sampled.
    int side=std::clamp(border,0,layers.side);
    auto result=device->draw(std::clamp(scale,1,4),side,light,filter,distance,motion,transparency,filters,colourIndex,effects);
    if(device->failed){
        sat_note("GPU: display texture unavailable, reverting to native output (%s)",SDL_GetError());
        invalidate();attempted=true;
    }
    return result;
}
}
