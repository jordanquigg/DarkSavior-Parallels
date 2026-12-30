#pragma once
#include <cstdint>

// Read-only observers in the translated program. Never extend the guest
// command list. Extra commands would change emulated time and combat.
namespace world_view {
inline bool enabled=false;
inline bool connected=true;
inline bool fixDepth=true;
inline bool continuousWater=true;
void shadow(uint32_t slot,uint32_t actor);
void outside_model(uint32_t object,bool second,bool direct);
void clipped_face(uint32_t command,uint32_t face,uint32_t object,uint32_t table);
void outside(uint32_t command,uint32_t face,uint32_t depths,uint32_t object);
void queue(uint32_t command,uint32_t depth,uint32_t object,uint32_t face,uint32_t depths=0);
void upload(uint32_t source);
}
