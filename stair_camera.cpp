#include "stair_camera.h"
#include "sh2.h"
#include "snapshot.h"
#include <algorithm>
#include <cmath>

namespace stair_camera {
// P002 calculates the next view before VDP1 draws the previous command list.
// Associate the correction with the upload, not with wall time or presentation.
static Table building{};
static int16_t word(uint32_t addr) { return int16_t(ld16(addr)); }

void set_level(Level value) {
    level=value;
    if (level==Off) pending=height=0;
}

// At 06010DF4 all three previous eye coordinates are still intact. Only read
// the simulation here. Changing the eye affects culling, then CPU timing and AI.
void follow() {
    pending=0;
    constexpr uint32_t player=0x060DEF00, eye=0x060DE038;
    constexpr uint32_t target=0x060FDD4C, offset=0x060FDD46;
    const int y=word(target+2);
    const int rise=y+word(offset+2)-word(eye+2);
    if (rise!=8 && rise!=16 && !(rise==0 && height)) return;

    // Only ordinary grounded follow. Leave jumps, falls, camera controls,
    // scripted views, fights and large changes of position alone.
    if (ld8(0x060FDCEF) || ld8(0x060FDCF2) || (ld16(0x060FE1AE)&0x0088) ||
        ld16(player+0x5A) || ld16(player+0x5C) || (ld8(player+0x81)&0x81) ||
        (y&7) || y!=word(player+2)+32) return;
    const int dx=word(target)+word(offset)-word(eye);
    const int dz=word(target+4)+word(offset+4)-word(eye+4);
    if (dx < -16 || dx>16 || dz < -16 || dz>16) return;
    const int gait=ld8(player+0x83);
    if (gait>2 || (rise && (!gait || (!dx && !dz)))) return;

    // A regular 32-unit tread rises 16 units. Half-height planks can
    // alternate with full treads, sometimes before the first rise has
    // settled. Carry the residual across both, including at a stop.
    const int distance=std::max(std::abs(dx),std::abs(dz));
    const int travel=std::max(8,distance);
    const int advance=level==Full ? (travel+1)/2 : (3*travel+2)/4;
    const int remaining=height+rise;
    pending=uint8_t(std::clamp(remaining-std::max(advance,(remaining+3)/4),0,15));
    if (pending) building={};
}

// Move the view down by h world units. The vertical column of the view
// matrix (16.16) changes both screen height and depth. Project relative
// to the original screen vertices so adjacent faces still share edges.
static void project(uint32_t cmd, uint32_t depths, uint32_t flatDepth) {
    const unsigned index=((cmd & 0x07ffffff)-0x060E9700)/32;
    if (index>=building.size()) return;
    auto& out=building[index];
    const double focal=ld16(0x060DE010);
    const double h=pending/65536.0;
    const double vx=h*int32_t(ld32(0x060DE020))*focal;
    const double vy=h*int32_t(ld32(0x060DE024))*focal;
    const double vz=h*int32_t(ld32(0x060DE028));
    for (unsigned i=0;i<4;++i) {
        const auto z=depths ? ld16(depths+2*i) : flatDepth;
        if (z<=vz+1 || z>3071) continue;
        const double x=word(cmd+12+4*i), y=word(cmd+14+4*i);
        auto shift=[&](double n) { return int8_t(std::clamp(std::lround(n/(z-vz)),-127L,127L)); };
        out[i]={shift(x*vz+vx),shift(y*vz-vy)};
    }
}

void surface(uint32_t cmd, uint32_t depths, uint32_t object) {
    // The player is centred by the game's normal follow camera. Keeping
    // that anchor avoids a second, opposite bounce as each tread rises.
    if ((object & 0x07ffffff)==0x060DEF00) return;
    project(cmd,depths,0);
}

void shadow(uint32_t cmd, uint32_t depth) {
    // P002 queues shadows separately from the sprites.
    if (ld16(cmd+8)==0xB000 && std::abs(word(cmd+12)+word(cmd+20))<=2 &&
        std::abs(word(cmd+14)+word(cmd+22)-2*word(0x060DEF56))<=4) return;
    project(cmd,0,depth);
}

void upload(uint32_t source) {
    height=(source==0x060E9700 && level!=Off) ? pending : 0;
    if (height) drawing=building;
    pending=0;
}

bool active() { return height || pending; }

void reset() {
    pending=height=0;
    drawing={};
    building={};
}

void state(snapshot::Archive& a, uint32_t version) {
    a(pending,height);
    // Version 4 stored just the two heights. Old slots resume with their
    // saved picture and collect depth data on the next camera update.
    if (version>=5) {
        snapshot::require(pending<=15 && height<=15);
        if (pending) a(building);
        if (height) a(drawing);
    } else snapshot::require(pending<=12 && height<=12 && !((pending|height)&3));
    if (a.reading && level==Off) pending=height=0;
}
} // namespace stair_camera
