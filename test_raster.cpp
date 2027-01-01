// Direct VDP1 regression probes. No disc files, live save or artwork needed.
#define DS_RASTER_TEST
#include "build/runtime/vdp1.cpp"
#include "gpu_visibility.h"
#include <cstdio>
SaturnConfig g_cfg;
uint8_t g_vdp2_regs[0x200];
void scu_raise(int) {}
void scu_frame_event(int) {}
uint64_t sat_now() { return 0; }
void sat_trace(const char*, ...) {}
void sat_fatal(const char*, ...) { std::abort(); }

static int tile(bool mirror, bool transpose) {
    // A solid sloping tile whose adjacent spans alternate between 24:24
    // and 24:25. Inspect only strictly interior samples, not shared edges.
    auto point=[&](int x,int y) {
        if (mirror) x = 120-x;
        return transpose ? Pt{y,x} : Pt{x,y};
    };
    std::fill_n(g_target, 512*256, 0);
    Cmd cmd{};
    cmd.colr = 0x8421;
    quad(cmd, point(71,6), point(95,30), point(54,52), point(30,26));
    auto mid=point(62,29);
    if (g_target[mid.y*512+mid.x]!=cmd.colr) return 1;
    int holes=0;
    for (int y=13;y<39;++y) for (int x=38;x<85;++x) {
        // Each scan line through an opaque, convex shape is continuous.
        auto get=[&](int at) { auto p=point(at,y); return g_target[p.y*512+p.x]; };
        if (!get(x) && get(x-1) && get(x+1)) ++holes;
    }
    return holes;
}
// Exercise the ordering rules independently of any map, texture or save.
static bool visibility_checks() {
    using namespace gpu::visibility;
    if(!(DrawOrder{700,900}<DrawOrder{699,1}) ||
       !(DrawOrder{700,9}<DrawOrder{700,10}) ||
       DrawOrder{700,10}<DrawOrder{700,10})return false;
    int cases=0;
    for(int width:{16,32,56,88,128})for(int depth:{24,48,96,128})
    for(int height:{24,40,88})for(int elevation:{-64,0,96})
    for(int side:{-1,1})for(bool alongX:{false,true}){
        Box box{{-width/2,elevation,-depth/2},{width/2,elevation+height,depth/2}};
        int gap=side*((alongX?width:depth)/2+16);
        Position actor{alongX?gap:0,elevation+height/3,alongX?0:gap};
        for(bool inFront:{false,true}){
            int camera=side*(inFront?400:-400);
            std::array<int,3> eye{alongX?camera:250,320,alongX?250:camera};
            for(bool faceFirst:{false,true}){
                if(box.reverse(actor,eye,faceFirst)!=(inFront!=faceFirst))return false;
                ++cases;
            }
        }
        actor.y=box.hi.y; // Standing on top or jumping clear.
        if(box.reverse(actor,{400,300,400},false) || box.reverse(actor,{400,300,400},true))return false;
    }
    if(Box{{0,0,0},{64,0,64}}.compact() || Box{{0,0,0},{256,32,48}}.compact())return false;
    // Suspended gates must hide actors only on the far side, regardless
    // of which half of the gate P002 submitted first.
    for(bool alongX:{false,true})for(int side:{-1,1})for(int camera:{-1,1})for(int edge:{0,4}){
        Box gate{{alongX?0:-edge,32,alongX?-edge:0},{alongX?64:edge,160,alongX?edge:64}};
        Position feet{alongX?32:side*32,0,alongX?side*32:32};
        std::array<int,3> eye{camera*400,300,camera*400};
        if(gate.framedGate(gate)!=bool(edge) || gate.framedGate({}))return false;
        for(bool first:{false,true}){
            if(gate.gateReverse(feet,eye,first)!=(first!=(side==camera)))return false;
            Position touching{alongX?32:side*edge,0,alongX?side*edge:32};
            if(edge && gate.gateReverse(touching,eye,first)!=(first!=(side==camera)))return false;
            if(gate.gateReverse({0,32,0},eye,first) ||
               gate.gateReverse({feet.x,160,feet.z},eye,first) ||
               gate.gateReverse({feet.x,-48,feet.z},eye,first) ||
               gate.gateReverse(feet,{0,300,0},first) ||
               gate.gateReverse({alongX?32:80,0,alongX?80:32},eye,first) ||
               gate.gateReverse({-12,0,-12},eye,first))return false;
            ++cases;
        }
    }
    // Exterior test for composite walls, with the actor rising beside
    // either face. Never expose an actor through a wall from inside.
    for(int wide:{144,224,512})for(int thin:{0,8,72,192})
    for(int y:{0,24,52,104})for(int side:{-1,1})for(bool alongX:{false,true}){
        int w=(alongX?thin:wide)/2,d=(alongX?wide:thin)/2;
        Box wall{{-w,0,-d},{w,144,d}};
        const int gap=side*(thin/2+8),far=side*500;
        Position feet{alongX?gap:12,y,alongX?12:gap};
        std::array<int,3> eye{alongX?far:330,240,alongX?330:far};
        if(!wall.reverse(feet,eye,false) || wall.reverse(feet,eye,true))return false;
        if(wall.reverse({0,y,0},eye,false))return false;
        Position corner{w+26,y,d+26};
        if(!wall.reverse(corner,{500,320,500},false) || wall.reverse(corner,{500,320,500},true) ||
           wall.reverse(corner,{-500,320,500},false) || wall.reverse(corner,{500,320,-500},false))return false;
        eye[alongX?0:2]=-far;
        if(wall.reverse(feet,eye,false) || wall.reverse(feet,eye,true))return false;
        ++cases;
    }
    // An elevated pipe cap can overlap a head while the feet are well
    // below it. Preserve the original order underneath and on the far side.
    const Box cap{{-16,96,-16},{16,136,16}};
    const std::array<int,3> nearEye{384,288,384};
    if(!cap.reverse({0,44,32},nearEye,false) ||
       cap.reverse({0,44,32},nearEye,true) ||
       cap.reverse({0,44,0},nearEye,false) ||
       cap.reverse({0,44,-32},nearEye,false) ||
       cap.reverse({-24,44,32},nearEye,false) ||
       cap.reverse({0,-4,32},nearEye,false))return false;
    for(int rotation=0;rotation<4;++rotation)for(bool mirror:{false,true}){
        // A sloping wall wraps around an opening. A foot on its near
        // edge is visible, but one behind the wall is not.
        std::array<Position,4> wall{{{-32,96,-16},{-32,128,-16},{32,128,16},{32,96,16}}};
        std::array<Position,4> roof{{{-32,96,-32},{-32,96,32},{32,96,32},{32,96,-32}}};
        for(auto* face:{&wall,&roof}){
            if(mirror)std::reverse(face->begin(),face->end());
            std::rotate(face->begin(),face->begin()+rotation,face->end());
        }
        if(!inFrontOfWall(wall,{0,52,0},nearEye) ||
           !inFrontOfWall(wall,{0,52,12},nearEye) ||
           inFrontOfWall(wall,{0,52,-12},nearEye) ||
           inFrontOfWall(wall,{0,52,12},{-384,288,-384}) ||
           inFrontOfWall(wall,{0,-8,12},nearEye) ||
           inFrontOfWall(wall,{0,128,12},nearEye) ||
           inFrontOfWall(wall,{120,52,64},nearEye) ||
           inFrontOfWall(roof,{0,52,0},nearEye) ||
           !inFrontOfWall(roof,{0,52,44},nearEye))return false;
        ++cases;
    }
    // The two pieces must occupy the same column. A real gap, an
    // offset column and separated edges in projection all stay open.
    const Box bottom{{-24,-4,-20},{24,12,20}},top{{-24,13,-20},{24,29,20}};
    if(!top.stackedOn(bottom) || bottom.stackedOn(top) ||
       Box{{-24,14,-20},{24,30,20}}.stackedOn(bottom) ||
       Box{{-20,13,-20},{28,29,20}}.stackedOn(bottom))return false;
    for(int rotation=0;rotation<4;++rotation)for(bool mirror:{false,true}){
        gpu::Quad lower{},upper{};
        lower.p[0]={10,44};lower.p[1]={30,49};lower.p[2]={30,32};lower.p[3]={10,27};
        upper.p[0]={10,26};upper.p[1]={30,31};upper.p[2]={30,12};upper.p[3]={10,7};
        if(mirror)std::reverse(upper.p,upper.p+4);
        std::rotate(upper.p,upper.p+rotation,upper.p+4);
        auto apart=upper;
        for(auto& p:apart.p)p.y-=4;
        if(joinSides(lower,apart) || !joinSides(lower,upper) ||
           lower.p[3].y!=26 || lower.p[2].y!=31 || lower.p[0].y!=44 || lower.p[1].y!=49)return false;
        ++cases;
    }
    gpu::Quad lid{},side{};
    lid.p[0]={2,14};lid.p[1]={31,22};lid.p[2]={55,14};lid.p[3]={31,6};
    side.p[0]={14,37};side.p[1]={38,38};side.p[2]={38,22};side.p[3]={14,19};
    if(!Bounds(lid).coversRim(side) || Bounds(side).coversRim(lid))return false;
    gpu::Quad q{};
    q.p[0]={12,135};q.p[1]={28,130};q.p[2]={31,0};q.p[3]={14,1};
    if(!Bounds(q).post(q))return false;
    q.p[1].x=q.p[2].x=102;
    if(Bounds(q).post(q))return false;
    std::printf("Visibility checks passed for %d combinations of size, elevation, camera and draw order.\n",cases);
    return true;
}

int main() {
    int holes=0;
    for (int i=0;i<4;++i) holes += tile(i&1,i&2);
    // With horizontal magnification, the first end marker covers multiple
    // pixels. A second distinct marker must still stop later texels.
    std::fill_n(g_target,512*256,0);
    g_vdp1_vram[0]=0xf1; g_vdp1_vram[1]=0x2f; g_vdp1_vram[2]=0x33;
    Cmd sprite{};
    sprite.textured=true;
    sprite.w=8; sprite.h=1;
    quad(sprite,{0,0},{15,0},{15,0},{0,0});
    bool ends = !g_target[0] && !g_target[1] && g_target[2]==1 && g_target[5]==2
        && !g_target[6] && !g_target[8] && !g_target[11];
    std::printf("VDP1: %d interior gaps in four sloping tiles, scaled end codes %s\n",holes,ends?"OK":"FAILED");
    return holes || !ends || !visibility_checks();
}
