#include "gpu_visibility.h"
#include "stair_camera.h"
#include "sh2.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
using namespace gpu;
using namespace gpu::visibility;
struct Face { DrawOrder order; Quad quad; Anchor anchor; };
unsigned command_slot(uint32_t cmd) {
    return ((cmd&0x07ffffffu)-0x060e9700u)/32u;
}
// Snapshot coordinates alongside this drawing buffer. Gameplay can be
// preparing a different pose by the time the GPU uses the commands.
Position position(uint32_t addr) {
    return {int16_t(ld16(addr)),int16_t(ld16(addr+2)),int16_t(ld16(addr+4))};
}
struct Prop {
    Box bounds{};
    bool checked=false,gate=false;
    void load(uint32_t owner) {
        checked=true;
        measure(ld32(owner+24)&0x07ffffffu,position(owner));
    }
    // Direct models use live signed XYZ offsets. Only accept an entire
    // model made of one two-sided panel. The first vertex is the culling
    // reference, which need not lie on the panel.
    void load_gate(uint32_t owner) {
        checked=true;
        const unsigned v=ld32(owner+16)&0x07ffffffu,f=ld32(owner+28)&0x07ffffffu;
        if(v<0x06000000 || v>0x06100000-32 || f<0x06000000 || f>0x06100000-12 ||
           ld16(v)!=5 || ld16(f)!=8 || !(ld8(f+2)&32) || ld8(f+10)!=255)return;
        const auto origin=position(owner);
        Box box{};
        Position corners[4];
        for(unsigned i=0;i<4;++i){
            const unsigned id=ld8(f+4+i);
            if(id>=5)return;
            const auto p=position(v+2+id*6);
            Position point{origin.x+p.x,origin.y+p.y,origin.z+p.z};
            corners[i]=point;
            if(!i)box={point,point};
            else{
                box.lo={std::min(box.lo.x,point.x),std::min(box.lo.y,point.y),std::min(box.lo.z,point.z)};
                box.hi={std::max(box.hi.x,point.x),std::max(box.hi.y,point.y),std::max(box.hi.z,point.z)};
            }
        }
        const bool alongX=box.lo.x!=box.hi.x;
        if(alongX==(box.lo.z!=box.hi.z))return;
        unsigned seen=0;
        for(auto p:corners){
            if((p.x!=box.lo.x && p.x!=box.hi.x) || (p.y!=box.lo.y && p.y!=box.hi.y) ||
               (p.z!=box.lo.z && p.z!=box.hi.z))return;
            const unsigned column=alongX ? p.x==box.hi.x : p.z==box.hi.z;
            seen|=1u<<(column+2*(p.y==box.hi.y));
        }
        if(seen!=15)return;
        bounds=box;
        gate=true;
    }
    void measure(uint32_t addr,Position origin) {
        auto axis=[&](int centre,int& low,int& high) {
            if(addr<0x06000000 || addr>=0x06100000)return false;
            const unsigned count=ld8(addr++);
            if(!count || count>64 || addr+count>0x06100000)return false;
            low=high=centre+4*int8_t(ld8(addr++));
            for(unsigned i=1;i<count;++i){
                const int v=centre+4*int8_t(ld8(addr++));
                low=std::min(low,v);
                high=std::max(high,v);
            }
            return true;
        };
        // The two SH-2s project different halves of a static model.
        // Include both sets of local coordinates, even off screen.
        auto part=[&](Box& box){
            return axis(origin.x,box.lo.x,box.hi.x) && axis(origin.y,box.lo.y,box.hi.y) &&
                   axis(origin.z,box.lo.z,box.hi.z);
        };
        Box first{},second{};
        if(!part(first) || !part(second))return;
        bounds.lo={std::min(first.lo.x,second.lo.x),std::min(first.lo.y,second.lo.y),std::min(first.lo.z,second.lo.z)};
        bounds.hi={std::max(first.hi.x,second.hi.x),std::max(first.hi.y,second.hi.y),std::max(first.hi.z,second.hi.z)};
    }
};
struct PlatformPose {
    uint32_t placement;
    Position pos;
};
struct PreviewModel {
    unsigned model;
    Position pos;
};
struct Table {
    Position actors[96]{};
    Box moving[96]{};
    Prop models[96]{};
    Prop props[512]{};
    std::array<bool,512> replaced{};
    bool crossing=false;
    std::array<uint32_t,512> placements{};
    std::array<int,3> shift{};
    std::array<int32_t,9> basis{};
    std::array<int,3> origin{};
    int neighbour=-1,correction=0;
    int focal=0;
    uint16_t focusDepth=0;
    std::vector<Fixture> lights;
    std::vector<PreviewModel> previewModels;
    Water water=Water::Local;
    bool companionPalette=false;
    std::vector<PlatformPose> platforms;
    uint16_t depth[1024]{};
    Anchor anchors[1024]{};
    std::vector<Face> sides;
    uint32_t location=0;
    std::array<int,3> eye{};
    uint8_t period=0;
    bool world=false,exploring=false;
};
Table pending,ready;
std::array<uint32_t,64> shadowActors{};
uint64_t serial;
uint64_t selectedAt,selectedSerial;
Scene buffers[2];
Scene *drawing,*shown;
std::vector<Quad> commands;
std::vector<Anchor> anchors;
Anchor current;
size_t cursor;
bool inWorld;
uint64_t key(uint32_t object,uint32_t face) {
    return (uint64_t(object)<<32)|face;
}

// Recover the face normal from the two diagonals before any display
// scaling. A broad upper-left key matches the sprite shading. Keep
// nearly edge-on or degenerate faces neutral if their winding is unclear.
unsigned light_facing(const Quad& q,const std::array<uint16_t,4>& z,int focal){
    if(focal<64 || focal>4096)return 32;
    struct Vec {float x,y,z;};
    auto vertex=[&](int i){
        float k=float(z[i])/focal;
        return Vec{(q.p[i].x-176)*k,(q.p[i].y-120)*k,float(z[i])};
    };
    auto sub=[](Vec a,Vec b){return Vec{a.x-b.x,a.y-b.y,a.z-b.z};};
    const Vec a=vertex(0),u=sub(vertex(2),a),v=sub(vertex(3),vertex(1));
    const Vec n{u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
    float length=std::sqrt(n.x*n.x+n.y*n.y+n.z*n.z);
    float facing=a.x*n.x+a.y*n.y+a.z*n.z;
    if(length<1 || std::abs(facing)<.02f*a.z*length)return 32;
    float key=(.48f*n.x+.8f*n.y+.34f*n.z)/(facing>0?length:-length);
    return unsigned(std::clamp(32+int(std::round((key-.46f)*42)),0,63));
}

// A number of terrain models share the first corner of a long edge
// exactly, but round its other end to adjacent four-unit cells. Compare
// endpoints in camera space, including Z. A screen-space gap alone is
// never evidence that a walkway, railing or opening should be closed.
void join_terrain(const uint8_t* texture) {
    struct Corner {
        Point p;
        int z;
        bool operator<(const Corner& b)const{
            return p.x!=b.p.x?p.x<b.p.x:p.y!=b.p.y?p.y<b.p.y:z<b.z;
        }
    };
    struct Ref {Corner start;unsigned face,at;};
    static std::vector<Ref> vertices;
    vertices.clear();
    if(ready.focal<64 || ready.focal>4096)return;
    auto corner=[](unsigned i,unsigned v){
        return Corner{commands[i].p[v&3],anchors[i].depth[v&3]};
    };
    for(unsigned i=0;i<commands.size();++i){
        const auto owner=uint32_t(anchors[i].key>>32);
        if(!commands[i].inverse[0] || owner<0x060e4f00 || owner>=0x060e8f00)continue;
        for(unsigned j=0;j<4;++j)vertices.push_back({corner(i,j),i,j});
    }
    std::sort(vertices.begin(),vertices.end(),[](const Ref& a,const Ref& b){return a.start<b.start;});
    auto same=[](Corner a,Corner b){return !(a<b) && !(b<a);};
    auto distance=[](Corner a,Corner b){
        float x=float((a.p.x-176)*a.z-(b.p.x-176)*b.z)/ready.focal;
        float y=float((a.p.y-120)*a.z-(b.p.y-120)*b.z)/ready.focal;
        return x*x+y*y+(a.z-b.z)*(a.z-b.z);
    };
    // An adjacent polygon can end at the diagonal of a masked quad.
    // Recognise only a solid triangular half, never arbitrary alpha art.
    auto triangle=[&](unsigned i,unsigned diagonal){
        auto& q=commands[i];
        if(q.w!=q.h || q.w<8 || q.w>128 || q.src+q.w*q.h/2>524288 ||
           (q.ctrl&(triangleU|triangleV)))return;
        auto ink=[&](unsigned u,unsigned v){
            const unsigned k=q.src+(v*q.w+u)/2;
            return (texture[k]>>((u&1)?0:4))&15;
        };
        bool mirror=bool(diagonal&1)^bool(q.ctrl&16)^bool(q.ctrl&32);
        bool left=ink(0,mirror?0:q.w-1)!=0;
        for(unsigned y=0;y<q.h;++y){
            const unsigned x=mirror?q.w-1-y:y;
            if(!ink(x,y) || (x && bool(ink(0,y))!=left) ||
               (x+1<q.w && bool(ink(q.w-1,y))==left))return;
            if(left && x+1<q.w && ink(x+1,y))return;
            if(!left && x && ink(x-1,y))return;
        }
        q.ctrl|=left?triangleU:triangleV;
    };
    auto side=[](Point a,Point b,Point p){
        return (b.x-a.x)*(p.y-a.y)-(b.y-a.y)*(p.x-a.x);
    };
    // Two floor panels can meet directly above a vertical side. All
    // three share exactly the same depth on that edge. Which of the
    // two faces on the same side of the edge recedes faster? Give its
    // first row lower priority only where another face covers it.
    auto junction=[&](size_t first,size_t last){
        struct Side {unsigned face,edge;float gradient;int sign;};
        if(last-first<3)return;
        const auto p=vertices[first].start;
        for(size_t i=first;i<last;++i)for(unsigned step:{1,3}){
            const auto& ref=vertices[i];
            const auto q=corner(ref.face,ref.at+step);
            if(!(p<q))continue;
            Side match[3]{};
            unsigned count=0;
            for(size_t j=i;j<last && count<3;++j)for(unsigned dir:{1,3}){
                const auto& other=vertices[j];
                if(!same(q,corner(other.face,other.at+dir)))continue;
                auto away=corner(other.face,other.at+4-dir);
                int area=side(p.p,q.p,away.p);
                if(!area)continue;
                // Evaluate reciprocal depth relative to the edge at the
                // same longitudinal coordinate, independent of winding.
                const int x=q.p.x-p.p.x,y=q.p.y-p.p.y;
                float t=float(x*(away.p.x-p.p.x)+y*(away.p.y-p.p.y))/(x*x+y*y);
                float slope=(1.f/away.z-((1.f-t)/p.z+t/q.z))/std::abs(area);
                match[count++]={other.face,(other.at+(dir==1?0u:3u))&3u,slope,area>0?1:-1};
                break;
            }
            if(count!=3 || std::abs(match[0].sign+match[1].sign+match[2].sign)!=1)continue;
            for(auto a:match)for(auto b:match)if(a.sign==b.sign && a.gradient<b.gradient-1e-9f)
                commands[a.face].ctrl|=1u<<(24+a.edge);
        }
    };
    struct Weld { Corner src,dst; };
    static std::vector<Weld> welds;
    welds.clear();
    // A thin strip can look exactly like a gap from one camera angle.
    // If any submitted face uses both candidate endpoints, merging them
    // would collapse a real edge (or diagonal) of that face. Check the
    // original camera-space vertices before applying any of the welds.
    auto sharesFace=[&](Corner p,Corner q){
        auto it=std::lower_bound(vertices.begin(),vertices.end(),p,
                                 [](const Ref& v,const Corner& c){return v.start<c;});
        for(;it!=vertices.end() && same(it->start,p);++it)
            for(unsigned step=1;step<4;++step)
                if(same(corner(it->face,it->at+step),q))return true;
        return false;
    };
    for(size_t i=0;i<vertices.size();++i){
        const auto& a=vertices[i];
        const auto s=a.start;
        if(i==0 || !same(s,vertices[i-1].start)){
            size_t last=i+1;
            while(last<vertices.size() && same(s,vertices[last].start))++last;
            junction(i,last);
        }
        for(size_t j=i+1;j<vertices.size() && same(s,vertices[j].start);++j){
            const auto& b=vertices[j];
            if(a.face==b.face)continue;
            for(unsigned da:{1,3}){
                const auto p=corner(a.face,a.at+da);
                if(same(p,corner(b.face,b.at+2)))triangle(b.face,b.at);
                if(same(corner(b.face,b.at+da),corner(a.face,a.at+2)))triangle(a.face,a.at);
                for(unsigned db:{1,3}){
                    const auto q=corner(b.face,b.at+db);
                    if(same(p,q) || std::abs(p.z-q.z)>9 ||
                       std::abs(p.p.x-q.p.x)+std::abs(p.p.y-q.p.y)>12)continue;
                    const float gap=distance(p,q);
                    if(gap>90 || distance(s,p)<std::max(1024.f,36*gap) ||
                       distance(s,q)<std::max(1024.f,36*gap))continue;
                    // Edges must border the open wedge on opposite sides.
                    int split=side(s.p,p.p,q.p);
                    if(!split)continue;
                    int u=side(s.p,p.p,corner(a.face,a.at+2).p);
                    int v=side(s.p,q.p,corner(b.face,b.at+2).p);
                    if(!u || !v || (u>0)==(split>0) || (v>0)!=(split>0))continue;
                    if(sharesFace(p,q))continue;
                    Corner mid{{(p.p.x+q.p.x)/2,(p.p.y+q.p.y)/2},(p.z+q.z)/2};
                    welds.push_back({p,mid});
                    welds.push_back({q,mid});
                }
            }
        }
    }
    for(const auto& w:welds){
        auto it=std::lower_bound(vertices.begin(),vertices.end(),w.src,
                                [](const Ref& v,const Corner& c){return v.start<c;});
        for(;it!=vertices.end() && same(it->start,w.src);++it){
            auto& q=commands[it->face];
            q.p[it->at]=w.dst.p;
            q.inverse[it->at]=1.f/w.dst.z;
        }
    }
}

// Dynamic models occupy the actor table but issue textured faces. Only
// match moving pieces to each other, never to scenery behind a platform.
void join_platforms(const uint8_t* texture) {
    struct Side { unsigned index; size_t command; };
    static std::vector<Side> sides;
    sides.clear();
    bool stacked[96]{};
    for(size_t i=0;i<commands.size();++i){
        auto& q=commands[i];
        if(!(q.ctrl&worldTexture))continue;
        const auto owner=uint32_t(anchors[i].key>>32);
        const unsigned index=(owner-0x060def00u)>>8;
        if(index>=96 || (owner&255))continue;
        const Box& box=ready.moving[index];
        if(box.hi.y<=box.lo.y)continue;
        // A lift hides the shaft underneath it with long solid black
        // panels. The wall and mask round their endpoints independently.
        // Give the mask one native pixel of horizontal overlap so a red
        // girder can't flicker through at high resolutions.
        auto& [a,b,c,d]=q.p;
        if(q.w==8 && q.h==8 && q.src+32<=524288 && q.color*8+32<=524288 &&
           a.y-d.y>height && b.y-c.y>height && (a.x-b.x)*(d.x-c.x)>0){
            const auto* ink=texture+q.src;
            const unsigned entry=*ink&15;
            const auto* rgb=texture+q.color*8+2*entry;
            if(entry && *ink==entry*17 && !(((rgb[0]<<8)|rgb[1])&0x7bde) &&
               std::all_of(ink,ink+32,[&](uint8_t v){return v==*ink;})){
                const int step=a.x<b.x?1:-1;
                a.x-=step;d.x-=step;b.x+=step;c.x+=step;
            }
        }
        for(auto side:sides){
            if(index==side.index)continue;
            const auto& other=ready.moving[side.index];
            if(box.stackedOn(other)){
                stacked[index]=true;
                if(box.lo.y>other.hi.y)joinSides(commands[side.command],q);
            }else if(other.stackedOn(box)){
                stacked[side.index]=true;
                if(other.lo.y>box.hi.y)joinSides(q,commands[side.command]);
            }
        }
        sides.push_back({index,i});
    }
    for(auto side:sides)if(stacked[side.index]){
        for(auto lid:sides)if(lid.index==side.index && lid.command!=side.command &&
           Bounds(commands[lid.command]).coversRim(commands[side.command])){
            anchors[side.command].lid=int16_t(lid.command);
            break;
        }
    }
}

// Big Drizzit's two fans are open where they meet the articulated neck.
// Identify the paired cheek strips by their shared edges with the crest
// and brow. Their projected vertices follow the actual pose, including
// angles where the face list has been reordered by the depth sort.
void close_collar(){
    if(commands.size()>=4096)return;
    auto same=[](Point a,Point b){return a.x==b.x && a.y==b.y;};
    for(size_t i=0;i<commands.size();++i){
        const auto& left=commands[i];
        if(left.w!=8 || left.h!=48 || !(left.ctrl&worldTexture))continue;
        const auto owner=anchors[i].key>>32;
        if(owner<0x060def00 || owner>=0x060e4f00 || (owner&255))continue;
        auto part=[&](size_t j,unsigned w,unsigned h){
            const auto& q=commands[j];
            return q.w==w && q.h==h && (q.ctrl&worldTexture) && (anchors[j].key>>32)==owner;
        };
        size_t other=commands.size(),upper=commands.size();
        for(size_t j=0;j<commands.size();++j){
            const auto& q=commands[j];
            if(j!=i && part(j,8,48) && q.src==left.src)other=j;
            if(part(j,32,48) && same(q.p[0],left.p[0]) && same(q.p[3],left.p[3]))upper=j;
        }
        if(upper==commands.size() || other==commands.size())continue;
        const auto& right=commands[other];
        size_t opposite=commands.size();
        for(size_t j=0;j<commands.size();++j){
            const auto& q=commands[j];
            if(part(j,32,48) && q.src==commands[upper].src &&
               same(q.p[1],right.p[0]) && same(q.p[2],right.p[3]))opposite=j;
        }
        if(opposite==commands.size())continue;
        for(size_t j=0;j<commands.size();++j){
            if(!part(j,16,24))continue;
            Quad lining=commands[j];
            if(!same(lining.p[3],commands[upper].p[1]) || !same(lining.p[2],commands[opposite].p[0]))continue;
            // Use the brow's opaque scales as an inside surface. Only
            // expose it from behind, beneath the existing face artwork.
            const auto a=lining.p[3],b=lining.p[2],c=right.p[2],d=left.p[2];
            auto cross=[](Point a,Point b,Point c){return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);};
            if(cross(a,b,c)<=0 || cross(c,d,a)<=0)return;
            lining.p[0]=a;lining.p[1]=b;lining.p[2]=c;lining.p[3]=d;
            Anchor backing{};
            backing.key=anchors[j].key|1;
            backing.depth={anchors[j].depth[3],anchors[j].depth[2],anchors[other].depth[2],anchors[i].depth[2]};
            // Keep the collar in front of inside surfaces. Otherwise the
            // far eye can appear a second time between the horns.
            size_t at=0;
            while(at<anchors.size() && ((anchors[at].key>>32)!=owner || anchors[at].interior))++at;
            if(at==anchors.size())return;
            commands.insert(commands.begin()+at,lining);
            anchors.insert(anchors.begin()+at,backing);
            return;
        }
    }
}

// A retractable ladder is a vertical sheet of cutouts. Its collision
// box can be empty, including while the rungs are sliding down a wall.
// Inspect the original 4-bit coverage, independent of palette and packs.
const Box* ladder_panel(size_t i,const uint8_t* texture) {
    const unsigned owner=uint32_t(anchors[i].key>>32);
    const unsigned index=(owner-0x060def00u)>>8;
    if(index>=96 || (owner&255) || ready.models[index].gate)return nullptr;
    const Box& b=ready.models[index].bounds;
    const int w=b.hi.x-b.lo.x,d=b.hi.z-b.lo.z;
    if((w && d) || w+d<16 || w+d>128 || b.hi.y-b.lo.y<2*(w+d))return nullptr;
    const auto& q=commands[i];
    if(!q.w || q.src+q.w*q.h/2>524288)return nullptr;
    // Multiple solid crossbars separated by open rows distinguish a
    // ladder from a grille with vertical bars through the centre.
    bool gap=true;
    int bars=0;
    for(unsigned y=0;y<q.h;++y){
        const auto* row=texture+q.src+y*q.w/2;
        if(!gap){
            gap=std::all_of(row+q.w/8,row+3*q.w/8,[](uint8_t v){return v==0;});
        }else if(std::all_of(row,row+q.w/2,[](uint8_t v){return (v&15) && (v>>4);})){
            if(++bars==3)return &b;
            gap=false;
        }
    }
    return nullptr;
}

// Recover this face on the four-unit map grid using the camera and
// pre-sort depths captured with the draw. The next frame may already be
// updating the live model table. Pixel and depth samples round down.
bool behind_actor(size_t j,const Position& feet,const Box& box) {
    const auto& q=commands[j];
    if(!q.inverse[0] || ready.focal<64 || ready.focal>4096)return false;
    std::array<Position,4> world;
    for(int k=0;k<4;++k){
        const int z=anchors[j].depth[k];
        const double u=(q.p[k].x-175.5)*z/ready.focal;
        const double v=(120.5-q.p[k].y)*z/ready.focal;
        auto axis=[&](int i,int lo,int hi,int& result){
            const auto* m=ready.basis.data()+3*i;
            const double delta=(u*m[0]+v*m[1]+(i==1?-1.:1.)*(z+.5)*m[2])/65536.;
            const double value=ready.eye[i]+delta;
            // Discard ambiguous projections. The model's local grid is
            // relative to its origin, which can move between frames.
            if(value<lo-4 || value>hi+4)return false;
            result=lo+4*int(std::lround((value-lo)/4));
            return true;
        };
        if(!axis(0,box.lo.x,box.hi.x,world[k].x) ||
           !axis(1,box.lo.y,box.hi.y,world[k].y) ||
           !axis(2,box.lo.z,box.hi.z,world[k].z))return false;
    }
    return inFrontOfWall(world,feet,ready.eye);
}

bool reverse_scenery(size_t j,const uint8_t* texture,const Position& feet,bool faceFirst) {
    const unsigned owner=uint32_t(anchors[j].key>>32);
    const unsigned idx=(owner-0x060e4f00u)/32;
    if(idx<512){
        const Box& box=ready.props[idx].bounds;
        if(box.reverse(feet,ready.eye,faceFirst))return true;
        return !faceFirst && !box.compact() && box.hi.y-box.lo.y>=32 &&
               feet.y<box.hi.y && feet.y+actorReach>=box.lo.y && behind_actor(j,feet,box);
    }

    const unsigned slot=(owner-0x060def00u)>>8;
    if(slot>=96 || (owner&255))return false;
    const auto& model=ready.models[slot];
    const auto& body=ready.moving[slot];
    if(model.gate || model.bounds.framedGate(body))
        return model.bounds.gateReverse(feet,ready.eye,faceFirst);
    // Platform furniture travels in the dynamic list. Its artwork can
    // overhang the collision box, so both must agree on the correction.
    if(model.bounds.compact())
        return body.compact() && model.bounds.reverse(feet,ready.eye,faceFirst) &&
               body.reverse(feet,ready.eye,faceFirst);
    return ladder_panel(j,texture) && model.bounds.reverse(feet,ready.eye,faceFirst);
}

// Keep original ranks for the scenery, actors, effects and HUD. Mark only
// conflicting pairs so the GPU resolves them at shared opaque pixels.
void mark_overlaps(const uint8_t* texture) {
    const bool combat=(ready.location&255)!=0;
    if(!ready.exploring && !combat)return;
    unsigned bit=1;
    for(size_t i=0;i<commands.size() && bit;++i){
        if(!anchors[i].actor || (commands[i].mode&~4u)!=8)continue;
        const unsigned owner=uint32_t(anchors[i].key>>32);
        // A preview in the next map has no actor slot or collision box.
        if(owner<0x060def00 || owner>=0x060e4f00 || (owner&255))continue;
        if(combat && owner!=0x060def00 && owner!=0x060df000)continue;
        const Position& feet=ready.actors[(owner-0x060def00)>>8];
        const Bounds actor(commands[i]);
        for(size_t j=0;j<commands.size();++j){
            auto& q=commands[j];
            if(!(q.ctrl&worldTexture))continue;
            const Bounds face(q);
            if(!actor.overlaps(face))continue;
            if(combat) {
                // Keep both combatants visible behind thin vertical posts.
                if(j<i || !face.post(q))continue;
            }else if(!reverse_scenery(j,texture,feet,j<i))continue;
            q.overlap|=bit;
            commands[i].overlap=bit;
        }
        if(commands[i].overlap){
            if(i && anchors[i-1].key==key(owner,0))commands[i-1].overlap=bit;
            bit<<=1;
        }
    }
}
void insert(DrawOrder next,int x,int y) {
    while(recording && cursor<ready.sides.size() && !(next<ready.sides[cursor].order)) {
        const Face& f=ready.sides[cursor++];
        Quad q=f.quad;
        for(auto& v:q.p){v.x+=x;v.y+=y;}
        append(q);
        if(recording)anchors.back()=f.anchor;
    }
}
}

namespace world_view {
static void moving_bounds(uint32_t object){
    // Dynamic scenery stores its world bounds after the pose data.
    const unsigned index=(object-0x060def00u)>>8;
    if(index>=96 || (object&255))return;
    pending.moving[index]={position(object+64),position(object+70)};
    // Snapshot the geometry once per model, before the game changes pose.
    auto& model=pending.models[index];
    if(model.checked)return;
    const unsigned type=ld8(object+9)&6;
    if(type==4)model.load(object);
    else if(type==2)model.load_gate(object);
}

// The compact shadow list can lose an entry when a character becomes
// hidden. Associate each slot with its actor before P002 sorts it.
void shadow(uint32_t slot,uint32_t actor) {
    const unsigned index=(slot-0x060E8F00u)/32;
    if(index<shadowActors.size())shadowActors[index]=actor;
}

void queue(uint32_t cmd,uint32_t depth,uint32_t object,uint32_t face,uint32_t depths) {
    const unsigned slot=command_slot(cmd);
    if(slot<1024) {
        pending.world=true;
        pending.depth[slot]=uint16_t(depth);
        // A scaled sprite changes size and offset as its cel changes.
        // Record the projected actor origin from P002's sprite routine.
        // Shadows use a separate list and have no cel-dependent offset.
        auto& a=pending.anchors[slot];
        if(!face) {
            const unsigned index=(object-0x060E8F00u)/32;
            a={index<shadowActors.size()?key(shadowActors[index],0):0,{}};
        } else if((ld16(cmd)&15)==1) {
            a={key(object,1),{int16_t(ld16(object+84))-int16_t(ld16(cmd+12)),
                              int16_t(ld16(object+86))-int16_t(ld16(cmd+14))},face};
            // Snapshot the animated actor flag with the drawing command.
            // The live slot can already belong to another cel at display time.
            a.actor=object>=0x060DEF00 && object<0x060E4F00 && !(object&255)
                    && (ld8(object+9)&8);
            if(a.actor)pending.actors[(object-0x060def00)>>8]=position(object);
            if(depth<3071)a.depth.fill(uint16_t(depth));
            if(object==0x060def00 && depth<3071)pending.focusDepth=uint16_t(depth);
        } else {
            a={key(object,face),{}};
            // R12 still points to the unsorted corner depths. A force-back
            // face is an intentional backdrop and keeps the game's priority.
            a.backdrop=depth>=3071;
            if(depths)
                for(int i=0;i<4;++i)a.depth[i]=ld16(depths+2*i);
            moving_bounds(object);
        }
    }
}

// Both per-face and whole-model culling feed this same display-only list.
static void extra_face(gpu::Quad q,const int (&z)[4],uint32_t obj,uint32_t owner,unsigned slot) {
    using namespace gpu;
    if (pending.sides.size()>=1024) return;
    int lo=32767,hi=-32768,top=32767,bt=-32768,sum=0;
    for(int i=0;i<4;++i) {
        auto [x,y]=q.p[i];
        sum+=z[i];
        if(z[i]<=0 || z[i]>3071)return;
        if(stair_camera::pending){
            const double h=stair_camera::pending/65536.0;
            const double vz=h*int32_t(ld32(0x060DE028));
            if(z[i]>vz+1){
                const double f=ld16(0x060DE010);
                x+=int(std::lround((x*vz+h*f*int32_t(ld32(0x060DE020)))/(z[i]-vz)));
                y+=int(std::lround((y*vz-h*f*int32_t(ld32(0x060DE024)))/(z[i]-vz)));
            }
        }
        lo=std::min(lo,x);hi=std::max(hi,x);top=std::min(top,y);bt=std::max(bt,y);
        q.p[i]={x,y};
    }
    const int halfW=((352+2*captureMargin)*viewPercent.back()+199)/200;
    constexpr int halfH=(height*viewPercent.back()+199)/200;
    if(lo>=halfW || hi< -halfW || top>=halfH || bt< -halfH)return;
    const int flags=ld8(obj),shade=ld8(obj+6);
    int depth=sum/4;
    switch((flags>>2)&3){
        case 1: depth=*std::max_element(z,z+4);break;
        case 2: depth=*std::min_element(z,z+4);break;
        case 3: depth=3071;break;
    }
    unsigned material=ld16(obj)&511;
    for(unsigned i=0;i<4;++i) {
        const unsigned a=0x060fe0e4+i*8;
        if(material==ld16(a)){material=ld16(a+2);break;}
    }
    if(material>=512)return;
    const unsigned desc=ld32(0x0607f800+material*4);
    const uint32_t table=(ld8(0x060fdc56)?0x060197a8:0x060195a8)+2*(shade&0xc0);
    unsigned light=0;
    for(int i=0;i<4;++i){ q.light[i]=ld16(table+2*((z[i]+8)>>6));light|=q.light[i]; }
    q.mode=0x188c|((flags&16)?3:0)|((flags&2)?256:0);
    if(light==0x4210)q.mode&=~4u;
    q.ctrl=0x1002|extraFace|projected;
    q.color=0xee00+((desc&0x3fc00)>>8);
    q.src=((desc>>16)&0xfffc)*8;
    q.w=(((desc&0x3c0)+64)>>6)*8;
    q.h=((desc&63)+1)*2;
    q.limitX=q.right=351;q.limitY=q.bottom=239;
    moving_bounds(owner);
    pending.sides.push_back({{depth,slot},q,{key(owner,obj),{}}});
    pending.sides.back().anchor.backdrop=depth>=3071;
    for(int i=0;i<4;++i)pending.sides.back().anchor.depth[i]=uint16_t(z[i]);
}

void outside(uint32_t addr,uint32_t obj,uint32_t depths,uint32_t owner) {
    gpu::Quad q{};
    int z[4];
    for(int i=0;i<4;++i){
        q.p[i]={int16_t(ld16(addr+12+4*i)),int16_t(ld16(addr+14+4*i))};
        z[i]=int16_t(ld16(depths+2*i));
    }
    extra_face(q,z,obj,owner,command_slot(addr));
}

// Project a model into the private draw list. This also works for a
// neighbouring map whose records have no live SH-2 object slots yet.
static void project_model(uint32_t owner,Position origin,uint32_t vertices,uint32_t axis,uint32_t face,
                          bool second,bool direct=false,uint32_t clipped=0,uint32_t cmd=0,bool interior=false) {
    if(pending.sides.size()>=1024)return;
    auto valid=[](uint32_t p,unsigned bytes){
        return p>=0x06000000 && p<=0x06100000-bytes;
    };
    if(!valid(vertices,2) || !valid(face,2))return;
    if(second){
        vertices+=2+6*ld16(vertices);
        face+=ld16(face);
        if(!direct)for(int i=0;i<3;++i){
            if(!valid(axis,1))return;
            axis+=1+ld8(axis);
        }
    }
    if(!valid(vertices,2))return;
    face+=2;
    if(clipped){
        if(!valid(clipped,8) || clipped<face || (clipped-face)%8 || (clipped-face)/8>=512)return;
        face=clipped;
    }
    const unsigned count=ld16(vertices);
    if(!count || count>256 || !valid(vertices,2+6*count))return;
    // Moving models can store signed XYZ offsets in the live vertex
    // buffer. Their +24 pointer is the rest pose, not an axis table.
    int positions[3][64],matrix[3][3],delta[3];
    unsigned sizes[3]{};
    for(int i=0;i<3;++i){
        delta[i]=(i==0?origin.x:i==1?origin.y:origin.z)-int16_t(ld16(0x060de038+2*i));
        for(int j=0;j<3;++j)matrix[i][j]=int32_t(ld32(0x060de014+12*i+4*j));
        if(direct)continue;
        if(!valid(axis,1))return;
        sizes[i]=ld8(axis++);
        if(!sizes[i] || sizes[i]>64 || !valid(axis,sizes[i]))return;
        for(unsigned j=0;j<sizes[i];++j)positions[i][j]=4*int8_t(ld8(axis++));
    }
    // P002 tests the first XYZ entry before drawing a model. On the
    // shaft curtains this point is deliberately suspended above all
    // the panels by more than the width of the shaft. Recovering that
    // rejected model puts an opaque wall in front of the moving lift.
    // Respect the cutaway on both halves. Keep every original command,
    // including the moving skirt below the platform.
    if(!direct && owner>=0x060e4f00 && owner<0x060e8f00 && sizes[1]>=3){
        auto span=[&](int axis){
            const auto [lo,hi]=std::minmax_element(positions[axis],positions[axis]+sizes[axis]);
            return *hi-*lo;
        };
        const auto [lo,hi]=std::minmax_element(positions[1]+1,positions[1]+sizes[1]);
        const int gap=positions[1][0]-*hi;
        if(gap>0 && std::min(gap,*hi-*lo)>std::max(span(0),span(2)))return;
    }
    struct Vertex { gpu::Point p; int z; };
    Vertex projected[256];
    // A clipped corner rejects just this face. Project only its four
    // vertices and leave the other faces to the original command list.
    for(unsigned n=0;n<(clipped?4u:count);++n){
        const unsigned i=clipped?ld8(face+2+n):n;
        if(i>=count)return;
        int64_t v[3]{};
        for(int j=0;j<3;++j){
            const unsigned off=ld16(vertices+2+6*i+2*j);
            if(!direct && (off%12 || off/12>=sizes[j]))return;
            const int64_t t=delta[j]+(direct ? int16_t(off) : positions[j][off/12]);
            v[0]+=t*matrix[j][0];
            v[1]+=t*matrix[j][1];
            v[2]+=(j==1?-t:t)*matrix[j][2];
        }
        const int z=int32_t(v[2])>>16;
        projected[i]={};
        if(z<=0 || z>3071)continue;
        // Same perspective table and integer rounding as both SH-2 routines.
        const int64_t scale=ld32(0x06014514+4*z);
        const int x=int((int32_t(v[0])*scale)>>32);
        const int y=-int((int32_t(v[1])*scale)>>32);
        if(x>-1024 && x<1023 && y>-1024 && y<1023)projected[i]={{x,y},z};
    }
    // Each processor keeps its own next command pointer between models.
    const unsigned slot=command_slot(clipped?cmd:ld32(second?0x060de050:0x060fe170));
    for(unsigned n=0;n<512 && valid(face,8);++n,face+=8){
        const unsigned flags=ld8(face);
        if(flags==255)break;
        gpu::Quad q{};
        int z[4];
        bool visible=true;
        for(int j=0;j<4;++j){
            const unsigned i=ld8(face+2+((4-j)&3)); // A,D,C,B in model storage
            if(i>=count)return;
            q.p[j]=projected[i].p;
            z[j]=projected[i].z;
            visible&=z[j]>0;
        }
        const auto& [a,b,c,d]=q.p;
        const int cross=(d.x-a.x)*(c.y-d.y)-(d.y-a.y)*(c.x-d.x);
        const bool front=(flags&32) || ((cross<0)!=bool(flags&64));
        if(visible && front!=interior)
            extra_face(q,z,face,owner,slot);
        if(clipped || (flags&128))break;
    }
}

static void live_model(uint32_t owner,bool second,bool direct,uint32_t face,uint32_t cmd) {
    owner&=~0x20000000u;
    const bool fixed=owner>=0x060e4f00 && owner<0x060e8f00 && !(owner&31);
    const bool moving=owner>=0x060def00 && owner<0x060e4f00 && !(owner&255);
    if(!moving && (!fixed || direct))return;
    project_model(owner,position(owner),ld32(owner+16),ld32(owner+24),ld32(owner+28),second,direct,face,cmd);
}

void outside_model(uint32_t owner,bool second,bool direct) {
    live_model(owner,second,direct,0,0);
}

void clipped_face(uint32_t cmd,uint32_t face,uint32_t owner,uint32_t table) {
    // P002 uses the same sentinel for a corner outside its projection
    // limits and a corner behind the camera. Recalculate depth and
    // winding before admitting the face to the display-only list.
    if(table!=0x060de700 && table!=0x060f6500)return;
    const bool direct=owner>=0x060def00 && owner<0x060e4f00 && (ld8(owner+9)&2);
    live_model(owner,table==0x060f6500,direct,face,cmd);
}

#include "gpu_crossing.inc"
#include "gpu_lights.inc"

// All three articulated dragons use the same seven-part rig. The head
// and neck use live vertices, the other parts use indexed coordinates.
// The tail, legs and torso change order between poses. Identify the
// assembly from the first SH-2 face counts, independent of map or slot.
static void line_articulated_model() {
    auto face_count=[](uint32_t o,bool direct){
        if((ld8(o+9)&14)!=(direct?2:4))return 0u;
        const uint32_t f=ld32(o+28);
        if(f<0x06000000 || f>0x060ffffe)return 0u;
        const unsigned bytes=ld16(f);
        return (bytes&7) || bytes>0x060ffffeu-f ? 0u : bytes/8;
    };
    for(unsigned i=0;i+6<96;++i){
        const uint32_t first=0x060def00+256*i;
        if(face_count(first,true)!=31 || face_count(first+512,false)!=20)continue;
        const auto neck=face_count(first+256,true);
        if(neck!=5 && neck!=7)continue;
        std::array<unsigned,4> body;
        for(unsigned j=0;j<body.size();++j)body[j]=face_count(first+256*(j+3),false);
        std::sort(body.begin(),body.end());
        if(body[0]!=16 || body[1]!=29 || body[2]!=29 || body[3]<61 || body[3]>68)continue;
        // Only back pieces already in the display list. A hidden head
        // or an absent limb must stay hidden. Never issue guest commands.
        std::vector<uint64_t> submitted;
        int farthest=0;
        auto remember=[&](const Anchor& a,int depth){
            if(uint32_t(a.key>>32)-first>=7*256u || a.backdrop)return;
            submitted.push_back(a.key);
            farthest=std::max(farthest,depth);
        };
        for(unsigned k=0;k<1024;++k)if(pending.depth[k])remember(pending.anchors[k],pending.depth[k]);
        for(const auto& f:pending.sides)remember(f.anchor,f.order.depth);
        if(submitted.empty())return;
        std::sort(submitted.begin(),submitted.end());
        auto& faces=pending.sides;
        const auto begin=faces.size();
        for(unsigned j=0;j<7;++j){
            const uint32_t o=first+256*j;
            const auto it=std::lower_bound(submitted.begin(),submitted.end(),key(o,0));
            if(it==submitted.end() || (*it>>32)!=o)continue;
            for(bool second:{false,true})
                project_model(o,position(o),ld32(o+16),ld32(o+24),ld32(o+28),second,j<2,0,0,true);
        }
        // Reuse each face's material, corner lights and motion identity.
        // Draw inside surfaces far-to-near underneath the whole assembly
        // so an interior can never win over an original exterior texel.
        auto b=faces.begin()+begin;
        faces.erase(std::remove_if(b,faces.end(),[&](const Face& f){
            return std::binary_search(submitted.begin(),submitted.end(),f.anchor.key);
        }),faces.end());
        b=faces.begin()+begin;
        std::stable_sort(b,faces.end(),[](const Face& a,const Face& b){return a.order<b.order;});
        for(;b!=faces.end();++b){
            b->anchor.interior=true;
            b->quad.ctrl&=~gpu::extraFace; // Also inside the original viewport.
            b->order={farthest+1,0};
        }
        return;
    }
}

// During fights and scripted views the camera tracks a separate target.
// Project it with this list's view matrix so a hit flash, jump or missing
// sprite can't shift the focus between fighters. Match the foot-level
// depth used by the normal follow camera (target is 32 units above it).
static uint16_t focus_depth(const Table& t){
    if(t.exploring && t.focusDepth)return t.focusDepth;
    const auto target=position(0x060FDD4C);
    const int64_t x=target.x-t.eye[0],y=target.y-32-t.eye[1],z=target.z-t.eye[2];
    const auto depth=(x*t.basis[2]-y*t.basis[5]+z*t.basis[8]+32768)/65536;
    return depth>=16 && depth<3071 ? uint16_t(depth) : t.focusDepth;
}

void upload(uint32_t source) {
    if(source==0x060e9700 && pending.world){
        if(fixDepth)line_articulated_model();
        const unsigned room=ld16(0x060fdd3e);
        const bool preview=connected && !ld8(0x060fdcef) && !ld8(0x060fdcf2);
        if(preview || (room<crossing::rooms && crossing::water_surface(room)))crossing::extend(preview);
    }
    ready=std::move(pending);
    pending=Table{};
    if(source!=0x060e9700)ready=Table{};
    // Tag this scene at DMA time. Live flags can change before the picture
    // reaches the screen, especially on entry to and exit from a battle.
    ready.exploring=ready.world && !ld8(0x060FDCEF) && !ld8(0x060FDCF2);
    if(ready.world) {
        ready.location=(uint32_t(ld16(0x060FDD3E))<<16)|(ld8(0x060FDCEF)<<8)|ld8(0x060FDCF2);
        ready.period=ld8(0x060FDC53);
        ready.correction=stair_camera::pending;
        ready.focal=ld16(0x060de010);
        for(unsigned i=0;i<9;++i)ready.basis[i]=int32_t(ld32(0x060de014+4*i));
        for(int i=0;i<3;++i)ready.eye[i]=int16_t(ld16(0x060DE038+2*i));
        ready.focusDepth=focus_depth(ready);
        capture_lights(ready);
    }
    if(ready.exploring){
        auto record=[](const Anchor& a){
            const auto owner=uint32_t(a.key>>32);
            const unsigned idx=(owner-0x060e4f00u)/32;
            if(idx<512 && !ready.props[idx].checked)ready.props[idx].load(owner);
        };
        for(auto& a:ready.anchors)record(a);
        for(auto& f:ready.sides)record(f.anchor);
    }
    std::stable_sort(ready.sides.begin(),ready.sides.end(),[](const Face& a,const Face& b){return a.order<b.order;});
}
}

namespace gpu {
// Evaluate the half-tick pose of the *geometry*. No frame pixels enter
// this calculation. The next draw may have different culling, z order,
// sprite texture addresses and even a different number of commands.
bool sample_motion(const Scene& from,const Scene& to,std::vector<Travel>& motion) {
    motion.clear();
    const bool crossing=from.location!=to.location;
    if(crossing && (!from.exploring || !to.exploring ||
        from.neighbour!=int(to.location>>16) || to.neighbour!=int(from.location>>16)))return false;
    if(from.period!=2 || to.period!=2 ||
       from.anchors.size()!=from.commands.size() || to.anchors.size()!=to.commands.size())return false;
    for(int i=0;i<3;++i){
        const int shift=crossing?from.shift[i]:0;
        if(crossing && shift!=-to.shift[i])return false;
        if(std::abs(from.eye[i]-to.eye[i]-shift)>(crossing?48:96))return false;
    }
    auto identity=[&](const Anchor& a)->uint64_t{
        if(!crossing)return a.key;
        if(a.placement)return key(a.placement,uint32_t(a.key));
        // Live actor slots can be recycled on entry. Only the player and
        // companion keep their identities. Remote placement keys already
        // use disc record addresses instead of a local object slot.
        const uint32_t owner=uint32_t(a.key>>32);
        if(owner>=0x060def00 && owner<0x060e8f00 && owner!=0x060def00 && owner!=0x060df100)return 0;
        return a.key;
    };

    // A page can drop a whole wall of static faces on entry. Continue
    // projecting the outgoing faces for this half step, only when the
    // camera translated without rotating or changing its lens.
    const bool translate=crossing && from.basis==to.basis && from.focal==to.focal &&
                         from.focal>=64 && from.focal<=4096;
    double delta[3]{};
    if(translate)for(int i=0;i<3;++i){
        const int d=from.eye[i]-to.eye[i]-from.shift[i]+(i==1?to.correction-from.correction:0);
        for(int j=0;j<3;++j)
            delta[j]+=double(i==1 && j==2?-d:d)*from.basis[i*3+j]/65536.;
    }
    auto continueFace=[&](const Anchor& a,const Quad& q,Travel& step){
        if(!translate || !a.placement || a.backdrop || (q.ctrl&15)!=2)return false;
        for(int j=0;j<4;++j){
            const auto z=a.depth[j];
            if(z<32 || z>=3071 || z+delta[2]<32)return false;
            const double dx=(delta[0]*from.focal-(q.p[j].x-176)*delta[2])/(z+delta[2]);
            const double dy=(-delta[1]*from.focal-(q.p[j].y-120)*delta[2])/(z+delta[2]);
            if(std::abs(dx)>80 || std::abs(dy)>80)return false;
            step[j]={int(std::lround(dx)),int(std::lround(dy))};
        }
        return true;
    };

    using Entry=std::pair<uint64_t,size_t>;
    std::vector<Entry> index;
    index.reserve(to.anchors.size());
    for(size_t i=0;i<to.anchors.size();++i)
        if(auto k=identity(to.anchors[i]))index.emplace_back(k,i);
    std::sort(index.begin(),index.end());
    motion.resize(from.commands.size());
    unsigned faces=0,matched=0;
    bool moving=false;
    for(size_t i=0;i<from.commands.size();++i){
        const Anchor& a=from.anchors[i];
        if(!a.key)continue; // HUD or another absolute screen command
        const auto& q=from.commands[i];
        const bool sprite=uint32_t(a.key)==1,shadow=uint32_t(a.key)==0;
        if(!sprite && !shadow)++faces;
        const auto id=identity(a);
        if(!id)continue;
        auto it=std::lower_bound(index.begin(),index.end(),Entry{id,0});
        if(it==index.end() || it->first!=id ||
           (it+1!=index.end() && (it+1)->first==id)){
            Travel step{};
            if(continueFace(a,q,step))motion[i]=step;
            continue;
        }
        const auto& dest=to.commands[it->second];
        if((q.ctrl&15)!=(dest.ctrl&15))continue;
        Travel step{};
        const auto& target=to.anchors[it->second];
        const bool flipped=(q.p[0].x>q.p[2].x)!=(dest.p[0].x>dest.p[2].x) ||
                           (q.p[0].y>q.p[2].y)!=(dest.p[0].y>dest.p[2].y);
        if(sprite && (a.cel!=target.cel || flipped || q.w!=dest.w || q.h!=dest.h)){
            const auto origin=target.pivot;
            const Point d{dest.p[0].x+origin.x-q.p[0].x-a.pivot.x,
                          dest.p[0].y+origin.y-q.p[0].y-a.pivot.y};
            step.fill(d); // keep the complete current cel, including its facing
        } else {
            // For an unchanged cel the size is a projection of its depth.
            // Let the camera move towards and away from it on every field.
            if(shadow && q.src!=dest.src)continue;
            for(int j=0;j<4;++j)step[j]={dest.p[j].x-q.p[j].x,dest.p[j].y-q.p[j].y};
        }
        // Avoid moving a stale slot across the screen on a cut, teleport
        // or shadow reorder. Reject the whole surface together.
        int limit=shadow?32:80;
        int travel=0;
        for(auto v:step)travel=std::max({travel,std::abs(v.x),std::abs(v.y)});
        if(travel>limit)continue;
        if(!sprite && !shadow)++matched;
        moving|=travel!=0;
        motion[i]=step;
    }
    // Count common faces against the smaller visible set. An outgoing
    // page can have many more commands than the incoming one.
    if(translate){
        unsigned incoming=0;
        for(const auto& a:to.anchors)incoming+=uint32_t(a.key)>1;
        faces=std::min(faces,incoming);
    }
    if(!moving || !faces || matched*2<faces || (crossing && matched<8))motion.clear();
    return !motion.empty();
}

void start(int buffer,bool packed) {
    drawing=&buffers[buffer];
    current={};
    commands.clear();
    anchors.clear();
    if(packed)drawing->world=false;
    recording=ready.world && !packed;
    inWorld=false;
    cursor=0;
}
void order(unsigned addr,int x,int y) {
    inWorld=addr && addr/32<1024 && ready.depth[addr/32];
    current=inWorld ? ready.anchors[addr/32] : Anchor{};
    if(inWorld)insert({ready.depth[addr/32],addr/32},x,y);
}
void append(const Quad& q) {
    if(commands.size()>=4096) {recording=false;drawing->world=false;return;}
    commands.push_back(q);
    anchors.push_back(current);
    auto& stored=commands.back();
    if(inWorld)stored.ctrl|=projected;
    // Classify P002 surfaces from their original draw mode, including
    // recovered side faces. Mesh lights stay effects even in a solid pass.
    if((stored.ctrl&projected) && (stored.ctrl&15)==2 && (stored.mode&~0x804u)==0x1088)
        stored.ctrl|=worldTexture;
}
void finish(const uint8_t* tex,const uint16_t* pixels,int x,int y) {
    // Dialogue and the notebook can submit an empty list while VDP2
    // changes independently. Keep the drawing and the textures that made
    // this exact framebuffer, including the original local coordinates.
    if(recording && !commands.empty()) {
        insert({0,1024},x,y);
        if(!recording)return;
        drawing->basis=ready.basis;
        drawing->focal=ready.focal;
        drawing->lights=ready.lights;
        if(ready.crossing){
            drawing->shift=ready.shift;
            size_t write=0;
            for(size_t i=0;i<commands.size();++i){
                const auto owner=uint32_t(anchors[i].key>>32);
                auto index=(owner-0x060e4f00u)/32;
                if(index<512 && ready.replaced[index])continue;
                if(index<512)anchors[i].placement=ready.placements[index];
                if(write!=i){commands[write]=commands[i];anchors[write]=anchors[i];}
                ++write;
            }
            commands.resize(write);
            anchors.resize(write);
        }
        if(world_view::fixDepth){
            close_collar();
            if(ready.exploring){
                for(size_t i=0;i<commands.size();++i){
                    auto& q=commands[i];
                    const auto& z=anchors[i].depth;
                    if((q.ctrl&worldTexture) && !anchors[i].backdrop && *std::min_element(z.begin(),z.end())>0 &&
                       *std::max_element(z.begin(),z.end())<3072){
                        q.lightFacing=light_facing(q,z,ready.focal);
                        // Rungs lie flush against the pillar. Break the four-unit
                        // depth tie only at opaque texels. Keep the original
                        // corners and depths for projection and motion.
                        const int bias=ladder_panel(i,tex)?8:0;
                        for(int j=0;j<4;++j)q.inverse[j]=1.f/std::max(1,z[j]-bias);
                    }
                }
                join_terrain(tex);
                join_platforms(tex);
            }
            mark_overlaps(tex);
        }
        drawing->commands.swap(commands);
        drawing->anchors.swap(anchors);
        drawing->location=ready.location;
        drawing->focusDepth=ready.focusDepth;
        drawing->water=ready.water;
        drawing->eye=ready.eye;
        drawing->origin=ready.origin;
        drawing->correction=ready.correction;
        drawing->neighbour=ready.neighbour;
        drawing->period=ready.period;
        std::memcpy(drawing->texture.data(),tex,drawing->texture.size());
        if(ready.companionPalette)
            std::memcpy(drawing->texture.data()+8*0xf208,g_wram_h+0x20068,32);
        std::memcpy(drawing->native.data(),pixels,sizeof drawing->native);
        drawing->world=true;
        drawing->exploring=ready.exploring;
        drawing->serial=++serial;
    }
    recording=false;
}
bool finish_held(int buffer,const uint8_t* texture,const uint16_t* pixels,uint64_t field,
                 const std::vector<unsigned>& addresses,bool identical){
    if(!ld8(0x060fdcef) || commands.empty() || commands.size()!=addresses.size())return false;
    // A saved command has no owner or depth. Reproject the two halves
    // of the live model lists, stopping at their respective end markers.
    for(uint32_t o=0x060e4f00;o<0x060e8f00 && ld16(o+8)!=0xffff;o+=32)
        for(bool second:{false,true})world_view::outside_model(o,second,false);
    for(uint32_t o=0x060def00;o<0x060e4f00 && ld16(o+8)!=0xffff;o+=256){
        const auto type=ld8(o+9);
        if(!(type&6) || (type&8) || !(ld16(o+10)&16))continue;
        for(bool second:{false,true})world_view::outside_model(o,second,type&2);
    }
    // Reuse the saved order and exact draw modes in the original view.
    // Only fully clipped faces can be added for the wider camera.
    unsigned matched=0;
    auto recovered=[&](const Face& f){
        const auto& q=f.quad;
        for(size_t i=0;i<commands.size();++i){
            const auto& c=commands[i];
            const auto slot=addresses[i]/32;
            if(c.src!=q.src || (c.ctrl&15)!=2 || pending.depth[slot])continue;
            if(!std::equal(q.p,q.p+4,c.p,[](Point a,Point b){
                return a.x+176==b.x && a.y+120==b.y;
            }))continue;
            pending.anchors[slot]=f.anchor;
            pending.depth[slot]=uint16_t(f.order.depth);
            ++matched;
            return true;
        }
        return !std::all_of(q.p,q.p+4,[](Point p){return p.x<=-176;}) &&
               !std::all_of(q.p,q.p+4,[](Point p){return p.x>=176;}) &&
               !std::all_of(q.p,q.p+4,[](Point p){return p.y<=-120;}) &&
               !std::all_of(q.p,q.p+4,[](Point p){return p.y>=120;});
    };
    auto& sides=pending.sides;
    const bool full=sides.size()>=1024;
    sides.erase(std::remove_if(sides.begin(),sides.end(),recovered),sides.end());
    if(full || !matched || matched!=std::count_if(commands.begin(),commands.end(),
            [](const Quad& q){return (q.ctrl&15)==2;})){
        pending=Table{};
        return false;
    }
    std::vector<Quad> saved;
    saved.swap(commands);
    pending.world=true;
    world_view::upload(0x060e9700);
    ready.period=0;
    start(buffer,false);
    for(size_t i=0;i<saved.size();++i){
        order(addresses[i],176,120);
        saved[i].ctrl|=projected;
        append(saved[i]);
    }
    finish(texture,pixels,176,120);
    select(buffer,pixels,field);
    // Dialogue keeps flipping the two buffers without submitting a draw.
    if(identical && shown->world)buffers[buffer^1]=*shown;
    drawing=nullptr;
    ready=Table{};
    return shown && shown->world;
}
void select(int buffer,const uint16_t* pixels,uint64_t field){
    selectedAt=field;
    selectedSerial=serial;
    shown=&buffers[buffer];
    if(shown->world && std::memcmp(shown->native.data(),pixels,sizeof shown->native)!=0){
        // A CPU write or a hardware erase takes precedence over a held list.
        shown->world=false;
        auto& other=buffers[buffer^1];
        if(other.world && !std::memcmp(other.native.data(),pixels,sizeof other.native))
            *shown=other; // The game may immediately reuse the other drawing buffer.
    }
}
bool prepare(bool normal,uint64_t field){
    layers.side=captureMargin;
    layers.next=nullptr;
    layers.eighths=0;
    layers.motion.clear();
    layers.scene=normal && world_view::enabled && shown && shown->world?shown:nullptr;
    // VBlank-out selects the front buffer before beginning the next draw.
    // P002 normally flips every two fields. Map changes can take three
    // or four. Close half the remaining distance on each extra refresh,
    // never going past the finished back buffer or delaying a real flip.
    if(layers.scene && field>=selectedAt+2 && drawing && shown!=drawing &&
       drawing->world && serial==selectedSerial+1 && drawing->serial==shown->serial+1){
        if(sample_motion(*shown,*drawing,layers.motion)){
            layers.next=drawing;
            const auto age=field-selectedAt;
            layers.eighths=age==2 ? 4 : age==3 ? 6 : 7;
        }
    }
    return layers.scene!=nullptr;
}
void reset(){
    pending=Table{};ready=Table{};recording=false;
    world_view::crossing::bank={};
    shadowActors.fill(0);
    layers.scene=layers.next=nullptr;shown=drawing=nullptr;
    layers.eighths=0;
    layers.motion.clear();
    for(auto& f:buffers)f.world=false;
}
}
