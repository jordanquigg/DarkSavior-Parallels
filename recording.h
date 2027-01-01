#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <string>

// Optional, host-only capture. Neither the recorder nor its clock belongs in a save state.
namespace recording {
inline constexpr int width=1920, height=1080;
inline bool active=false; // Accessed only by the game thread.
bool finishing();
std::wstring toggle(SDL_Renderer* renderer,const std::string& output);
std::wstring poll();
void audio(const int16_t* samples,size_t count);
void video(SDL_Renderer* renderer,void (*draw)(int,int));
void indicator(SDL_Renderer* renderer,int width,int height);
void stop(bool deviceLost=false);
void shutdown();
}
