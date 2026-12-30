#pragma once
#include <SDL3/SDL.h>
#include <array>
#include <cstdint>
#include <iosfwd>
#include <map>
#include <string>

namespace settings {
enum Layout { OriginalLayout, ModernLayout, LayoutCount };
enum Device { Keyboard, Controller, DeviceCount };
namespace bindings {
// Each game action has a primary and an optional alternate input.
// A code of zero means unbound. Keys use SDL physical scancodes.
// Buttons start at one and signed axes have a separate range.
enum Command { South, West, North, East, Run, CamL, CamR, Start, Extra, Up, Down, Left, Right, Commands };
using Map = std::array<int,Commands*2>;
constexpr int button(int b) { return 1+b; }
constexpr int axisBase=100;
constexpr int axis(int a,bool positive) { return axisBase+2*a+int(positive); }
bool allowed(Device device,int code);
std::wstring name(Device device,int code);
const wchar_t* action(Layout layout,int command);
const Map& preset(Device device,Layout layout);

struct Profiles {
    std::array<std::array<Map,LayoutCount>,DeviceCount> maps;
    Profiles();
    bool operator==(const Profiles&) const = default;
    void load(const std::map<std::string,std::string>& entries);
    void save(std::ostream& out) const;
};
uint16_t keyboard(const Map& map, Layout layout, const bool* keys,bool alt);
uint16_t controller(const Map& map, Layout layout, SDL_Gamepad* pad, int deadzone);
}
}
