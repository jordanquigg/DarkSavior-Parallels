#include "dialogue.h"
#include "colour.h"
#include "sh2.h"
#include "video.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

namespace dialogue {
Page page{};
namespace {
struct Glyph { int w,h,top; const char* coverage; };
#include "dialogue_glyphs.inc"
static_assert(std::size(glyphs)==94);

struct Letter {
    int x,baseline,width,code,sample;
    uint32_t colour;
};
std::vector<Letter> letters;
SDL_Texture* atlas=nullptr;

// The US dialogue writer draws into 40 columns of eight stacked 4bpp
// cells. Confirm the *current* map, including its position, before reading
// the buffer. Its old contents survive after closing a conversation.
bool mapped(){
    if(ld32(0x00293d1c)!=0x38a38916 || ld32(0x002d0124)!=0x002d020c)return false;
    auto tile=[](int x,int y){
        const uint8_t* p=g_vdp2_vram+0x7c000+y*128+x*2;
        return (p[0]<<8)|p[1];
    };
    for(int y=0;y<=30-8;++y)for(int x=0;x<=44-40;++x){
        if(tile(x,y)!=0x287)continue;
        int n=0,arrow=-1,rows=0;
        for(;n<320;++n){
            const int id=tile(x+n/8,y+n%8);
            // The short arrow (Kaiser's report) spans two adjacent
            // columns. The tall one (the ship offer) also uses two rows.
            // Accept a complete cursor only, retaining its native pixels.
            if(id!=0x287+n && arrow<0){
                rows=id==0x0e?1:id==0x13?2:0;
                if(!rows || n/8+1>=40 || n%8+rows>8)break;
                arrow=n;
            }
            int dx=n/8-arrow/8,dy=n%8-arrow%8;
            bool cursor=arrow>=0 && dx<2 && dy>=0 && dy<rows;
            if(id!=(cursor?(rows==1?0x0e:0x13)+dx*rows+dy:0x287+n))break;
            page.cursor[n%8][n/8]=cursor;
        }
        if(n==320){page.left=x*8;page.top=y*8;return true;}
    }
    return false;
}

// Match only exact column masks from the player's own resident typeface.
// Digits are stored first, followed by the rest of printable ASCII.
struct Pattern {
    int code,length;
    uint16_t cols[8];
};
std::vector<Pattern> patterns;
void index_font(const uint8_t* bank){
    patterns.clear();
    for(int code=33;code<=126;++code){
        int i=code<'0'?code-33+10:code<='9'?code-'0':code-33;
        Pattern p{code};
        for(int x=0;x<8;++x){
            uint16_t bits=0;
            for(int y=0;y<15;++y)if(bank[i*15+y]&(128>>x))bits|=1u<<y;
            if(bits || p.length)p.cols[p.length++]=bits;
        }
        while(p.length && !p.cols[p.length-1])--p.length;
        if(p.length)patterns.push_back(p);
    }
    // A quote can contain a completely blank column between its strokes.
    std::stable_sort(patterns.begin(),patterns.end(),[](auto& a,auto& b){return a.length>b.length;});
}

void decode(const uint8_t* tiles){
    auto pixel=[&](int x,int y){
        return (tiles[x/8*256+y*4+(x%8)/2]>>(x%2?0:4))&15;
    };
    letters.clear();
    std::memset(page.mask,0,sizeof page.mask);
    for(int line=0;line<height;line+=16){
        uint16_t cols[width+1]{};
        for(int x=0;x<width;++x)for(int y=0;y<16;++y)
            if(pixel(x,line+y)==2)cols[x]|=1u<<y;
        for(int x=0;x<width;){
            if(!cols[x]){++x;continue;}
            const Pattern* match=nullptr;
            int shift=0;
            for(const auto& p:patterns){
                if(x+p.length>width || cols[x+p.length])continue;
                // Short-cursor labels sit five pixels below the tall
                // cursor baseline. Require the whole glyph to match.
                shift=cols[x]==p.cols[0]?0:cols[x]==(p.cols[0]<<5)?5:1;
                int j=0;
                while(j<p.length && cols[x+j]==(p.cols[j]<<shift))++j;
                if(j==p.length){match=&p;break;}
            }
            if(!match){
                // Keep unknown symbols and partially drawn glyphs intact.
                while(cols[x])++x;
                continue;
            }
            int sample=line;
            while(pixel(x,sample)!=2)++sample;
            letters.push_back({x,line+11+shift,match->length,match->code,sample});
            int end=x+match->length;
            for(int u=std::max(0,x-1);u<std::min(width,end+1);++u){
                for(int v=line;v<line+16;++v){
                    int index=pixel(u,v);
                    if(index==1 || index==2)page.mask[v][u]=index;
                }
            }
            x=end;
        }
    }
}

// A single reusable antialiased atlas. The dark keyline keeps thin strokes
// legible against the scene visible through the original glass panel.
constexpr int cell=64, pad=3, pitch=16*cell, rows=6*cell;
bool make_atlas(SDL_Renderer* renderer){
    std::vector<uint32_t> pixels(pitch*rows);
    for(int i=0;i<94;++i){
        const Glyph& g=glyphs[i];
        auto alpha=[&](int x,int y){
            if(x<0 || y<0 || x>=g.w || y>=g.h)return 0;
            char c=g.coverage[y*g.w+x];
            return 17*(c<='9'?c-'0':c-'a'+10);
        };
        for(int y=-pad;y<g.h+pad;++y)for(int x=-pad;x<g.w+pad;++x){
            unsigned ink=alpha(x,y),edge=0;
            for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx)
                if(dx*dx+dy*dy<=5)edge=std::max(edge,unsigned(alpha(x+dx,y+dy)));
            unsigned a=ink+(255-ink)*edge/255;
            if(!a)continue;
            unsigned grey=(ink*255+(a-ink)*16)/a;
            pixels[(i/16*cell+pad+y)*pitch+i%16*cell+pad+x]=(a<<24)|grey*0x010101u;
        }
    }
    atlas=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STATIC,pitch,rows);
    if(atlas && SDL_SetTextureBlendMode(atlas,SDL_BLENDMODE_BLEND) &&
       SDL_SetTextureScaleMode(atlas,SDL_SCALEMODE_LINEAR) &&
       SDL_UpdateTexture(atlas,nullptr,pixels.data(),pitch*4))return true;
    reset();
    return false;
}
}

void begin(bool compatible){
    page.visible=page.enabled=false;
    if(!compatible || !mapped())return;
    static uint8_t oldFont[94*15],oldTiles[width*height/2];
    const auto* bank=g_wram_l+0xa7c8a;
    const auto* tiles=g_vdp2_vram+0x650e0;
    bool changed=std::memcmp(oldFont,bank,sizeof oldFont)!=0;
    if(changed){
        std::memcpy(oldFont,bank,sizeof oldFont);
        index_font(bank);
    }
    if(changed || std::memcmp(oldTiles,tiles,sizeof oldTiles)){
        std::memcpy(oldTiles,tiles,sizeof oldTiles);
        decode(tiles);
    }
    std::fill_n(page.mismatch,height,false);
    page.visible=!letters.empty();
}

void upload(SDL_Renderer* renderer,const Frame& frame,bool enabled){
    page.enabled=enabled && page.visible && frame.w==352 && frame.h==240 &&
        std::none_of(page.mismatch,page.mismatch+height,[](bool bad){return bad;}) &&
        (atlas || make_atlas(renderer));
    if(page.enabled)for(auto& l:letters)
        l.colour=frame.px[(page.top+l.sample)*frame.w+page.left+l.x];
}

const Frame& native(const Frame& original){
    if(!page.enabled)return original;
    static Frame clean;
    clean=original;
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)
        if(page.ink(x,y))clean.px[(page.top+y)*clean.w+page.left+x]=page.backing[y][x];
    return clean;
}

void draw(SDL_Renderer* renderer,const SDL_FRect& area,int border,int brightness,int preset){
    if(!page.enabled)return;
    float sx=area.w/(352+2*border),sy=area.h/240;
    float left=area.x+sx*(border+page.left),top=area.y+sy*page.top;
    uint32_t last=~0u;
    for(const auto& l:letters){
        if(l.colour!=last){
            last=l.colour;
            auto toned=colour::preset(preset).apply(last);
            auto light=[&](int shift){return Uint8(std::min(255u,(((toned>>shift)&255)*brightness+50)/100));};
            SDL_SetTextureColorMod(atlas,light(16),light(8),light(0));
        }
        int i=l.code-33;
        const Glyph& g=glyphs[i];
        // Fit each letter around its original ink centre. Use the game's
        // spacing, including long pauses, indents and the Yes/No positions.
        float dx=std::min(.25f,(l.width+1.f)/g.w),dy=.25f;
        float x=l.x+(l.width-dx*g.w)*.5f-dx*pad,y=l.baseline-dy*(g.top+pad);
        SDL_FRect src{float(i%16*cell),float(i/16*cell),float(g.w+2*pad),float(g.h+2*pad)};
        SDL_FRect dest{left+x*sx,top+y*sy,src.w*dx*sx,src.h*dy*sy};
        SDL_RenderTexture(renderer,atlas,&src,&dest);
    }
}

void reset(){
    if(atlas)SDL_DestroyTexture(atlas);
    atlas=nullptr;
    page.enabled=false;
}
}
