#pragma once
#include <cstdint>
namespace snapshot { struct Archive; }
namespace actions {
// The three low bits are always masked off by the Saturn peripheral.
// Tag Modern inputs from either device. Original inputs stay untagged.
constexpr uint16_t jumpTalk=1, slash=2, tags=jumpTalk|slash;
constexpr uint16_t modern(uint16_t buttons) {
    constexpr uint16_t south=0x400,west=0x40,north=0x20;
    return (buttons&~(west|north)) |
           ((buttons&south) ? jumpTalk : 0) |
           ((buttons&west) ? (north|slash) : 0) |
           ((buttons&north) ? west : 0);
}
uint16_t sample(uint16_t buttons);
void capture(uint32_t buttons);
void latch();
void field();
bool attack_pickup();
bool interact_only();
// P004 normally draws at most eight glyphs per update.
constexpr uint32_t revealBudget=512;
bool take_reveal();
bool soft_wrap();
void reset();
void state(snapshot::Archive& a);
}
