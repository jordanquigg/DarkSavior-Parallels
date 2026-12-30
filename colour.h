#pragma once
#include <algorithm>
#include <cstdint>

namespace colour {
// Signed 8-bit fractional weights, stored by input channel. CPU, lettering
// and the composite shader use the same rounding, before brightness.
struct Mix {
    int red[4], green[4], blue[4];
    uint32_t apply(uint32_t rgb) const {
        if(!red[3])return rgb;
        int r=(rgb>>16)&255, g=(rgb>>8)&255, b=rgb&255;
        auto channel=[&](int i) {
            return std::clamp((r*red[i]+g*green[i]+b*blue[i]+128)>>8,0,255);
        };
        return uint32_t(channel(0)<<16 | channel(1)<<8 | channel(2));
    }
};
inline const Mix& preset(int n){
    static constexpr Mix curves[]={
        {{256,0,0,0},{0,256,0,0},{0,0,256,0}},
        {{256,0,0,1},{0,246,0,0},{0,0,223,0}},
        {{225,0,0,1},{0,246,0,0},{0,0,256,0}},
        // Add or subtract one quarter of the distance from luminance.
        {{306,-14,-14,1},{-45,275,-45,0},{-5,-5,315,0}},
        {{206,14,14,1},{45,237,45,0},{5,5,197,0}},
    };
    return curves[n>=0 && n<5?n:0];
}
} // namespace colour
