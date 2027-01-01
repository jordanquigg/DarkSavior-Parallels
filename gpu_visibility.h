#pragma once
#include "gpu_scene.h"
#include <algorithm>
#include <cstdlib>

namespace gpu::visibility {

// P002 draws far to near, then in command-slot order within each depth.
// Rejected faces belong just before the slot they would have occupied.
struct DrawOrder {
    int depth;
    unsigned slot;
    bool operator<(const DrawOrder& other) const {
        return depth!=other.depth ? depth>other.depth : slot<other.slot;
    }
};

struct Position { int x,y,z; };
// Include the top of a jumping sprite when testing raised scenery.
constexpr int actorReach=96;
struct Box {
    Position lo,hi;

    // Only compact props can hide an actor based on their footprint.
    bool compact() const {
        const int w=hi.x-lo.x,h=hi.y-lo.y,d=hi.z-lo.z;
        return w>=16 && w<=128 && d>=16 && d<=128 && h>=16 && h<=112;
    }

    // A framed gate made from multiple pieces must have one unambiguous
    // footprint. Exclude thick props, empty bounds and overhanging models.
    bool framedGate(const Box& body) const {
        const int w=hi.x-lo.x,d=hi.z-lo.z;
        return std::min(w,d)>0 && std::min(w,d)<=8 && std::max(w,d)>=32 &&
               lo.x==body.lo.x && lo.y==body.lo.y && lo.z==body.lo.z &&
               hi.x==body.hi.x && hi.y==body.hi.y && hi.z==body.hi.z;
    }

    // Keep both halves of the gate on the same side of the actor. Some
    // bars hang above the floor. Keep Saturn order inside the frame.
    bool gateReverse(const Position& feet,const std::array<int,3>& eye,bool faceFirst) const {
        const int w=hi.x-lo.x,d=hi.z-lo.z,span=std::max(w,d),thick=std::min(w,d);
        if(thick<0 || thick>8 || span<16 || span>128 || hi.y-lo.y<32 ||
           feet.y>=hi.y || feet.y+80<=lo.y)return false;
        const int side=w>d ? feet.z-lo.z : feet.x-lo.x;
        const int camera=w>d ? eye[2]-lo.z : eye[0]-lo.x;
        const int along=w>d ? feet.x-lo.x : feet.z-lo.z;
        if(along<0 || along>span || side< -64 || side>thick+64)return false;
        if((camera>=0 && camera<=thick) || (side>0 && side<thick) || (!thick && !side))return false;
        return faceFirst!=((side>0)==(camera>0));
    }

    // The far corner of a counter can sort behind an actor even when
    // the entire counter lies between the actor and the camera. Compare
    // the nearest point of the footprint in the horizontal plane.
    bool reverse(const Position& feet,const std::array<int,3>& eye,bool faceFirst) const {
        if(hi.y-lo.y<16 || feet.y+actorReach<lo.y || feet.y>=hi.y)return false;
        const int dx=std::clamp(feet.x,lo.x,hi.x)-feet.x;
        const int dz=std::clamp(feet.z,lo.z,hi.z)-feet.z;
        const int tx=dx*(eye[0]-feet.x),tz=dz*(eye[2]-feet.z);
        const int toward=tx+tz;
        // A building can contain walkable space. A raised prop can hang
        // directly overhead. Only lift a sprite when the camera and feet
        // are outside the same side. At a corner both axes must agree.
        if(!compact() || feet.y<lo.y-32){
            if(faceFirst || std::abs(dx)>64 || std::abs(dz)>64)return false;
            return (dx || dz) && (!dx || tx<0) && (!dz || tz<0);
        }
        if(std::abs(dx)>48 || std::abs(dz)>48)return false;
        return faceFirst ? toward>0 : toward<0;
    }

    // The game animates individual sections of a platform in integer
    // world units. Adjacent sections sometimes round one unit apart.
    bool stackedOn(const Box& lower) const {
        return lo.y>lower.lo.y && lo.y<=lower.hi.y+1 && hi.y>lo.y && lower.hi.y>lower.lo.y &&
               lo.x<hi.x && lo.z<hi.z && lo.x==lower.lo.x && hi.x==lower.hi.x &&
               lo.z==lower.lo.z && hi.z==lower.hi.z;
    }
};

// A single model can wrap around an entrance. In the recess its complete
// box contains the actor, but an individual wall still has a clear front.
// Test the horizontal line of the wall, including diagonal and mirrored
// faces. A ledge may only move behind the actor at an outside edge.
inline bool inFrontOfWall(const std::array<Position,4>& p,const Position& feet,
                          const std::array<int,3>& eye) {
    int bottom=p[0].y,top=bottom;
    for(auto v:p){
        bottom=std::min(bottom,v.y);
        top=std::max(top,v.y);
    }
    if(feet.y>=top || feet.y+actorReach<bottom)return false;
    for(int i=0;i<4;++i){
        const auto a=p[i],b=p[(i+1)%4];
        const int dx=b.x-a.x,dz=b.z-a.z;
        const int len2=dx*dx+dz*dz;
        if(a.y!=b.y || len2<16*16)continue;
        auto side=[&](int x,int z){return dx*(z-a.z)-dz*(x-a.x);};
        const int view=side(eye[0],eye[2]);
        if(!view)continue;
        const int dir=view>0?1:-1;
        const int gap=dir*side(feet.x,feet.z);
        if(gap<0 || int64_t(gap)*gap>int64_t(64*64)*len2)continue;
        const int along=dx*(feet.x-a.x)+dz*(feet.z-a.z);
        const int beyond=std::max(-along,along-len2);
        if(beyond>0 && int64_t(beyond)*beyond>int64_t(40*40)*len2)continue;
        const auto c=p[(i+2)%4],d=p[(i+3)%4];
        const int sc=dir*side(c.x,c.z),sd=dir*side(d.x,d.z);
        if(top==bottom){
            // Keep the underside and any roof over the actor in front.
            if(sc<0 && sd<0 && eye[1]>top)return true;
        }else if(!sc && !sd && c.y==d.y && c.y!=a.y)return true;
    }
    return false;
}

// Join only a pair of facing edges. Projected side faces may be mirrored
// or stored in either winding. Moving both endpoints keeps all scales
// and intermediate poses on the same line without enlarging the object.
inline bool joinSides(Quad& lower,const Quad& upper) {
    auto near=[](Point a,Point b){
        return std::abs(a.x-b.x)<=1 && a.y>=b.y && a.y-b.y<=2;
    };
    for(int i=0;i<4;++i){
        Point& a=lower.p[i];
        Point& b=lower.p[(i+1)%4];
        if(lower.p[(i+3)%4].y<=a.y || lower.p[(i+2)%4].y<=b.y)continue;
        for(int j=0;j<4;++j){
            Point c=upper.p[j],d=upper.p[(j+1)%4];
            if(upper.p[(j+3)%4].y>=c.y || upper.p[(j+2)%4].y>=d.y)continue;
            if(near(a,d) && near(b,c))std::swap(c,d);
            if(near(a,c) && near(b,d)){a=c;b=d;return true;}
        }
    }
    return false;
}

struct Bounds {
    int l,r,t,b;
    explicit Bounds(const Quad& q):l(q.p[0].x),r(l),t(q.p[0].y),b(t) {
        for(auto p:q.p){
            l=std::min(l,p.x);r=std::max(r,p.x);
            t=std::min(t,p.y);b=std::max(b,p.y);
        }
    }
    bool coversRim(const Quad& side) const {
        const auto& [a,s,c,d]=side.p;
        // A cutout lid extends beyond both ends of the side's upper edge.
        return a.y>d.y && s.y>c.y && l<std::min(c.x,d.x) && r>std::max(c.x,d.x) &&
               t<std::min(c.y,d.y) && b>=std::max(c.y,d.y) && b<std::max(a.y,s.y);
    }
    bool overlaps(const Bounds& s) const {
        // Allow for a half step on the intermediate refresh. The GPU
        // checks actual coverage, including transparent sprite texels.
        constexpr int step=8;
        return l<=s.r+step && r>=s.l-step && t<=s.b+step && b>=s.t-step;
    }
    bool post(const Quad& q) const {
        // Two largely vertical sides with a narrow top and bottom.
        // Use projected shape so a new texture cannot change visibility.
        const int height=b-t;
        if(height<48 || height<4*(r-l) || r==l)return false;
        for(int i=0;i<2;++i){
            if(std::abs(q.p[i].y-q.p[i+2].y)*4<3*height)return false;
        }
        return true;
    }
};

} // namespace gpu::visibility
