// Dark Savior loads several resident tables and calls entries well past the
// start of a file. Some programs write their parameters into the header.
// Compare code after mutable fields before enabling an in-memory translation.
#include "saturn.h"
#include <cstring>
#include <set>

void ds_fallback(SH2Context&, uint32_t);

struct Probe {
    const char* name;
    uint32_t offset, crc;
};

static constexpr Probe programs[] = {
#include "probes.inc"
};

const SH2Module* ds_find(uint32_t address, bool at_base) {
    for (const auto& probe : programs) {
        const SH2Module* mod = sh2_module(probe.name);
        if (!mod || address - mod->base >= mod->size) continue;
        if (at_base && address != mod->base) continue;
        uint8_t data[256];
        if (!sh2_mem_read(mod->base + probe.offset, data, sizeof data)) continue;
        if (sh2_crc32(data, sizeof data) != probe.crc) continue;
        return mod;
    }
    return nullptr;
}

bool ds_bind(SH2Context& c, uint32_t address) {
    const auto* mod = ds_find(address, false);
    if (mod) sh2_activate(mod);
    if (auto target = sh2_lookup(address)) {
        if (mod) sat_note("bound %s at %08X via %08X", mod->name, mod->base, address);
        target(c);
        return true;
    }
    static std::set<std::pair<const SH2Module*, uint32_t>> logged;
    if (logged.emplace(mod, address).second)
        sat_note("fallback %s:%08X pr %08X", mod ? mod->name : "RAM", address, c.pr);
    ds_fallback(c, address);
    return true;
}
