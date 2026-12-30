#pragma once
#include "gpu_scene.h"
#include "saturn.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>

namespace gpu::art {
namespace fs=std::filesystem;

// Identify the unflipped source, independently of where this particular
// frame put the CLUT, texture, model or cel. Only referenced palette entries
// affect a match. 0 is transparent and actor index 15 ends a row.
inline std::string key(const Scene& frame,const Quad& q,bool actor){
    if(!q.w || !q.h || q.w>504 || q.h>255 || (q.w&7) || q.color>=65533)return {};
    const auto& bytes=frame.texture;
    uint64_t pixels=14695981039346656037ull;
    unsigned used=0;
    for(unsigned i=0;i<q.w*q.h/2;++i){
        const auto b=bytes[(q.src+i)&0x7ffff];
        pixels=(pixels^b)*1099511628211ull;
        used|=(1u<<(b&15))|(1u<<(b>>4));
    }
    uint32_t clut=2166136261u;
    for(unsigned k=1;k<(actor?15:16);++k){
        if(used&(1u<<k)){
            auto p=q.color*8+2*k;
            clut=(clut^bytes[p])*16777619u;
            clut=(clut^bytes[p+1])*16777619u;
        }
    }
    char name[80];
    std::snprintf(name,sizeof name,"%s-%ux%u-%016llx-%08x",actor?"actor":"world",
                  q.w,q.h,static_cast<unsigned long long>(pixels),clut);
    return name;
}

struct Surface {
    std::string name;
    std::array<int,8> points;
    unsigned flip;
    bool matched;
};

struct Pack {
    static constexpr unsigned point=1u<<31, strip=1u<<30;
    static constexpr size_t limit=32u*1024*1024; // RGBA words, 128 MiB
    int mode=0;
    std::map<std::string,unsigned> files;
    std::unordered_map<uint64_t,std::string> keys;
    std::vector<Surface> visible;

    const std::string& identify(const Scene& scene,const Quad& q,bool actor){
        const uint64_t id=(uint64_t(q.src)<<35)|(uint64_t(q.color)<<19)|
                          (q.w<<9)|(q.h<<1)|actor;
        auto [it,fresh]=keys.try_emplace(id);
        if(fresh)it->second=key(scene,q,actor);
        return it->second;
    }
    void record(const Quad& q,const std::string& id,int unit){
        if(mode!=2 || id.empty())return;
        Surface s{id,{},(q.ctrl>>4)&3,q.replacement!=0};
        // The game also mirrors a sprite by reversing the rectangle itself.
        if((q.ctrl&15)==1){
            if(q.p[1].x<q.p[0].x)s.flip^=1;
            if(q.p[3].y<q.p[0].y)s.flip^=2;
        }
        for(int i=0;i<4;++i){
            s.points[i*2]=q.p[i].x*unit;
            s.points[i*2+1]=q.p[i].y*unit;
        }
        visible.push_back(std::move(s));
    }

    // Files are data only. Bound the input before decoding, require a
    // single uniform integer scale, and upload the pack once per toggle.
    bool append(const fs::path& file,std::vector<uint32_t>& atlas){
        const auto stem=file.stem().u8string();
        std::string name(stem.begin(),stem.end());
        const bool sharp=name.ends_with(".sharp");
        if(sharp)name.resize(name.size()-6);
        if(files.count(name) || (!name.starts_with("actor-") && !name.starts_with("world-")))return false;
        unsigned w=0,h=0;
        auto end=name.data()+name.size();
        auto a=std::from_chars(name.data()+6,end,w);
        if(a.ec!=std::errc{} || a.ptr==end || *a.ptr!='x')return false;
        auto b=std::from_chars(a.ptr+1,end,h);
        if(b.ec!=std::errc{} || w<8 || w>504 || w%8 || !h || h>255 ||
           end-b.ptr!=26 || b.ptr[0]!='-' || b.ptr[17]!='-' ||
           name.find_first_not_of("0123456789abcdef-",b.ptr-name.data())!=std::string::npos)return false;
        std::ifstream in(file,std::ios::binary|std::ios::ate);
        if(!in)return false;
        const auto bytes=in.tellg();
        if(bytes<33 || bytes>16*1024*1024)return false;
        std::vector<uint8_t> data(static_cast<size_t>(bytes));
        if(!in.seekg(0) || !in.read(reinterpret_cast<char*>(data.data()),bytes))return false;
        if(std::memcmp(data.data(),"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR",16))return false;
        auto be=[&](int i){return uint32_t(data[i])<<24|uint32_t(data[i+1])<<16|data[i+2]<<8|data[i+3];};
        const unsigned x=be(16),y=be(20);
        if(!x || !y || x>2048 || y>2048 || x%w || y%h || x/w!=y/h ||
           x/w>8 || atlas.size()+1+x*y>limit)return false;
        using Image=std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
        auto stream=SDL_IOFromConstMem(data.data(),data.size());
        if(!stream)return false;
        Image input(SDL_LoadPNG_IO(stream,true),SDL_DestroySurface);
        if(!input || unsigned(input->w)!=x || unsigned(input->h)!=y)return false;
        Image rgba(SDL_ConvertSurface(input.get(),SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
        if(!rgba)return false;
        const unsigned base=unsigned(atlas.size());
        atlas.resize(base+1+x*y);
        atlas[base]=x|(y<<16);
        for(unsigned row=0;row<y;++row)
            std::memcpy(atlas.data()+base+1+row*x,static_cast<uint8_t*>(rgba->pixels)+row*rgba->pitch,x*4);
        files.emplace(name,base|(sharp?point:0));
        return true;
    }

    std::vector<uint32_t> open(int next){
        mode=next;
        files.clear();
        visible.clear();
        keys.clear();
        if(!mode)return {};
        std::vector<uint32_t> atlas{0};
        const auto base=SDL_GetBasePath();
        if(!base)return {};
        const auto dir=fs::u8path(base)/"Textures";
        std::error_code ec;
        std::vector<fs::path> entries;
        for(fs::directory_iterator it(dir,ec),end;!ec && it!=end && entries.size()<4096;it.increment(ec)){
            if(it->path().extension()==".png" && fs::is_regular_file(it->symlink_status(ec)))
                entries.push_back(it->path());
        }
        std::sort(entries.begin(),entries.end());
        for(const auto& entry:entries){
            if(!append(entry,atlas))sat_note("Texture pack: skipped invalid, duplicate or oversized PNG");
        }
        sat_note("Texture pack: %zu replacement(s), %zu bytes",files.size(),atlas.size()*4);
        return atlas;
    }
};
} // namespace gpu::art
