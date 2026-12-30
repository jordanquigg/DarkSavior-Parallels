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
    bool checked=false;
    void load(uint32_t owner) {
        checked=true;
        measure(ld32(owner+24)&0x07ffffffu,position(owner));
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
    bool outdoors=false;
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
void join_platforms() {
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

// Keep original ranks for the scenery, actors, effects and HUD. Mark only
// conflicting pairs so the GPU resolves them at shared opaque pixels.
void mark_overlaps() {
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
            } else {
                const unsigned model=uint32_t(anchors[j].key>>32);
                const unsigned idx=(model-0x060e4f00u)/32;
                if(idx>=512 || !ready.props[idx].bounds.reverse(feet,ready.eye,j<i))continue;
            }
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
            // Dynamic scenery stores its world bounds after the pose data.
            const unsigned index=(object-0x060def00u)>>8;
            if(index<96 && !(object&255))
                pending.moving[index]={position(object+64),position(object+70)};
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
static void project_model(uint32_t owner,Position origin,uint32_t vertices,uint32_t axis,uint32_t face,bool second) {
    if(pending.sides.size()>=1024)return;
    auto valid=[](uint32_t p,unsigned bytes){
        return p>=0x06000000 && p<=0x06100000-bytes;
    };
    if(!valid(vertices,2) || !valid(axis,1) || !valid(face,2))return;
    if(second){
        vertices+=2+6*ld16(vertices);
        face+=ld16(face);
        for(int i=0;i<3;++i){
            if(!valid(axis,1))return;
            axis+=1+ld8(axis);
        }
    }
    if(!valid(vertices,2))return;
    const unsigned count=ld16(vertices);
    if(!count || count>256 || !valid(vertices,2+6*count))return;
    int positions[3][64],matrix[3][3];
    unsigned sizes[3];
    for(int i=0;i<3;++i){
        if(!valid(axis,1))return;
        sizes[i]=ld8(axis++);
        if(!sizes[i] || sizes[i]>64 || !valid(axis,sizes[i]))return;
        const int d=(i==0?origin.x:i==1?origin.y:origin.z)-int16_t(ld16(0x060de038+2*i));
        for(unsigned j=0;j<sizes[i];++j)positions[i][j]=d+4*int8_t(ld8(axis++));
        for(int j=0;j<3;++j)matrix[i][j]=int32_t(ld32(0x060de014+12*i+4*j));
    }
    struct Vertex { gpu::Point p; int z; };
    Vertex projected[256];
    for(unsigned i=0;i<count;++i){
        int64_t v[3]{};
        for(int j=0;j<3;++j){
            const unsigned off=ld16(vertices+2+6*i+2*j);
            if(off%12 || off/12>=sizes[j])return;
            int64_t t=positions[j][off/12];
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
    const unsigned slot=command_slot(ld32(second?0x060de050:0x060fe170));
    face+=2;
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
        if(visible && ((flags&32) || ((cross<0)!=bool(flags&64))))
            extra_face(q,z,face,owner,slot);
        if(flags&128)break;
    }
}

void outside_model(uint32_t owner,bool second) {
    owner&=~0x20000000u;
    if(owner<0x060e4f00 || owner>=0x060e8f00 || (owner&31))return;
    project_model(owner,position(owner),ld32(owner+16),ld32(owner+24),ld32(owner+28),second);
}

#include "gpu_crossing.inc"
#include "gpu_lights.inc"

void upload(uint32_t source) {
    if(source==0x060e9700 && pending.world){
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
        drawing->outdoors=ready.outdoors;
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
            if(ready.exploring){
                for(size_t i=0;i<commands.size();++i){
                    auto& q=commands[i];
                    const auto& z=anchors[i].depth;
                    if((q.ctrl&worldTexture) && !anchors[i].backdrop && *std::min_element(z.begin(),z.end())>0 &&
                       *std::max_element(z.begin(),z.end())<3072){
                        q.lightFacing=light_facing(q,z,ready.focal);
                        for(int j=0;j<4;++j)q.inverse[j]=1.f/z[j];
                    }
                }
                join_terrain(tex);
                join_platforms();
            }
            mark_overlaps();
        }
        drawing->commands.swap(commands);
        drawing->anchors.swap(anchors);
        drawing->location=ready.location;
        drawing->focusDepth=ready.exploring?ready.focusDepth:0;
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
    layers.motion.clear();
    layers.scene=normal && world_view::enabled && shown && shown->world?shown:nullptr;
    // VBlank-out selects the front buffer before beginning the next draw.
    // Only use the second refresh of a two-field update. The next geometry
    // is already finished, so this never waits for or advances the game.
    if(layers.scene && field==selectedAt+2 && drawing && shown!=drawing &&
       drawing->world && serial==selectedSerial+1 && drawing->serial==shown->serial+1){
        if(sample_motion(*shown,*drawing,layers.motion))layers.next=drawing;
    }
    return layers.scene!=nullptr;
}
void reset(){
    pending=Table{};ready=Table{};recording=false;
    world_view::crossing::bank={};
    shadowActors.fill(0);
    layers.scene=layers.next=nullptr;shown=drawing=nullptr;
    layers.motion.clear();
    for(auto& f:buffers)f.world=false;
}
}
