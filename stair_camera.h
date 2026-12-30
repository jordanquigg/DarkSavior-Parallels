#pragma once
#include <array>
#include <cstdint>

namespace snapshot { struct Archive; }
namespace stair_camera {
enum Level { Off, Normal, Full };
inline Level level=Full;
void set_level(Level value);
void follow();
void surface(uint32_t command, uint32_t depths, uint32_t object);
void shadow(uint32_t command, uint32_t depth);
void upload(uint32_t source);
bool active();
void reset();
void state(snapshot::Archive&, uint32_t version);

// One entry for each 32-byte command in P002's two geometry lists.
struct Shift { int8_t x,y; };
using Table=std::array<std::array<Shift,4>,1024>;
inline Table drawing{};
inline uint8_t pending=0, height=0;
}
