// Match seamless exits in the US directory to the two resident placement
// pages. The original loader, actor slots and room scripts stay independent.
namespace crossing {
constexpr unsigned directory=0x06020348,rooms=0x32c;
constexpr unsigned entry(unsigned id){return directory+8*id;}
// Shared background families in the US directory. The top bits of
// swamp pages distinguish the shallow and deep waterlines.
static bool water_surface(unsigned id){
    const auto type=ld8(entry(id)+2);
    return type==1 || type==2 || ((type&0xef)==0x22 && ld8(entry(id)+3)==0x0b);
}
struct Placement {
    Position pos;
    unsigned model;
    bool operator==(const Placement& p)const{
        return model==p.model && pos.x==p.pos.x && pos.y==p.pos.y && pos.z==p.pos.z;
    }
    Placement translated(Position d)const{
        return {{pos.x+d.x,pos.y+d.y,pos.z+d.z},model};
    }
};
struct Link {
    int here,there;
    int x,z;
    Position shift;
    bool alongX;
    std::array<bool,512> replaced{};
    std::vector<unsigned> extra;
    // The same placement is assigned different live object slots by
    // each page. Use the lower of its two record addresses as a stable
    // identity for the one refresh where both pages are being compared.
    std::array<uint32_t,512> identity{};
    int depth(Position p)const{return alongX?p.x-x:p.z-z;}
    int lateral(Position p)const{return std::abs(alongX?p.z-z:p.x-x);}
    bool farSide(Position p)const{
        const int d=depth(p);
        return ((alongX?shift.x:shift.z)<0?d<0:d>=0) &&
               lateral(p)<=400 && std::abs(d)<=1152;
    }
};
struct Page {
    std::vector<Placement> objects;
    std::vector<Box> fixedPlatforms;
    bool aligned=false;
    Position origin{};
    // Same word offsets as the placement loader at 06017894.
    bool read(uint32_t base,uint32_t defs,int page){
        if(!objects.empty())return true;
        // The loader can express a stationary surface as a static model
        // on one page and a platform actor on another. Scripted and
        // moving actors must retain the game's own position and timing.
        fixedPlatforms.clear();
        uint32_t actor=base+2*ld16(base+page*6+2);
        for(int n=0;n<93 && actor<=0x060ffff4;++n,actor+=12){
            unsigned model=ld16(actor);
            if(model>=512)break;
            if(ld32(actor+8)!=0x18000000)continue;
            auto p=position(actor+2);
            Prop shape;
            shape.measure(defs+ld32(defs+16*model+8),{4*p.x,4*p.y,4*p.z});
            fixedPlatforms.push_back(shape.bounds);
        }
        uint32_t a=base+2*ld16(base+page*6);
        for(int n=0;n<=512 && a<=0x060ffff8;++n,a+=8){
            if(ld16(a)==0xffff)return !objects.empty();
            auto p=position(a);
            unsigned model=ld16(a+6)&0x7fff;
            if(model>=512 || n==512)break;
            objects.push_back({{4*p.x,4*p.y,4*p.z},model});
        }
        objects.clear();
        return false;
    }
    bool hasPlatform(uint32_t defs,const Placement& obj)const{
        if(fixedPlatforms.empty())return false;
        Prop shape;
        shape.measure(defs+ld32(defs+16*obj.model+8),obj.pos);
        const auto& b=shape.bounds;
        if(b.hi.x-b.lo.x<16 || b.hi.z-b.lo.z<16 || b.hi.y-b.lo.y>32)return false;
        // Model pivots can differ vertically. Match the entire footprint
        // and the elevation of the walking surface, never the pivot alone.
        for(const auto& t:fixedPlatforms)
            if(b.lo.x==t.lo.x && b.hi.x==t.hi.x && b.lo.z==t.lo.z &&
               b.hi.z==t.hi.z && b.hi.y==t.hi.y && t.hi.y-t.lo.y<=32)return true;
        return false;
    }
};

// Exit trigger cells need not coincide with the physical join. Confirm a
// common translation by counting identical models at identical positions.
// Cache the result per resident bank. Never search its geometry per frame.
struct Bank {
    int number=-1,count=0;
    uint32_t base=0,defs=0;
    Page pages[32];
    std::vector<Link> exits;
    int page(int id)const{return ld8(entry(id)+1);}
    void pair(uint32_t a,bool alongX){
        const int i=ld16(a),j=ld16(a+6);
        if(i>=int(rooms) || j>=int(rooms) || ld8(entry(i))!=number || ld8(entry(j))!=number ||
           !(ld8(a+5)&128) || ld8(a+5)!=ld8(a+11))return;
        const int u=page(i),v=page(j);
        if(u>=count || v>=count || u==v || !pages[u].read(base,defs,u) || !pages[v].read(base,defs,v))return;
        const auto& left=pages[u].objects;
        const auto& right=pages[v].objects;
        const int dx=16*(int(ld8(a+2))-ld8(a+8)),dy=8*(int(ld8(a+3))-ld8(a+9)),
                  dz=16*(int(ld8(a+4))-ld8(a+10));
        int votes[3][3]{};
        for(const auto& p:left)for(const auto& q:right){
            if(p.model!=q.model)continue;
            const int x=p.pos.x-q.pos.x-dx,y=p.pos.y-q.pos.y-dy,z=p.pos.z-q.pos.z-dz;
            const int d=alongX?x:z;
            if((alongX?z:x) || std::abs(d)>16 || std::abs(y)>8 || d%16 || y%8)continue;
            ++votes[1+d/16][1+y/8];
        }
        int best=0;
        Position offset{};
        for(int h:{0,-1,1})for(int vstep:{0,-1,1}){
            int n=votes[h+1][vstep+1];
            if(n>best){
                best=n;
                offset={dx+(alongX?16*h:0),dy+8*vstep,dz+(alongX?0:16*h)};
            }
        }
        if(best<7 || !(alongX?offset.x:offset.z))return;
        const int half=8*(ld8(a+5)&127);
        auto add=[&](int here,int there,unsigned end,Position d){
            exits.push_back({here,there,16*int(ld8(end+2))+(alongX?0:half),
                             16*int(ld8(end+4))+(alongX?half:0),d,alongX,{},{}});
            auto& link=exits.back();
            const Page& local=pages[page(here)];
            const Page& other=pages[page(there)];
            const unsigned localStart=base+2*ld16(base+6*page(here));
            const unsigned otherStart=base+2*ld16(base+6*page(there));
            std::array<bool,512> common{};
            for(size_t n=0;n<local.objects.size();++n){
                const auto& obj=local.objects[n];
                link.identity[n]=localStart+8*n;
                const auto remote=obj.translated({-d.x,-d.y,-d.z});
                auto it=std::find(other.objects.begin(),other.objects.end(),remote);
                if(it!=other.objects.end())
                    link.identity[n]=std::min(link.identity[n],otherStart+8u*unsigned(it-other.objects.begin()));
                if(link.lateral(obj.pos)>400)continue;
                if(it!=other.objects.end())common[it-other.objects.begin()]=true;
                else if(link.farSide(obj.pos) && !other.hasPlatform(defs,remote))link.replaced[n]=true;
            }
            for(unsigned n=0;n<other.objects.size();++n){
                if(common[n])continue;
                const auto obj=other.objects[n].translated(d);
                if(link.farSide(obj.pos) && !local.hasPlatform(defs,obj))link.extra.push_back(n);
            }
        };
        add(i,j,a,offset);
        add(j,i,a+6,{-offset.x,-offset.y,-offset.z});
    }
    void alignWater(int seed){
        if(pages[seed].aligned)return;
        pages[seed].aligned=true;
        for(int n=0;n<count;++n){
            bool changed=false;
            for(const auto& link:exits){
                const Page& p=pages[page(link.here)];
                Page& q=pages[page(link.there)];
                if(!p.aligned || q.aligned || !water_surface(link.there))continue;
                q.origin={p.origin.x+link.shift.x,p.origin.y+link.shift.y,p.origin.z+link.shift.z};
                q.aligned=true;changed=true;
            }
            if(!changed)break;
        }
    }
    void read(int id,uint32_t start,uint32_t models,int size){
        *this=Bank{};
        number=ld8(entry(id));base=start;defs=models;count=size;
        for(uint32_t a=0x06021ca8;a<0x0602298c;a+=12)pair(a,false);
        for(uint32_t a=0x0602298e;a<0x0602364e;a+=12)pair(a,true);
        // Anchor swamp routes to their deep-water page. For other
        // connected bodies use the first entry in disc order, so both
        // travel directions and direct restores choose the same origin.
        for(const auto& link:exits)
            if(ld8(entry(link.here)+2)==0x32 && water_surface(link.here))alignWater(page(link.here));
        for(const auto& link:exits)
            if(water_surface(link.here) && water_surface(link.there))alignWater(page(link.here));
    }
};
static Bank bank;

static void add_model(uint32_t defs,uint32_t identity,const Placement& obj){
    uint32_t a=defs+obj.model*16;
    uint32_t vertices=defs+2*ld16(a),axis=defs+ld32(a+8),faces=defs+2*ld16(a+4);
    if(axis<defs)return;
    pending.previewModels.push_back({obj.model,obj.pos});
    for(bool second:{false,true})project_model(identity,obj.pos,vertices,axis,faces,second);
}

// Preview a flying companion from a neighbouring placement. Its actor slot
// and palette slot can still belong to the previous room. Use the resident
// flight animation and the second colour table in the private GPU snapshot.
static void flyer(uint32_t identity,Position pos){
    constexpr uint32_t actor=0x060df100;
    const unsigned bounds=ld32(actor+28);
    if(ld32(actor+96)!=0x06030008 || ld16(actor+36)!=0xf204 ||
       bounds<0x06030000 || bounds>=0x06031000)return;
    const unsigned size=ld16(actor+32),src=ld16(actor+34)*8;
    if(!size || size>0x0840 || src<0x48000 || src+(size>>8)*4*(size&255)>0x58000)return;
    for(unsigned i=0;i<1024;++i){
        if(pending.depth[i] && ld16(0x060e9700+32*i+6)==0xf208)return;
    }
    int delta[3]={pos.x-int16_t(ld16(0x060de038)),pos.y-int16_t(ld16(0x060de03a)),
                  pos.z-int16_t(ld16(0x060de03c))};
    for(bool shadow:{true,false}){
        int64_t v[3]{};
        for(int i=0;i<3;++i)for(int j=0;j<3;++j){
            int64_t d=delta[i]-(i==1 && shadow?64:0);
            v[j]+=(i==1 && j==2?-d:d)*int32_t(ld32(0x060de014+12*i+4*j));
        }
        int z=int32_t(v[2])>>16;
        if(z<32 || z>3071)continue;
        int64_t scale=ld32(0x06014514+4*z);
        int x=int((int32_t(v[0])*scale)>>32),y=-int((int32_t(v[1])*scale)>>32);
        if(std::abs(x)>328 || std::abs(y)>224)continue;
        auto extent=[&](int n){
            constexpr int ellipse[]={-14,15,-5,6};
            int d=shadow?ellipse[n]:int16_t(ld16(bounds+2*n));
            if(!shadow && n<2 && !(ld8(0x060fdd6e)&1))d=-d;
            return int(d*scale>>16);
        };
        gpu::Quad q{};
        int l=x+extent(0),r=x+extent(1),t=y+extent(2),b=y+extent(3);
        q.p[0]={l,t};q.p[1]={r,t};q.p[2]={r,b};q.p[3]={l,b};
        q.ctrl=0x1001|gpu::projected;
        q.limitX=q.right=351;q.limitY=q.bottom=239;
        q.mode=shadow?11:8;q.color=shadow?0xf400:0xf208;
        q.src=shadow?0x58000:src;
        q.w=shadow?40:(size>>8)*8;q.h=shadow?16:size&255;
        pending.sides.push_back({{z,0},q,{key(identity,shadow?0:1),{x-l,y-t},shadow?0:bounds,!shadow}});
        if(!shadow)pending.companionPalette=true;
    }
}

// Platform actors are allocated after the three player/companion slots.
// Keep the last observed pose by placement address, never by the recycled
// actor slot. The next frame can then show a platform leaving the screen
// even if its map has already been unloaded.
static void platforms(uint32_t base,uint32_t defs,int page,const Link& seam,bool active){
    uint32_t a=base+2*ld16(base+6*page+2);
    for(unsigned n=0;n<93 && a<=0x060ffff4;++n,a+=12){
        unsigned model=ld16(a);
        if(model>=512)return;
        auto p=position(a+2);
        Position spawn{4*p.x,4*p.y,4*p.z};
        if(ld8(a+8)==0x18 && (ld8(a+10)&0xfc)==0x20){
            if(active){
                uint32_t actor=0x060df200+256*n;
                if(ld16(actor+6)==model && ld32(actor+16)==defs+2*ld16(defs+16*model))
                    pending.platforms.push_back({a,position(actor)});
                continue;
            }
            // The game restarts the path on re-entry. Let the preview
            // settle back to that point, bounded to four units per field.
            auto pos=spawn;
            if(ready.crossing)for(auto& previous:ready.platforms)if(previous.placement==a){
                int step=4*std::clamp<int>(ready.period,1,2);
                auto settle=[step](int v,int target){return v+std::clamp(target-v,-step,step);};
                pos.x=settle(previous.pos.x,spawn.x);
                pos.z=settle(previous.pos.z,spawn.z);
                break;
            }
            pending.platforms.push_back({a,pos});
            pos.x+=seam.shift.x;pos.y+=seam.shift.y;pos.z+=seam.shift.z;
            // A moving platform can travel outside the approach while it
            // is still visible. Keep the route's starting point eligible
            // too, then let projection cull the actual faces.
            auto nearApproach=[&](Position p){
                return std::abs(seam.depth(p))<=1152 && seam.lateral(p)<=576;
            };
            if(nearApproach(pos) || nearApproach({spawn.x+seam.shift.x,spawn.y+seam.shift.y,spawn.z+seam.shift.z}))
                add_model(defs,a,{pos,model});
        }else if(!active && ld16(a+8)==0x5000 && ld16(a+10)==0x0140 && model==0xca){
            Position pos{spawn.x+seam.shift.x,spawn.y+seam.shift.y,spawn.z+seam.shift.z};
            if(seam.farSide(pos))flyer(a,pos);
        }
    }
}

static void extend(bool preview){
    const int id=ld16(0x060fdd3e);
    const uint32_t base=ld32(0x060fe1dc),defs=ld32(0x060fe1e0);
    if(id>=int(rooms) || base<0x06000000 || base>0x060dffff || defs<base || defs>0x060fe000)return;
    const int count=ld16(base)/3;
    if(count<2 || count>32 || ld16(base)!=3u*count)return;
    if(bank.number!=ld8(entry(id)) || bank.base!=base || bank.defs!=defs || bank.count!=count)
        bank.read(id,base,defs,count);
    const int page=bank.page(id);
    if(page>=count || bank.pages[page].objects.size()<3)return;
    const auto& active=bank.pages[page];
    if(active.aligned)pending.water=Water::Native;
    const auto& local=active.objects;
    // A new location ID sometimes appears a field before its placement list.
    for(int i=0;i<3;++i){
        const auto p=position(0x060e4f00+32*i),ref=local[i].pos;
        if(p.x!=ref.x || p.y!=ref.y || p.z!=ref.z)return;
    }
    if(continuousWater && active.aligned){
        pending.water=(ld8(entry(id)+2)&0xef)==0x22 ? Water::Swamp : Water::Aligned;
        pending.origin={active.origin.x,active.origin.y,active.origin.z};
    }
    if(!preview)return;
    const auto player=position(0x060def00);
    const Link* closest=nullptr;
    int best=0;
    for(const auto& link:bank.exits)if(link.here==id){
        int d=std::abs(link.depth(player)),lateral=link.lateral(player);
        if(d>576 || lateral>240)continue;
        const int distance=d*d+lateral*lateral;
        if(!closest || distance<best){best=distance;closest=&link;}
    }
    if(!closest)return;
    const auto& seam=*closest;
    const int next=bank.page(seam.there);
    const auto& other=bank.pages[next].objects;
    const size_t start=pending.sides.size();
    for(unsigned i:seam.extra)
        add_model(defs,base+2*ld16(base+6*next)+8*i,other[i].translated(seam.shift));
    platforms(base,defs,page,seam,true);
    platforms(base,defs,next,seam,false);
    if(pending.sides.size()>=1024){
        pending.sides.resize(start);
        pending.companionPalette=false;
        return;
    }
    // A page change removes commands inside the original viewport too.
    // Ordinary off-screen faces keep their centre exclusion in the shader.
    for(size_t i=start;i<pending.sides.size();++i)pending.sides[i].quad.ctrl&=~gpu::extraFace;
    pending.crossing=true;
    pending.shift={seam.shift.x,seam.shift.y,seam.shift.z};
    pending.placements=seam.identity;
    pending.neighbour=seam.there;
    pending.replaced=seam.replaced;
}
}
