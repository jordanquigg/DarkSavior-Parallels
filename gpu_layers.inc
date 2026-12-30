#include <cmath>
// Included inside the VDP2 compositor. Capture the background planes once
// at Saturn resolution. A sprite competes with them at each GPU sample.
// Register changes within a field can select different priorities per line.
// Keep the panel underneath each recognised letter available even with the
// option off, so a paused F1 preview can switch both ways without a game tick.
static void dialogue_pixel(int x,int y,int top,const Pix& t,const Pix& u,bool add,bool enhanced){
    auto& page=dialogue::page;
    int tx=x-page.left,ty=y-page.top;
    auto index=page.ink(tx,ty);
    if(!index)return;
    if(top!=L_NBG0 || t.direct || t.dcc!=index || t.prio!=7 || t.cc || t.ratio!=8 || add){
        page.mismatch[ty]=true;
        return;
    }
    // The US panel blends black with 8/32 of the layer behind it.
    uint32_t rgb=(u.rgb&0xfcfcfcu)>>2;
    page.backing[ty][tx]=t.offset?apply_offset(rgb,t.offset_b):rgb;
    if(enhanced)gpu::layers.at(x,y).flags|=64;
}

static void gpu_line(int y) {
    using namespace gpu;
    auto& s=layers.row[y];
    s.control=reg(0xe0);
    const SpriteType& t=kTypes[s.control&15];
    s.mask=t.dc_mask;
    s.types=t.pr_shift|(t.pr_mask<<8)|(t.cc_shift<<16)|(t.cc_mask<<24);
    s.priority=s.ratio0=s.ratio1=0;
    for(int i=0;i<8;i++) {
        s.priority|=((reg(0xf0+i/2*2)>>((i&1)*8))&7u)<<(i*4);
        unsigned ratio=(reg(0x100+i/2*2)>>((i&1)*8))&31u;
        (i<4?s.ratio0:s.ratio1)|=ratio<<((i&3)*8);
    }
    s.cramBase=(reg(0xe6)>>4&7u)<<8;
    s.cc=((reg(0xec)>>6)&1) | ((reg(0x110)>>6&1)<<1) |
         ((reg(0x112)>>6&1)<<2) | ((reg(0xec)>>8&1)<<3);
    for(int i=0;i<6;i++) s.offset[i]=int32_t(uint32_t(reg(0x114+i*2))<<23)>>23;
    if(!y) for(unsigned i=0;i<2048;i++){
        bool msb;
        unsigned col=cram(i,&msb);
        layers.palette[i]=col|(unsigned(msb)<<24);
    }
}

// P002 stages the next rotation table and scanline coefficients in high
// work RAM before flipping the 3D buffer. Read them only for a matched pose.
static bool gpu_plane_pose(const uint8_t* table,const uint8_t* lines,gpu::PlanePose& pose){
    auto word=[](const uint8_t* p){return uint32_t(p[0])<<8 | p[1];};
    auto fixed=[&](int offset){
        const auto* p=table+offset;
        return int32_t(word(p)<<16 | word(p+2))/65536.f;
    };
    if(fixed(0)!=-176 || fixed(4)!=-120 || fixed(8)!=0 || fixed(12)!=0 ||
       fixed(16)!=1 || fixed(20)!=1 || fixed(24)!=0 ||
       fixed(0x34)!=0 || fixed(0x3c)!=0 || word(table+0x38)!=word(table+0x40))return false;
    const float focal=float(word(table+0x38));
    if(focal<1 || focal>4096)return false;
    // These coefficients are the reciprocal depth of a flat surface.
    // Above the horizon the coefficient selects the second rotation
    // table. In that case fit the divisor from the lower half alone.
    auto divisor=[&](int y){
        const auto* p=lines+4*y;
        const auto k=uint32_t(p[1])<<16 | word(p+2);
        return (p[0]&128) || !k || (k&0x800000) ? 0.f : 65536.f/k;
    };
    const float first=divisor(0),last=divisor(239);
    pose.slope=(last-first)/239;
    pose.centre=first+120*pose.slope;
    if(first<=31*pose.slope){
        pose.centre=divisor(120);
        pose.slope=(last-pose.centre)/119;
        if(pose.centre<=0 || pose.slope<=0 ||
           std::abs(divisor(180)-(pose.centre+60*pose.slope))>.001f)return false;
    }else if(std::abs(divisor(120)-pose.centre)>.001f)return false;
    if(last<=0 || last<=-31*pose.slope)return false;
    for(int i=0;i<3;++i){
        pose.u[i]=fixed(0x1c+4*i);
        pose.v[i]=fixed(0x28+4*i);
    }
    pose.u[2]*=-focal;
    pose.v[2]*=-focal;
    pose.u[3]=fixed(0x44);
    pose.v[3]=fixed(0x48);
    return true;
}

// The supported planes use 8-bit, 8x8 cells with one-word pattern names and
// no flips. Decode a tile at a time to avoid a map lookup per texel.
static bool gpu_plane_map(const RotParam& p,uint32_t* rgb,unsigned width,unsigned height,unsigned top=0,unsigned left=0){
    const auto& s=p.chr;
    if(s.bitmap || s.colors!=1 || s.cell2x2 || !s.word1 || !s.cnsm || (s.supp&0x1c))return false;
    uint32_t colours[256];
    const unsigned page=p.plane[0]+2*((top/8)*64+left/8);
    const unsigned palette=vw(page)&0x7000;
    for(unsigned i=0;i<256;++i)colours[i]=cram(s.caos+(palette>>4)+i,nullptr);
    for(unsigned y=0;y<height;y+=8)for(unsigned x=0;x<width;x+=8){
        const unsigned tile=vw(page+2*((y/8)*64+x/8));
        if((tile&0x7000)!=palette)return false;
        unsigned address=(tile&0xfff)*32;
        for(unsigned row=0;row<8;++row){
            auto* target=rgb+(y+row)*width+x;
            for(unsigned i=0;i<8;++i){
                const unsigned index=vb(address++);
                if(!index && !s.opaque)return false;
                target[i]=colours[index];
            }
        }
    }
    return true;
}

static unsigned gpu_rotation_plane(const Rbg& r){
    using namespace gpu;
    const auto& scene=*layers.scene;
    auto& w=layers.plane;
    w.continuous=false;
    // Continuous water owns the linked surfaces. Other repeating
    // backgrounds can be enabled or disabled independently.
    if(scene.water==Water::Native)return 0;
    const bool aligned=scene.water!=Water::Local;
    const auto& p=r.par[0];
    // Entering a scripted camera on the same map can leave the plane and
    // its projection unchanged. Validate those directly in either mode.
    if(!r.on || r.mode!=2 || !p.coef || p.coef1w ||
       p.coef_mode || p.dkax || p.dkast!=1024 || (p.over!=0 && p.over!=2) ||
       p.chr.plane_w!=1 || p.chr.plane_h!=1 ||
       p.plane[0]<0x40000 || p.plane[0]>0x46000)return 0;
    for(auto page:p.plane)if(page!=p.plane[0])return 0;
    // Check the actual 64 by 64 tile page, including the palette bits,
    // on both axes. Alternate story routes reuse planes with different
    // room numbers, and the game switches the tile page during animation.
    auto repeats=[&](unsigned tiles,unsigned skip=0){
        const auto* grid=g_vdp2_vram+p.plane[0];
        if(std::memcmp(grid,grid+128*tiles,128*(64-tiles)))return false;
        grid+=2*skip;
        for(unsigned y=0;y<tiles;++y,grid+=128)
            if(std::memcmp(grid,grid+2*tiles,128-2*(tiles+skip)))return false;
        return true;
    };
    // The mine's clipped lava pages repeat every five cells. The last
    // cell of a partial repeat spills into column zero on the next row.
    // Read the second complete repeat at the same phase, avoiding that
    // column and the seam where the 512-pixel page restarts.
    const bool clipped=p.over==2;
    unsigned side=0;
    if(clipped){
        if(!repeats(5,1) || repeats(1,1))return 0;
        side=40;
    }else if(repeats(16))side=128;
    else if(repeats(32))side=256;
    if(!side || (aligned && side!=128))return 0;
    const unsigned address=(((reg(0xbc)&7u)<<16 | reg(0xbe))*2u)&0x7ff7c;
    const unsigned coeff=coef_addr(r,p,p.ka0)*2;
    if(r.crkte || address+0x60>sizeof g_vdp2_vram || coeff+960>sizeof g_vdp2_vram ||
       !gpu_plane_pose(g_vdp2_vram+address,g_vdp2_vram+coeff,w.pose))return 0;
    PlanePose next{};
    bool advance=layers.next && gpu_plane_pose(g_wram_h+0xde060,g_wram_h+0xfd500,next);
    if(aligned){
        // During a handoff P002 can leave the staged rotation table one
        // pose behind the completed geometry. Swamp water has no scroll
        // of its own. For pure translation, use the two captured eyes and
        // let align() below apply each map's origin and camera height.
        if(scene.water==Water::Swamp && layers.next && layers.next->water==Water::Swamp &&
           scene.basis==layers.next->basis && scene.focal==layers.next->focal){
            next=w.pose;
            next.u[3]+=(layers.next->eye[0]-scene.eye[0])*.5f;
            next.v[3]+=(layers.next->eye[2]-scene.eye[2])*.5f;
            advance=true;
        }
        // One water texel spans two world units. Add the map shift to
        // the live plane, keeping the ship's own animated displacement.
        // The hardware can change the local waterline one draw before
        // the map changes. Reconstruct camera height from this draw's
        // eye in common coordinates to avoid a two-field depth jump.
        auto align=[&](PlanePose& p,const Scene& frame){
            const float cosPitch2=1.f-p.u[1]*p.u[1]-p.v[1]*p.v[1];
            if(cosPitch2<=0 || p.slope<=0)return false;
            const float distance=2.f*std::sqrt(cosPitch2)/p.slope;
            const float height=frame.eye[1]+frame.origin[1]-(frame.water==Water::Swamp?128.f:0.f)-frame.correction;
            if(height<32 || height>4096)return false;
            p.slope*=distance/height;
            p.centre*=distance/height;
            p.u[3]+=frame.origin[0]*.5f;
            p.v[3]+=frame.origin[2]*.5f;
            return true;
        };
        if(!align(w.pose,scene))return 0;
        advance=advance && (layers.next->water==Water::Aligned || layers.next->water==Water::Swamp) &&
                align(next,*layers.next);
        w.continuous=true;
    }
    advance=advance && std::abs(next.u[3]-w.pose.u[3])<=96 && std::abs(next.v[3]-w.pose.v[3])<=96;
    w.half=w.pose;
    if(advance){
        for(int i=0;i<4;++i){
            w.half.u[i]=layers.between(w.pose.u[i],next.u[i]);
            w.half.v[i]=layers.between(w.pose.v[i],next.v[i]);
        }
        w.half.centre=layers.between(w.pose.centre,next.centre);
        w.half.slope=layers.between(w.pose.slope,next.slope);
    }
    // At the tower the camera can pitch up until table B's cloud strip
    // appears. Its lower edge (map row 256) follows A's horizon. Include
    // the extra 30 lines revealed by the widest camera distance.
    w.hasSky=w.pose.centre<=151*w.pose.slope || w.half.centre<=151*w.half.slope;
    if(w.hasSky){
        const auto& sky=r.par[1];
        if(side!=256 || w.pose.slope<=0 || w.half.slope<=0 ||
           !sky.coef || sky.coef1w || sky.coef_mode || sky.dkax ||
           sky.plane[0]!=0x50000 || sky.m[0]!=1024 || sky.m[4]!=1024 ||
           coef_read(r,sky,coef_addr(r,sky,sky.ka0))!=65536 ||
           !gpu_plane_map(sky,w.sky,RotationPlane::skyWidth,RotationPlane::skyHeight,128))return 0;
        w.pose.skyY=256+w.pose.centre/w.pose.slope;
        w.half.skyY=256+w.half.centre/w.half.slope;
        if(std::abs(w.pose.skyY-sky.my/1024.f)>1 || std::min(w.pose.skyY,w.half.skyY)<279)return 0;
        w.pose.skyX=w.half.skyX=sky.mx/1024.f;
        // P002 stages B independently of the perspective matrix.
        const uint8_t* b=g_wram_h+0xfe244;
        const float nextX=int16_t(uint16_t(b[0x44])<<8 | b[0x45]);
        if(advance && std::abs(nextX-w.pose.skyX)<=32)
            w.half.skyX=layers.between(w.pose.skyX,nextX);
    }
    // A full, opaque repeat can continue beyond the finite page into
    // empty backdrop. Respect layer windows, priority effects and fades.
    w.extend=clipped && r.prio && !(wctl_of(L_RBG0)&0x8f) && !(reg(0xea)&0x300) &&
             !(reg(0xac)&0x8000) && r.offset==bool(reg(0x110)&32) &&
             (!r.offset || r.offset_b==bool(reg(0x112)&32));
    // Only the projection advances at the half step. Keep this field's
    // animation cel, colours, priority and compositing controls.
    return gpu_plane_map(p,w.rgb,side,side,0,clipped?side:0)?side:0;
}

static void gpu_background(int x,int y,const Pix& first,const Pix& second,bool hidden,
                           bool frontRotation,bool backRotation){
    gpu::layers.at(x,y)={
        first.rgb|(first.prio<<24),second.rgb|(second.prio<<24),
        unsigned(first.cc)|(unsigned(first.offset)<<1)|(unsigned(first.offset_b)<<2)|
        (unsigned(hidden)<<3)|(unsigned(frontRotation)<<4)|(unsigned(backRotation)<<5)|
        (unsigned(first.ratio)<<8)
    };
}
