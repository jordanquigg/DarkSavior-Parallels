"""Game-specific module layout and discovery for Dark Savior (USA)."""
from pathlib import Path
import hashlib
import io
import re
import struct
import sys
import zlib
from unittest.mock import patch

from saturnkit.disc import Disc
from saturnkit.recomp import discover, emit
from saturnkit.recomp import __main__ as recomp

OUT = Path("build/generated")
INPUTS = Path("build/modules")
BOOT_HASH = "66d480b75721fa9198e2c7461989eaadfaee50c4d4ab3731a7e72220465f3948"
DATA_SECTORS = 49985
# The boot program calls a CD loader with IDs two above PROGRAM.nnn.
# See 06010A9C, 06010AA6 and the four loads at 060020B4..060020DA.
BASES = {
    0: 0x06010000, 1: 0x06002000, 2: 0x0600C000,
    3: 0x0027A000, 4: 0x00292000, 5: 0x06024000, 6: 0x00290000,
    439: 0x060A0000, 495: 0x060A0000, 496: 0x06030000,
    505: 0x06090000, 506: 0x06030000, 512: 0x06030000, 531: 0x06030000,
    **{n: 0x00260000 for n in (*range(440, 451), *range(497, 505))},
}
TABLES = {BASES[n] for n in (3, 4, 5, 6)}
EXTRA = {
    0: [0x06010004, 0x0601000C, 0x06022284],
    1: [0x06002038, 0x06002094],
    # Indirect entries observed in IRQ dispatch, ship, F-Bilan, J.Port and attract runs.
    2: [0x0600C038, 0x0600C0C0, 0x0600C13C, 0x0601E098, 0x0601E1E8,
        0x06012BDC, 0x06012BF4, 0x06017D40, 0x0601BD22],
    3: [0x00281C6C, 0x0027BB9A, 0x0027BBB2, 0x0027BBCA, 0x0027BA6E, 0x0027BA62,
        0x0027F52C, 0x0027F520, 0x0027E16C],
    4: [0x00292120, 0x002A0C1C, 0x002A023C, 0x0029217E, 0x00292164, 0x00292218, 0x002933A8,
        0x002929C8, 0x002921BE, 0x0029221E, 0x00293230, 0x00292226, 0x00292B30,
        0x002987CC, 0x002987E4, 0x00298F5C, 0x002921E4, 0x00292A08, 0x00298F9A, 0x00298FF6],
    5: [0x06024C4E, 0x06024D66, 0x06024E10, 0x06024E3A, 0x06024FD4, 0x06025004,
        0x06025038, 0x0602506C, 0x060250A4, 0x060250DC, 0x06025710, 0x06025714,
        0x06025720, 0x0602572C, 0x06025738, 0x0602575C,
        0x06025774, 0x06025780, 0x06025D48, 0x06025D52, 0x06026EF8, 0x06027A20,
        0x06028E7C, 0x06028FB4, 0x06027A2A, 0x06025768, 0x06026FE6, 0x06026F9E, 0x06026FB6, 0x06025750],
    496: [0x060315B8],
    445: [0x00260004, 0x00260008, 0x0026000C],
    449: [0x00260004, 0x00260010],
    506: [0x06030004, 0x06036250, 0x06030100, 0x06030108],
    **{n: [0x00260004] for n in range(500, 505)},
}


class ClimaxProgram(discover.Program):
    def __init__(self, img, seeds=(), bounds=None):
        # Several modules expose a table of function pointers, with data at +0.
        if img.base in TABLES:
            slot = 4 if img.base == BASES[3] else 0
            seeds = [img.u32(img.base + slot), *seeds[1:]]
        super().__init__(img, seeds, bounds)
        # An inconsistent candidate can be data referenced by a table.
        # Never emit a partial native function for it. The dispatcher can
        # still execute such an address from live work RAM if it is called.
        self.deferred = {k: f.bad for k, f in self.funcs.items() if f.bad}
        for k in self.deferred:
            del self.funcs[k]

    def inside(self, address):
        # Some disc files have an extra byte. Keep it for CRC matching only.
        return super().inside(address) and address + 2 <= self.hi

    def _mova_switch(self, jmp, before=None):
        if self.lo == BASES[506] and jmp == 0x06030480 and self.img.u32(self.lo) == 0xA0020009:
            # Save menu actions use signed offsets after a distant branch.
            table = jmp + 4
            return [table + self.img.u16(table + 2*i) for i in range(12)], table, 24
        if self.inside(jmp - 6) and self.img.contains(jmp, 4) and (
                self.img.u32(jmp - 6) == 0xC7134608 and self.img.u32(jmp - 2) == 0x306C402B):
            # The copy helper indexes backwards from RTS. Two alignment
            # halfwords between the jump and copy are never executed.
            end = self.img.insn(jmp - 6).target
            if self.inside(end) and self.img.u16(end) == 0x000B:
                return list(range(end - 64, end + 1, 4)), end, 0
        # Back-reference lengths 3..18 branch into an unrolled byte copy.
        if self.lo == BASES[2] and jmp == 0x0601B8AA:
            table = 0x0601B924
            return [self.img.u32(table + i*4) for i in range(16)], table, 64
        stock = super()._mova_switch(jmp, before)
        if stock or before is not None or not self.inside(jmp - 6):
            return stock
        # Climax also uses a PC-relative long literal as the table base,
        # e.g. the CD command encoder at 060253D8. Entries are signed offsets.
        base, load, add, jump = (self.img.insn(a) for a in range(jmp - 6, jmp + 2, 2))
        if (base.fmt != "mov.l @T,Rn" or base.n != 0 or jump.n != 0
                or load.fmt != "mov.w @(r0,Rm),Rn" or add.fmt != "add Rm,Rn"
                or add.n != 0 or add.m != load.n):
            return None
        table = self.img.literal(base)
        n = self._switch_bound(jmp - 6, 2)
        if not n or n > 1024 or table is None or not self.img.contains(table, 2*n):
            return None
        targets = [table + ((self.img.u16(table + 2*i) ^ 0x8000) - 0x8000) for i in range(n)]
        if all(self.inside(t) for t in targets):
            return targets, table, 2*n
        return None


class ClimaxBody(emit.Body):
    # The slave can yield inside its FTCSR read in addition to normal polls.
    # These are the four idle loops in BOOT, P001, P512 and P531.
    WAITS = {0x06020234, 0x060021AE, 0x0603C644, 0x0603C9BC}

    def _unwind(self, call):
        if self.track:
            call = "if (SH2_UNLIKELY(resume::pending(c))) resume::enter(c); else { " + call + " }"
        return super()._unwind(call)

    def _insn(self, a):
        code, successor = super()._insn(a)
        if not self.track:
            return code, successor
        if self.img.base == BASES[2]:
            # This is the pickup path after the inventory routine returns.
            # Its nonzero result means the stack was already full.
            if a == 0x0600DFFE:
                code += (" if (!c.r[0]) { const auto item=ld32(0x002fb008);"
                         " if (item==3) achievements::pending.bottle=true;"
                         " if (item==6) achievements::pending.key=true; }")
            # Mirror P002's pad copies, then route only tagged controller
            # buttons before the jump handler and the shared action branch.
            if a == 0x0600C852:
                code += " actions::capture(c.r[1]);"
            elif a == 0x0600C99E:
                code += " actions::latch();"
            elif a == 0x060108EC:
                code = "actions::field(); " + code
            elif a == 0x0600FF1C:
                # Modern X skips the two conversation/terrain tests. The
                # original carry/pickup call can fall through to the sword.
                code = "if (actions::attack_pickup()) goto DS_PICKUP; " + code
            elif a == 0x0600FF30:
                code = "DS_PICKUP: if (actions::interact_only()) goto L_0600FF46; " + code
            elif a == 0x0600FF3A:
                code = "if (actions::interact_only()) goto L_0600FF46; " + code
            elif a == 0x06010DF4:
                # Observe normal camera follow before the first eye coordinate is stored.
                code = "if (stair_camera::level!=stair_camera::Off) stair_camera::follow(); " + code
            elif a == 0x0601168C:
                # Garian or an NPC just supplied a visible ground shadow.
                code = "if (world_view::enabled) world_view::shadow(c.r[11],c.gbr); " + code
            elif a in (0x06013F5E, 0x060141E8, 0x060175D8, 0x06017784):
                # Observe the origin rejection in both processors' indexed
                # and direct XYZ routines. Leave the game's branch intact.
                second = "true" if a in (0x060141E8, 0x06017784) else "false"
                direct = "true" if a in (0x060175D8, 0x06017784) else "false"
                code = f"if (c.t && world_view::enabled) world_view::outside_model(c.r[9],{second},{direct}); " + code
            elif a in (0x0601904C, 0x0601906C, 0x0601908C, 0x060190EC):
                # One corner was marked invalid before the normal screen
                # checks. R1 still identifies the active projection table.
                code = "if (!c.t && world_view::enabled) world_view::clipped_face(c.r[10],c.r[11],c.r[9],c.r[1]); " + code
            elif a == 0x060192D0:
                # The four original depths are still available as a quad or sprite is queued.
                code = "if (stair_camera::pending) stair_camera::surface(c.r[10],c.r[12],c.r[9]); " + code
            elif a in (0x0601915A, 0x0601915E, 0x06019162):
                # Keep the game's horizontal, bottom and top rejection branches.
                # The display can reuse the projected face outside the old view.
                code = "if (c.t && world_view::enabled) world_view::outside(c.r[10],c.r[11],c.r[12],c.r[9]); " + code
            elif a == 0x060192D4:
                code = "if (world_view::enabled) world_view::queue(c.r[10],c.r[0],c.r[9],c.r[11],c.r[12]); " + code
            elif a == 0x06019502:
                code = "if (world_view::enabled) world_view::queue(c.r[10],c.r[0],c.r[9],0); " + code
                code = "if (stair_camera::pending) stair_camera::shadow(c.r[10],c.r[0]); " + code
        elif self.img.base == BASES[3] and a in (0x0027DB72, 0x0027E300, 0x00283E62):
            # P003 ORs the active Parallel into the completed mask. R2 still
            # holds that route, even when replaying an already cleared ending.
            code += " achievements::pending.clear=uint8_t(c.r[2]);"
        elif (a == 0x060304EA and self.img.base == BASES[506]
              and self.img.u32(self.img.base) == 0xA0020009 and self.f.entry == 0x060301C8):
            # P506 can dispatch several file-menu updates between pad polls.
            # Consume its pressed bits after the active handler has read them,
            # before the next page can reuse Confirm or move a second time.
            # Leave the held and previous pad words to the original interrupt.
            code = "st32(0x06036654u,0); " + code
        elif self.img.base == BASES[4]:
            # P004 copies the selected file into live RAM in pieces. Ignore
            # the intermediate fields, then start from the completed copy.
            if a == 0x002A088C:
                code += " achievements::pending.fileLoading=true;"
            elif a == 0x002A0942:
                code += " achievements::pending={}; achievements::pending.fileLoaded=true;"
            elif a == 0x002A5BB2:
                # The barter opcode has already debited item 3. Only its
                # bottle payment counts, not the alternative currencies.
                code += (" if (ld32(0x002fb008)==42 && ld32(0x002fb014)>0"
                         " && ld8(0x002fb106)) achievements::pending.trade=true;")
            # Only enter the native glyph loop after the confirm/choice
            # branches. R10 survives calls and mid-update save states.
            if a == 0x00293D1C:
                code = "if (actions::take_reveal()) c.r[10]=actions::revealBudget; " + code
            elif a == 0x00293D3C:
                # Continue past wrapped rows. Leave script waits, choices
                # and the decoder's end-of-message return untouched.
                code = ("if (c.r[10]==actions::revealBudget && c.r[0]==0xffffffffu "
                        "&& actions::soft_wrap()) c.r[0]=0; " + code)
        wait = a in self.WAITS and "ld8(" in code
        if "SH2_POLL(c);" not in code and not wait:
            if "sh2_sleep(" in code:
                raise ValueError(f"Untracked sleep at {a:08X}")
            return code, successor
        # The delay slot and PR update have already occurred when a call
        # yields. Keep the target even if the delay slot changed its register.
        self.resume_sites.append(a)
        label = f"DS_{a:08X}: "
        target = "x" if "const uint32_t x =" in code else "0"
        site = f"{{module.crc,0x{self.f.entry:08X}u,0x{a:08X}u,{target}}}"
        guard = "resume::Active here(c," + site + "); "
        if wait:
            # The MMIO bus has already counted the read before the idle yield.
            read, count = re.subn(r"ld8\(c\.r\[(?:0|8)\]\)", "resume::finish_wait(c)", code)
            if count != 1:
                raise ValueError(f"Unknown slave wait at {a:08X}")
            return (label + "if (joining) { joining=false; " + read + " } else { " +
                    guard + code + " }"), successor
        if code.count("SH2_POLL(c);") != 1:
            raise ValueError(f"Unexpected poll count at {a:08X}")
        code = code.replace("const uint32_t x =", "x =").replace("const bool k =", "k =")
        if self.ops[a].op == "ldc.l":
            code = code.replace("uint32_t v =", "v =")
        if "SH2_RET(c," in code:
            code = code.replace("SH2_POLL(c);", label + "{ " + guard + "resume::before_call(c,joining);")
            code = code.replace("SH2_RET(c,", "} SH2_RET(c,")
        else:
            code = code.replace("SH2_POLL(c);", label + f"resume::point(c,{site},joining);")
        return code, successor

    def emit(self):
        self.track = False
        if self.img.base == BASES[2] and self.f.entry == 0x0601B870:
            # Keep the instruction listing for comparison with decompiled.cpp.
            (OUT / "original_expand.txt").write_text("\n".join(super().emit()), encoding="utf-8")
            return ["void expand_assets(SH2Context&);",
                    "void f_0601B870(SH2Context& c) { expand_assets(c); }"]
        # Leave the synthetic CPU test program unchanged.
        self.track = self.img.base in BASES.values()
        self.resume_sites = []
        lines = super().emit()
        if self.resume_sites:
            lines[1:1] = [
                "    bool joining=false, k; uint32_t x=0, v;",
                "    if (SH2_UNLIKELY(resume::pending(c))) {",
                f"        auto site=resume::take(c,module.crc,0x{self.f.entry:08X}u);",
                "        joining=true; x=site.target;",
                "        switch (site.pc) {",
                *(f"        case 0x{a:08X}u: goto DS_{a:08X};" for a in self.resume_sites),
                "        default: resume::invalid();",
                "        }",
                "    }",
            ]
        return lines


def open_image(cue):
    path = Path(cue)
    try:
        if path.suffix.lower() == ".cue":
            if path.stat().st_size > 1024 * 1024:
                raise ValueError("CUE sheet too large.")
            sheet = path.read_text(encoding="utf-8-sig")
            # saturnkit's CUE reader assumes Latin-1 and upper-case keywords.
            # Keep file names and relative paths intact, including Unicode.
            keywords = r'(?im)^([ \t]*)(FILE|TRACK|PREGAP|INDEX)\b'
            sheet = re.sub(keywords, lambda m: m.group(0).upper(), sheet)
            sheet = re.sub(r'(?im)^([ \t]*TRACK\s+\d+\s+)\S+', lambda m: m.group(0).upper(), sheet)
            def cue_open(name, *args, **kwargs):
                if name == str(path) and "encoding" in kwargs:
                    return io.StringIO(sheet)
                return open(name, *args, **kwargs)
            with patch("saturnkit.disc.open", cue_open, create=True):
                d = Disc(str(path))
        else:
            if path.stat().st_size < DATA_SECTORS*2048:
                raise ValueError("The image is too short to contain the game.")
            d = Disc(str(path))
    except (IndexError, struct.error, TypeError) as exc:
        raise ValueError("The image or track sheet is incomplete. Check FILE, TRACK and INDEX 01.") from exc
    if d.data.lba or any(track.number != i or Path(track.path).stat().st_size % track.sector_size
                         for i, track in enumerate(d.tracks, 1)):
        raise ValueError("Bad track numbers, sector lengths or initial pregap.")
    if (not d.ip.valid or d.ip.product!="MK-81304" or d.ip.version!="V1.000"
            or d.ip.areas!="JTU"):
        raise ValueError("Expected Dark Savior (USA), MK-81304 V1.000.")
    if len(d.tracks) > 1:
        t = d.tracks[1]
        if len(d.tracks) != 2 or not t.is_audio or t.lba != 50300 or t.frames < 111857:
            raise ValueError("Expected a complete second audio track at LBA 50300.")
    if d.data.mode not in ("MODE1/2048", "MODE1/2352") or d.data.frames < DATA_SECTORS:
        raise ValueError("Missing or truncated Mode 1 data track.")
    # Compare all logical sectors through the last file. Raw sector headers,
    # audio and trailing gap sectors do not affect the data fingerprint.
    crc = 0
    for i in range(0, DATA_SECTORS, 512):
        crc = zlib.crc32(d.read_sectors(i, min(512, DATA_SECTORS - i)), crc)
    if crc != 0x131030C6:
        raise ValueError("This build supports original Dark Savior (USA) MK-81304 V1.000 data only.")
    return d


def translate(cue):
    import fixture_lights
    d = open_image(cue)
    rec, boot = d.first_read()
    if d.ip.first_read_addr != BASES[0] or hashlib.sha256(boot).hexdigest() != BOOT_HASH:
        raise ValueError("Expected the original 0BOOT.BIN for Dark Savior (USA).")
    INPUTS.mkdir(parents=True, exist_ok=True)
    entries = {r.path: r for r in d.iso.walk()}
    specs = []
    for n, base in BASES.items():
        r = entries[f"/D_SAVIOR/PROGRAM.{n:03}"] if n else rec
        path = INPUTS / r.name
        path.write_bytes(d.read_file(r))
        specs.append((f"P{n:03}" if n else "BOOT", str(path), base, EXTRA.get(n, [])))
    with patch.object(discover, "Program", ClimaxProgram), patch.object(emit, "Body", ClimaxBody):
        modules = recomp.generate(specs, str(OUT), per_file=4600, optest=True,
                                  hooks={"BOOT": [0x060121D6]},
                                  overlays=[s[0] for s in specs[3:]])
    for module in modules:
        header = OUT / (module.ns + "_funcs.h")
        text = header.read_text(encoding="utf-8").replace('#include "sh2.h"', '#include "resume.h"')
        if module.ns=="p_p002":
            text = '#include "actions.h"\n#include "stair_camera.h"\n#include "world_view.h"\n' + text
        elif module.ns=="p_p004":
            text = '#include "actions.h"\n' + text
        if module.ns in ("p_p002", "p_p003", "p_p004"):
            text = '#include "achievement_hooks.h"\n' + text
        header.write_text(text,encoding="utf-8")
    with (OUT / "deferred.tsv").open("w") as f:
        for m in modules:
            for address, (reason, cause) in m.prog.deferred.items():
                print(m.name, f"{address:08X}", reason, f"{cause:08X}", file=f, sep="\t")
    fixture_lights.generate(d,entries,OUT/"fixtures.inc")
    return modules


if __name__ == "__main__":
    translate(sys.argv[1])
