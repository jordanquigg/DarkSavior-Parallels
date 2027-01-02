#pragma once
#include "world_view.h"
#include <vector>
#include <array>
#include <functional>

namespace gpu {
// The 352x240 scene fills a 4:3 display. One unit of display aspect
// therefore covers 264 Saturn columns. Keep the centre on the same mesh
// phase and round outwards so the compositor can trim fractional edges.
constexpr int height=240, columnsPerAspect=352*3/4;
constexpr int wideMargin(int w,int h){
    return 2*((w*columnsPerAspect+4*h-1)/(4*h)-352/4);
}
constexpr int standardMargin=wideMargin(16,9), maxMargin=wideMargin(32,9);
constexpr int maxWidth=352+2*maxMargin;
inline int captureMargin=standardMargin;
inline bool smoothPlanes=true;
constexpr unsigned extraFace=1u<<16;
constexpr unsigned projected=1u<<19;
constexpr unsigned worldTexture=1u<<21;
constexpr unsigned triangleU=1u<<22,triangleV=1u<<23;
constexpr std::array viewPercent={100,110,115,120,125};
struct Point { int x,y; };
struct Quad {
    Point p[4];
    unsigned src,w,h,mode;
    unsigned ctrl,color,limitX,limitY;
    int left,top,right,bottom;
    unsigned light[4];
    unsigned overlap=0; // Actor bit, or mask of actors reversing order with this face.
    std::array<float,4> inverse{}; // 1/Z at each corner of an opaque world face
    unsigned reserved=0; // Keep the draw-command layout stable.
    unsigned lightFacing=32; // 0..63, neutral at 32. Independent of sprite Gouraud colours.
    float receiver[3]{}; // Reciprocal distance as a function of pixel x,y for lighting only.
};
static_assert(sizeof(Quad)==136);
// The same actor can use a different cel every tick. Identify it by the
// game object, and a model surface by the object and its face descriptor.
struct Anchor {
    uint64_t key=0;
    Point pivot{}; // sprite origin relative to the top left of its command
    uint32_t cel=0;
    bool actor=false;
    int16_t lid=-1; // Command for the cutout top above this platform side.
    std::array<uint16_t,4> depth{};
    uint32_t placement=0;
    bool backdrop=false;
    bool interior=false; // Behind both exterior faces and the collar lining.
};
using Travel=std::array<Point,4>;
enum class Water { Local, Native, Aligned, Swamp };
struct Fixture {
    int x,y,z;
    float radius,r,g,b,glow;
    int alongX=0,alongZ=0; // Half-vector of a strip or neon tube, zero for a bulb.
};
struct Scene {
    std::vector<Quad> commands;
    std::vector<Anchor> anchors;
    std::array<uint8_t,524288> texture;
    std::array<uint16_t,512*256> native;
    uint64_t serial=0;
    uint32_t location=0;
    Water water=Water::Local;
    std::array<int,3> eye{};
    std::array<int,3> origin{};
    std::array<int,3> shift{};
    std::array<int32_t,9> basis{};
    int focal=0;
    uint16_t focusDepth=0; // Subject distance for this camera and drawing list.
    std::vector<Fixture> lights;
    int neighbour=-1,correction=0;
    uint8_t period=0;
    bool world=false,exploring=false;
};
struct Background { uint32_t front,behind,flags; };
struct Line {
    uint32_t control,mask,priority,ratio0,ratio1,types,cramBase,cc;
    int offset[8];
};
static_assert(sizeof(Line)==64);
// Inverse projection of a repeating RBG0 plane. The depth divisor is
// affine in screen Y, so the same camera works beyond the native edges.
struct PlanePose {
    float u[4],v[4];
    float centre,slope;
    float skyX,skyY;
};
struct RotationPlane {
    static constexpr unsigned maxSide=256;
    static constexpr unsigned skyWidth=512,skyHeight=128;
    uint32_t rgb[maxSide*maxSide];
    uint32_t sky[skyWidth*skyHeight];
    PlanePose pose,half;
    unsigned side=0; // zero retains the native scanline samples
    bool hasSky=false,continuous=false,extend=false;
    // Retain the decoded frame for a paused F1 comparison in either direction.
    unsigned activeSide() const {return continuous || smoothPlanes ? side : 0;}
};
struct Layers {
    // Pack at the current pitch. The upper bound is for storage only,
    // so the usual 16:9 view never samples or uploads a 32:9 background.
    Background pixels[maxWidth*height];
    int side=standardMargin;
    int stride() const {return 352+2*side;}
    Background& at(int x,int y){return pixels[y*stride()+x+side];}
    Line row[height];
    unsigned palette[2048];
    RotationPlane plane;
    const Scene* next=nullptr;
    const Scene *scene=nullptr;
    // Displacement to the next completed draw, in native pixels. Keep
    // geometry, light sources and rotation planes at the same fraction.
    int eighths=0;
    float between(float a,float b)const{return (a*(8-eighths)+b*eighths)*.125f;}
    std::vector<Travel> motion;
};
inline Layers layers;
#ifdef DS_RASTER_TEST
inline constexpr bool recording=false;
#else
inline bool recording=false;
#endif
void start(int buffer,bool packed);
void order(unsigned address,int x,int y);
void append(const Quad& q);
void finish(const uint8_t *texture,const uint16_t *pixels,int x,int y);
bool restore_held();
bool finish_held(int buffer,const uint8_t* texture,const uint16_t* pixels,uint64_t field,
                 const std::vector<unsigned>& addresses,bool identical);
void select(int buffer,const uint16_t *pixels,uint64_t field);
bool prepare(bool normal,uint64_t field);
bool sample_motion(const Scene& from,const Scene& to,std::vector<Travel>& motion);
void reset();
void parallel_rows(int height,const std::function<void(int,int)>& render);
}
