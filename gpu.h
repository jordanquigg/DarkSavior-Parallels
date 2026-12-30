#pragma once
#include <SDL3/SDL.h>
#include <string>
#include "hd2d.h"

namespace gpu {
// SDL owns the D3D11 device. The native Frame and our presentation texture
// are independent. Only the former may be serialized by the game.
void configure(SDL_Renderer* renderer,bool enable);
void invalidate();
struct TextureFilters {
    bool characters=false, environments=false;
    int pack=0;
    bool guide=false;
    bool operator==(const TextureFilters&) const = default;
};
void set_margin(int border);
void set_backgrounds(bool enable);
bool inspect_textures(const std::string& directory,uint64_t field,SDL_FRect area,int w,int h);
int texture_count();
void reload_textures();
SDL_Texture* present(int scale,int border,int brightness,int filter,int distance,bool motion,bool transparency,TextureFilters filters,int colour,const hd2d::Mix& effects);
bool available();
}
