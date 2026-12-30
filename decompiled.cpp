// Dark Savior (USA), PROGRAM.002, 0601B870. Stream expansion used by the
// initial graphics load and by 06011584. R1 and R2 are the two cursors, R3
// returns bytes produced. The routine can write directly into video RAM, so
// it uses the bus helpers. Polls preserve the translated routine's timing.
#include "resume.h"
namespace p_p002 { extern const SH2Module module; }

void ds_expand(SH2Context& cpu) {
    auto& source = cpu.r[1];
    auto& destination = cpu.r[2];
    auto& remaining = cpu.r[3];
    auto& flags = cpu.r[4];
    auto& low = cpu.r[5];
    auto& distance = cpu.r[7];
    auto& copy = cpu.r[8];
    auto signed_byte = [](uint32_t value) { return uint32_t(int8_t(value)); };
    const uint32_t module=p_p002::module.crc, entry=0x0601B870;
    bool joining=resume::pending(cpu);
    bool literal;
    unsigned length;
    if (joining) {
        switch (resume::take(cpu,module,entry).pc) {
        case 1: goto copy_literal;
        case 2: goto copy_end;
        case 3: goto next_flags;
        default: resume::invalid();
        }
    }

    cpu.r[10] = destination;
    cpu.r[9] = 0x0601B924;  // address of the original length table
    cpu.r[6] = 15;
    for (;;) {
        flags = signed_byte(ld8(source++));
        for (remaining = 8; remaining; --remaining) {
            literal = flags & 1;
            flags >>= 1;
            low = signed_byte(ld8(source++));
            if (literal) {
                cpu.t = 1;
                if (remaining != 8) {
                copy_literal:
                    resume::point(cpu,{module,entry,1,0},joining);
                }
                st8(destination++, low);
                continue;
            }

            // Copy token: low 8 distance bits, high 4 distance bits, 4 length bits.
            low &= 0xff;
            cpu.r[0] = signed_byte(ld8(source++));
            distance = ((cpu.r[0] & 0xf0) << 4) | low;
            cpu.t = distance == 0;
            if (!distance) {
                remaining = destination - cpu.r[10];
                cpu.pc = cpu.pr;
                return;
            }

            // Copies overlap. Recently emitted bytes may be read again.
            length = 3 + (cpu.r[0] & 15);
            copy = destination - distance;
            while (length--) {
                cpu.r[0] = signed_byte(ld8(copy++));
                st8(destination++, cpu.r[0]);
            }
        copy_end:
            resume::point(cpu,{module,entry,2,0},joining);
        }
        cpu.t = 1;
    next_flags:
        resume::point(cpu,{module,entry,3,0},joining);
    }
}

namespace p_p002 {
void expand_assets(SH2Context& c) { ds_expand(c); }
}
