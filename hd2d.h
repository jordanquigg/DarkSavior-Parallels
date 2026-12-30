#pragma once
#include <array>

namespace hd2d {
enum Mode { Off, Light, Full, Custom };
// Percentages in the same order as the indented Video controls and the
// shader constants. Full is also the starting point for a new Custom mix.
enum Effect { Shading, Rim, Contact, Occlusion, Lights, Bloom, Haze, Tone, Focus, Vignette, Count };
using Mix = std::array<int,Count>;
inline constexpr Mix light{20,10,20,15,25,10,10,10,25,0};
inline constexpr Mix full {35,20,35,25,45,15,15,20,50,0};
}
