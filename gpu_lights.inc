// Built once from the player's own scene banks. Model numbers are local
// to a bank, so resolve them only against the matching live model table.
namespace lighting {
struct Style { float radius,r,g,b,glow; };
struct Emitter { int16_t x,y,z; uint8_t style; int8_t dx,dz; };
struct Bank { uint32_t defs; uint16_t first,count; };
#include "build/generated/fixtures.inc"
}

// US map directory and scenery placements, sampled at the same DMA as
// the camera. Use the fixture's model origin even if its face is offscreen.
static void capture_lights(Table& table){
    const unsigned id=table.location>>16;
    if(id>=crossing::rooms)return;
    const auto entry=crossing::entry(id);
    const auto bank=ld8(entry),page=ld8(entry+1),background=ld8(entry+2);
    // Outdoor water, sky and open streets. Ordinary backdrops and
    // interiors stay in focus. Unrecognised types default to sharp.
    table.outdoors=table.exploring && (crossing::water_surface(id) ||
        background==0x15 || (bank==3 && background==5));
    if(bank>=std::size(lighting::banks))return;
    const auto& info=lighting::banks[bank];
    if(!info.count)return;
    const uint32_t base=ld32(0x060fe1dc),defs=ld32(0x060fe1e0);
    if(base<0x06000000 || base>0x060dffff || defs<base || defs>0x060fe000 ||
       defs-base!=info.defs-4 || page>=32 || 3*page>=ld16(base))return;

    auto lit=[&](unsigned model){
        unsigned i=info.first+model;
        return model<info.count && lighting::offsets[i]!=lighting::offsets[i+1];
    };
    auto emit=[&](unsigned model,Position pos){
        const unsigned index=info.first+model;
        for(unsigned i=lighting::offsets[index];i<lighting::offsets[index+1];++i){
            const auto& a=lighting::emitters[i];
            const auto& s=lighting::styles[a.style];
            const int x=pos.x+a.x,y=pos.y+a.y,z=pos.z+a.z;
            // Duplicated faces and shared placements must not brighten a seam.
            if(std::any_of(table.lights.begin(),table.lights.end(),[&](const Fixture& l){
                return l.x==x && l.y==y && l.z==z;
            }))continue;
            table.lights.push_back({x,y,z,s.radius,s.r,s.g,s.b,s.glow,a.dx,a.dz});
        }
    };
    // A room ID can change one field before the objects. Validate each
    // live instance against the expected face or vertex list.
    uint32_t record=base+2*ld16(base+6*page);
    for(unsigned i=0;i<512 && record<=0x060ffff8;++i,record+=8){
        if(ld16(record)==65535)break;
        if(table.crossing && table.replaced[i])continue;
        const unsigned model=ld16(record+6)&0x7fff;
        if(!lit(model))continue;
        const auto object=0x060e4f00+32*i;
        if(ld32(object+28)==defs+2*ld16(defs+16*model+4))emit(model,position(object));
    }
    record=base+2*ld16(base+6*page+2);
    for(unsigned i=0;i<93 && record<=0x060ffff4;++i,record+=12){
        const unsigned model=ld16(record);
        if(model>=512)break;
        if(ld8(record+8)!=0x18 || !lit(model))continue;
        const auto actor=0x060df200+256*i;
        if(ld16(actor+6)==model && ld32(actor+16)==defs+2*ld16(defs+16*model))
            emit(model,position(actor));
    }
    if(table.crossing)for(const auto& p:table.previewModels)
        if(lit(p.model))emit(p.model,p.pos);
}
