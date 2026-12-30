#include "snapshot.h"
#include "checkpoint.h"
#include "saturn.h"
#include <algorithm>
#include <cstdlib>

void ds_fallback(SH2Context&,uint32_t);
namespace resume {
static std::vector<Site> saved[2];

[[noreturn]] void invalid() {
    std::fprintf(stderr,"Invalid CPU continuation in save state\n");
    if (checkpoint::loading && g_cpu==&g_master) throw checkpoint::InvalidContinuation{};
    std::fflush(stderr);
    std::_Exit(3);
}

Site take(SH2Context& c,uint32_t module,uint32_t entry) {
    auto& cursor=next[c.cpu];
    if (!cursor || cursor->module!=module || cursor->entry!=entry) invalid();
    Site s=*cursor++;
    auto& chain=saved[c.cpu];
    if (cursor==chain.data()+chain.size()) cursor=nullptr;
    return s;
}

// Never branch to a native address from disk. Each PC is dispatched by a
// generated switch after resolving the owning overlay and translated entry.
static SH2Func resolve(const Site& s) {
    for (int i=0;i<g_sh2_nmodules;++i) {
        const SH2Module& m=*g_sh2_modules[i];
        if (m.crc!=s.module) continue;
        auto end=m.funcs+m.nfuncs;
        auto f=std::lower_bound(m.funcs,end,s.entry,[](auto& e,uint32_t a){return e.addr<a;});
        if (f!=end && f->addr==s.entry) return f->fn;
    }
    return nullptr;
}
void enter(SH2Context& c) {
    auto site=next[c.cpu];
    if (!site || !site->entry) invalid();
    if (!site->module) return ds_fallback(c,site->entry);
    auto fn=resolve(*site);
    if (!fn) invalid();
    fn(c);
}
} // namespace resume

// On a slave hand-off the bus has already charged this FTCSR access to
// the instruction budget. Continue the pending read at the chip itself.
uint32_t resume::finish_wait(SH2Context& c) {
    if (c.cpu!=1 || pending(c)) invalid();
    return onchip_read(c,0xFFFFFE11u,1);
}

void snapshot::cpu_stack(Archive& a,int cpu) {
    using namespace resume;
    std::vector<Site> frames;
    if (!a.reading) {
        for (auto p=top[cpu];p;p=p->parent) frames.push_back(p->site);
        std::reverse(frames.begin(),frames.end());
        // A restored, idle slave might not have been signalled yet.
        if (next[cpu]) {
            require(cpu==1 && frames.empty());
            frames=saved[cpu];
        }
    }
    a.array(frames,512);
    require(!frames.empty());
    for (auto& s:frames) {
        if (s.module) require(resolve(s)!=nullptr);
        else if (s.entry) require((SH2_IS_WRAM_H(s.entry)||SH2_IS_WRAM_L(s.entry)) && !(s.entry&1));
        else require(cpu==0 && s.pc<16);
    }
    if (a.reading) {
        saved[cpu]=std::move(frames);
        next[cpu]=saved[cpu].data();
    }
}
