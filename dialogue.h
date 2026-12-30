#pragma once
#include <cstdint>

struct SDL_Renderer;
struct SDL_FRect;
struct Frame;

namespace dialogue {
// Only the presentation stage consumes this. The emulated tile map, original
// framebuffer, save states and game text writer are never modified.
constexpr int width=320, height=64;
struct Page {
    int left,top;
    bool visible, enabled;
    uint8_t mask[height][width];       // Palette index of the tile pixel to replace
    bool cursor[height/8][width/8];    // The cursor can cover an adjacent glyph's outline
    uint8_t ink(int x,int y)const { return cursor[y/8][x/8]?0:mask[y][x]; }
    uint32_t backing[height][width];   // Same translucent panel without that ink
    bool mismatch[height];             // Each compositor worker owns whole rows
};
extern Page page;
void begin(bool compatible);
void upload(SDL_Renderer*,const Frame&,bool enabled);
const Frame& native(const Frame&);
void draw(SDL_Renderer*,const SDL_FRect&,int border,int brightness,int preset);
void reset();
}
