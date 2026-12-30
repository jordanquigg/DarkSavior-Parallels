// Run entries that static discovery has not reached yet. Calls return to the
// native dispatcher. Never execute host code taken from the image.
#include "resume.h"
#include <cstdio>
#include <cstdlib>

static void op(SH2Context& c, uint32_t pc) {
    const uint32_t word = ld16(pc);
#include "operations.inc"
    std::fprintf(stderr, "Unsupported SH-2 instruction %04X at %08X, pr %08X\n", word, pc, c.pr);
    std::_Exit(1);
}

void ds_fallback(SH2Context& c, uint32_t pc) {
    const uint32_t entry=pc;
    bool joining=resume::pending(c);
    if (joining) {
        auto s=resume::take(c,0,entry);
        pc=s.pc & ~1u;
        if (s.pc&1) {
            resume::Active frame(c,s);
            resume::before_call(c,joining);
            if (resume::pending(c)) resume::enter(c);
            else sh2_call(c,s.target);
            SH2_RET(c,pc);
        } else {
            resume::point(c,s,joining);
            if (s.target) return sh2_call(c,pc);
        }
    }
    for (;;) {
        if ((pc & 1) || !(SH2_IS_WRAM_H(pc) || SH2_IS_WRAM_L(pc))) {
            std::fprintf(stderr, "Invalid fallback PC %08X, pr %08X\n", pc, c.pr);
            std::_Exit(1);
        }
        const uint32_t w = ld16(pc), mode = w & 0xf0ff;
        const uint32_t next = pc + 4, reg = c.r[(w >> 8) & 15];
        uint32_t dest;
        bool link = false;
        if (w == 0x000b || w == 0x002b) {
            dest = c.pr;
            if (w == 0x002b) {
                dest = ld32(c.r[15]);
                sh2_set_sr(c, ld32(c.r[15] + 4) & 0x3f3u);
                c.r[15] += 8;
            }
            op(c, pc + 2);
            c.pc = dest;
            return;
        } else if ((w & 0xf900) == 0x8900) { // bt, bf, bt/s, bf/s
            bool taken = bool(c.t) != bool(w & 0x200);
            if (w & 0x400) op(c, pc + 2);
            dest = taken ? next + int8_t(w) * 2 : pc + ((w & 0x400) ? 4 : 2);
            if (dest <= pc) resume::point(c,{0,entry,dest,0},joining);
            pc = dest;
            continue;
        } else if ((w & 0xe000) == 0xa000) {
            dest = next + (int((w & 0xfff) ^ 2048) - 2048) * 2;
            link = w & 0x1000;
        } else if (mode == 0x400b || mode == 0x402b || mode == 0x0003 || mode == 0x0023) {
            dest = (w & 0x4000) ? reg : next + reg;
            link = !(w & 0x20);
        } else {
            if (mode==0x400e || mode==0x4007) {
                // Both forms of LDC to SR can deliver an interrupt after
                // the register load, before the following instruction.
                resume::Active here(c,{0,entry,pc+2,0});
                op(c,pc);
            } else if (w==0x001b) {
                // No translated module sleeps. An unknown sleeping routine
                // has a pending wait which must never be saved as a return.
                resume::Active unsupported(c,{0,0,~0u,0});
                op(c,pc);
            } else op(c, pc);
            pc += 2;
            continue;
        }
        if (link) c.pr = next;
        op(c, pc + 2);
        if (link) {
            resume::Active frame(c,{0,entry,next|1u,dest});
            SH2_POLL(c);
            sh2_call(c, dest);
            SH2_RET(c, next);
            pc = next;
        } else {
            const bool jump=sh2_lookup(dest) || !(SH2_IS_WRAM_H(dest) || SH2_IS_WRAM_L(dest));
            if (dest<=pc) resume::point(c,{0,entry,dest,uint32_t(jump)},joining);
            if (jump) return sh2_call(c,dest);
            pc = dest;
        }
    }
}
