"""Apply small, checked changes to build-local copies of the pinned runtime."""
from pathlib import Path
import zlib

RT = Path("saturnkit/runtime")
LOCAL = Path("build/runtime")


def adapt(name, edits):
    src = (RT / name).read_text(encoding="utf-8")
    for old, new in edits:
        if src.count(old) != 1:
            raise RuntimeError(f"Unexpected saturnkit source in {name} around {old[:55]}")
        src = src.replace(old, new)
    path = LOCAL / name
    path.write_text(src, encoding="utf-8")
    import state_devices
    state_devices.attach(path, name)
    return path


def windows_display():
    source = (RT / "host.cpp").read_text(encoding="utf-8")
    display = Path("display.inc").read_text(encoding="utf-8")
    menu = Path("menu_host.inc").read_text(encoding="utf-8")
    return adapt("host.cpp", [
        ("#include <GL/glcorearb.h>", ""),
        ("static SDL_AudioStream* g_audio;", ""),
        (source[source.index("#define HOST_GL_FUNCS"):source.index("// ---- sound")], display + "\n"),
        (source[source.index("static void events() {"):source.index("void host_pace(")], menu + "\n"),
        ("    audio_silence(kLead);", "    audio_gain();\n    if (checkpoint::loading) return true;\n    audio_silence(kLead);"),
        ("    int queued = SDL_GetAudioStreamQueued", "    if (checkpoint::loading) return;\n    int queued = SDL_GetAudioStreamQueued"),
        ("void host_audio_report() {", "void host_audio_report() {\n    recording::shutdown();"),
        ("    if (!g_win || !g_paced) return;", "    if (!g_win || !g_paced || checkpoint::loading) return;"),
        ('#include "video.h"', '#include "video.h"\n#include "actions.h"'),
        (source[source.index("static void read_pad() {"):source.index("    if ((b & (B_LEFT | B_RIGHT))")],
         """static void read_pad() {
    const auto keyboard=ui::opt.layout(ui::Keyboard), controller=ui::opt.layout(ui::Controller);
    uint16_t b=ui::bindings::keyboard(ui::opt.mapping(ui::Keyboard),keyboard,
        SDL_GetKeyboardState(nullptr),SDL_GetModState() & SDL_KMOD_ALT);
    b|=ui::bindings::controller(ui::opt.mapping(ui::Controller),controller,g_pad,ui::opt[ui::Deadzone]);
"""),
    ])


def runtime_files():
    LOCAL.mkdir(parents=True, exist_ok=True)
    import decoder
    decoder.generate(LOCAL / "operations.inc")
    from translate import BASES, INPUTS
    with (LOCAL / "probes.inc").open("w") as f:
        for n in BASES:
            name = f"P{n:03}" if n else "BOOT"
            data = (INPUTS / (f"PROGRAM.{n:03}" if n else "0BOOT.BIN")).read_bytes()
            # Attract mode reloads BOOT, writing parameters into its header.
            offset = {0: 0x400, 1: 0x9C, 2: 0x160}.get(n, 0)
            crc = zlib.crc32(data[offset:offset + 256])
            f.write(f'{{"{name}", {offset}, 0x{crc:08X}u}},\n')
    return [
        adapt("core.cpp", [
            ('static const int kSlots = 8;', 'static const int kSlots = 16;'),
            ('''    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);''',
             '''    // IEEE CRC-32, slicing by eight. The 64-bit Windows host is little
    // endian. memcpy allows unaligned sectors and snapshot headers. Keep
    // the same incremental results for every length and starting value.
    struct Tables {
        uint32_t t[8][256]{};
        constexpr Tables() {
            for (uint32_t i=0;i<256;++i) {
                uint32_t c=i;
                for (auto& slice:t) {
                    for (int b=0;b<8;++b) c=(c>>1)^((c&1)?0xEDB88320u:0u);
                    slice[i]=c;
                }
            }
        }
    };
    static constexpr Tables tables;
    const auto& t=tables.t;
    crc=~crc;
    for (;n>=8;n-=8,p+=8) {
        uint32_t a,b;
        std::memcpy(&a,p,4);
        std::memcpy(&b,p+4,4);
        a^=crc;
        crc=t[7][a&255]^t[6][(a>>8)&255]^t[5][(a>>16)&255]^t[4][a>>24]^
            t[3][b&255]^t[2][(b>>8)&255]^t[1][(b>>16)&255]^t[0][b>>24];
    }
    for (;n;--n) crc=t[0][(crc^*p++)&255]^(crc>>8);'''),
        ]),
        # The US driver uses the last four SCSP voices for effects. Tap
        # their direct sends before adding the shared DSP return and CD.
        # Never mute slots or change the FM stack, DSP, or saved machine.
        adapt("scsp.cpp", [
            ('void scsp_sample(int16_t exts_l, int16_t exts_r, int16_t out[2]) {',
             'void scsp_sample(int16_t exts_l, int16_t exts_r, int16_t out[2], int16_t* effects) {'),
            ('    float l = 0, r = 0;', '    float l = 0, r = 0, fx_l = 0, fx_r = 0;'),
            ('''            l += lv * g_sdl_gain[s.disdl()] * g_pan_l[s.dipan()];
            r += lv * g_sdl_gain[s.disdl()] * g_pan_r[s.dipan()];''',
             '''            const float left = lv * g_sdl_gain[s.disdl()] * g_pan_l[s.dipan()];
            const float right = lv * g_sdl_gain[s.disdl()] * g_pan_r[s.dipan()];
            l += left;
            r += right;
            if (effects && &s >= g_slot + 28) {
                fx_l += left;
                fx_r += right;
            }'''),
            ('    float mv = g_mvol[g_com[0] & 15];', '''    float mv = g_mvol[g_com[0] & 15];
    if (effects) {
        effects[0] = (int16_t)std::clamp((int32_t)(fx_l * mv), -32768, 32767);
        effects[1] = (int16_t)std::clamp((int32_t)(fx_r * mv), -32768, 32767);
    }'''),
        ]),
        adapt("onchip.cpp", []),
        adapt("scudsp.cpp", []),
        adapt("bios.cpp", [
            ('#include <cstdio>', '#include <cstdio>\n#include <cerrno>\n#include "checkpoint.h"'),
            # The US disc lists JTU. Select North America explicitly.
            ("smpc_set_area(areas[0]);", "smpc_set_area('U');"),
            ('static bool g_bup_loaded;', '''static bool g_bup_loaded, ds_backup_dirty;
bool ds_release_bank() {
    if (ds_backup_dirty) return false;
    g_bup.clear();
    g_bup_loaded=false;
    return true;
}'''),
            ('(g_cfg.out + "/backup.bin").c_str(), "rb"', '(checkpoint::directory() + "/backup.bin").c_str(), "rb"'),
            ('    if (!f) return;\n    char name[12], comment[11];', '''    if (!f) {
        if (errno != ENOENT) sat_fatal("Cannot read backup.bin, leaving the file untouched.");
        return;
    }
    char name[12], comment[11];'''),
            ('''    while (std::fread(name, 1, 12, f) == 12 && std::fread(comment, 1, 11, f) == 11 &&
           std::fread(&lang, 1, 1, f) == 1 && std::fread(&date, 4, 1, f) == 1 && std::fread(&size, 4, 1, f) == 1) {''',
             '''    for (;;) {
        auto got = std::fread(name, 1, 12, f);
        if (!got && std::feof(f) && !std::ferror(f)) break;
        if (got != 12 || !name[0] || std::fread(comment, 1, 11, f) != 11 ||
            !std::fread(&lang, 1, 1, f) || !std::fread(&date, 4, 1, f) || !std::fread(&size, 4, 1, f))
            sat_fatal("Invalid backup.bin header, leaving the original file untouched.");'''),
            ('        BupFile b{std::string(comment, strnlen(comment, 11))',
             '''        if (size > 32768) sat_fatal("Invalid backup size. Keep backup.bin for recovery.");
        BupFile b{std::string(comment, strnlen(comment, 11))'''),
            ('if (size && std::fread(b.data.data(), 1, size, f) != size) break;',
             '''if (size && std::fread(b.data.data(), 1, size, f) != size)
            sat_fatal("Incomplete backup.bin, leaving the original file untouched.");'''),
            ('    if (!g_bup_loaded || g_bup.empty()) return;', '    if (!g_bup_loaded || !ds_backup_dirty) return;'),
            ('        g_bup[name] = b;', '        g_bup[name] = b;\n        ds_backup_dirty = true;'),
            ('        c.r[0] = g_bup.erase(gstr(r5, 11)) ? 0 : 5;', '''        c.r[0] = g_bup.erase(gstr(r5, 11)) ? 0 : 5;
        ds_backup_dirty = !c.r[0];'''),
            ('    FILE* f = std::fopen((g_cfg.out + "/backup.bin").c_str(), "wb");\n    if (!f) return;',
             '''    const auto target = checkpoint::directory() + "/backup.bin";
    const auto stage = target + ".tmp";
    FILE* f = std::fopen(stage.c_str(), "wb");
    if (!f) sat_fatal("Cannot write the saves folder.");'''),
            ('    std::fclose(f);\n}\n\nstatic uint32_t days_in', '''    const bool ok = std::ferror(f) == 0;
    extern bool ds_commit_save(const char*, const char*);
    if (std::fclose(f) || !ok || !ds_commit_save(stage.c_str(), target.c_str()))
        sat_fatal("Cannot finish saving. Check space and permissions on the saves folder.");
    ds_backup_dirty = false;
}

static uint32_t days_in'''),
            ('        b.data.resize(size);', '''        if (size > kBupSize) { c.r[0] = 4; return true; }
        b.data.resize(size);'''),
            ('        for (size_t i = 0; i < it->second.data.size(); ++i) st8',
             '''        sat_note("BUP: read %s (%u bytes)", it->first.c_str(), (unsigned)it->second.data.size());
        for (size_t i = 0; i < it->second.data.size(); ++i) st8'''),
        ]),
        adapt("main.cpp", [
            ('int main(', 'int ds_run('),
            # Old shortcuts still launch, but cannot enable synthetic frames.
            ('else if (!std::strcmp(a, "--interp")) cfg.interp = true;',
             'else if (!std::strcmp(a, "--interp")) continue;'),
        ]),
        adapt("sound.cpp", [
            ('#include "third_party/musashi/m68k.h"', '''#include "third_party/musashi/m68k.h"
void* ds_m68k_data();
size_t ds_m68k_size();'''),
            ('#include "sound.h"', '''#include "sound.h"
#include "settings.h"
#include "recording.h"
void scsp_sample(int16_t, int16_t, int16_t*, int16_t*);'''),
            ('void sound_tick() {', '''void sound_tick() {
    const bool isolate = recording::active && settings::opt[settings::RecordAudio];'''),
            ('    if (g_audio) host_audio_push(', '''    if (recording::active && !isolate) recording::audio(g_out.data(),g_out.size());
    if (g_audio) host_audio_push('''),
            ('        scsp_sample(cd[0], cd[1], s);', '''        int volume = settings::opt[settings::Disc];
        if (volume != 100) for (auto& sample : cd) sample = int16_t(sample * volume / 100);
        int16_t fx[2];
        scsp_sample(cd[0], cd[1], s, isolate ? fx : nullptr);
        if (isolate) {
            if (settings::opt[settings::Channels]) fx[0] = fx[1] = int16_t((int(fx[0]) + fx[1]) / 2);
            recording::audio(fx,2);
        }
        if (settings::opt[settings::Channels]) s[0] = s[1] = int16_t((int(s[0]) + s[1]) / 2);'''),
        ]),
        adapt("smpc.cpp", [
            ('#include "saturn.h"', '#include "saturn.h"\n#include "checkpoint.h"\n#include "actions.h"'),
            ('        bool known = false;', '''        bool known = false;
        if (b=="PAD_A" || b=="PAD_X" || b=="PAD_Y" || b=="PAD_B") {
            pressed |= actions::modern(b=="PAD_A" ? 0x400 : b=="PAD_X" ? 0x40 : b=="PAD_Y" ? 0x20 : 0x100);
            known=true;
        }'''),
            ('    return (uint16_t)~(g_script_pressed | g_host_pressed) | 0x0007;',
             '    return (uint16_t)~actions::sample(g_script_pressed | g_host_pressed) | 0x0007;'),
            ('std::time_t t = std::time(nullptr);',
             'std::time_t t = std::time_t(checkpoint::epoch + sat_now()/1000000000ull);'),
        ]),
        adapt("cdblock.cpp", [
            ('#include "saturn.h"', '#include "saturn.h"\n#include "checkpoint.h"'),
            ('void cd_init() {', '''static bool ds_skip_waiting;
void cd_init() {
    // BOOT samples the opening movie's exit flag at 060121D6. If a sector
    // is still in transfer, let the original reader finish its 06/62 pair
    // before the movie reader shuts down. The pending flag at 0602DE80 stays
    // set even if the player released Start during this iteration.
    sh2_hook_add(0x060121D6u, [](SH2Context& c, uint32_t) {
        auto& waiting=ds_skip_waiting;
        // Use the same exit request as Start, including the transfer guard.
        if (checkpoint::skip_movie && c.r[11] == 0x0602DE80u) c.r[1] = 1;
        if (c.r[1] && g_xfer == X_SECTORS) {
            if (!waiting) sat_note("Opening: skip queued until movie transfer completes at FAD %u", g_fad);
            waiting = true;
            c.r[1] = 0;
        } else if (waiting) {
            sat_note("Opening: movie transfer complete, continuing to title");
            waiting = false;
        }
    });'''),
        ]),
        adapt("cdrom.cpp", [
            ('bool cdrom_is_audio(uint32_t fad) {', '''// Validate the same 2048 user bytes per sector as cdrom_read.
// The disc layout is fixed during a scan, so seek once per extent
// instead of once per sector. Gameplay retains the normal CD path.
bool ds_data_crc(uint32_t fad, uint32_t remaining, uint32_t& crc) {
    constexpr uint32_t batch=512;
    std::vector<uint8_t> buffer(batch*2352);
    crc=0;
    while (remaining) {
        const auto* e=extent_of(fad);
        if (!e || !e->f || e->audio || (e->secsize!=2048 && e->secsize!=2352)) return false;
        const uint32_t relative=fad-e->fad;
        uint32_t left=std::min(remaining,e->count-relative);
        const auto offset=(uint64_t(e->sector)+relative)*e->secsize;
        if (!left || _fseeki64(e->f,offset,SEEK_SET)) return false;
        while (left) {
            const auto n=std::min(batch,left);
            if (std::fread(buffer.data(),e->secsize,n,e->f)!=n) return false;
            if (e->secsize==2048) crc=sh2_crc32(buffer.data(),n*2048,crc);
            else for (uint32_t i=0;i<n;++i)
                crc=sh2_crc32(buffer.data()+i*2352+16,2048,crc);
            left-=n;
            fad+=n;
            remaining-=n;
        }
    }
    return true;
}

bool cdrom_is_audio(uint32_t fad) {'''),
            ('            int idx;', '            int idx = -1;'),
            ('            files.back().tracks.push_back(', '''            if (num != 1 && num != 2) return false;
            files.back().tracks.push_back('''),
            ('#include <fstream>', '#include <fstream>\n#include <filesystem>\n#include <algorithm>'),
            ('    std::ifstream in(cue);', '''    namespace fs = std::filesystem;
    const auto image = fs::u8path(cue);
    if (_wcsicmp(image.extension().c_str(), L".cue") != 0) {
        // ISO data uses 2048-byte logical sectors. Raw BIN has sync headers.
        FILE* file = _wfopen(image.c_str(), L"rb");
        if (!file) return false;
        uint8_t sync[12] = {};
        if (std::fread(sync, 1, 12, file) != 12) return false;
        const int sector = (!sync[0] && sync[1] == 255 && sync[2] == 255) ? 2352 : 2048;
        auto bytes = fs::file_size(image);
        if (bytes % sector || bytes / sector > 400000) return false;
        g_tracks.push_back({1, 150, false});
        g_leadout = 150 + uint32_t(bytes / sector);
        g_extents.push_back({150, g_leadout - 150, file, 0, sector, false});
        return true;
    }
    std::ifstream in(image);'''),
            ('        if (kw == "FILE") {', '''        if (kw.size() >= 3 && kw.substr(0, 3) == "\\xef\\xbb\\xbf") kw.erase(0, 3);
        for (char& c : kw) if (c >= 'a' && c <= 'z') c -= 32;
        if (kw == "FILE") {'''),
            ('            FILE* f = std::fopen((dir + name).c_str(), "rb");', '''            if (name.empty()) ss >> name;
            auto track = image.parent_path() / fs::u8path(name);
            FILE* f = _wfopen(track.c_str(), L"rb");'''),
            ('            ss >> num >> mode;', '''            ss >> num >> mode;
            for (char& c : mode) if (c >= 'a' && c <= 'z') c -= 32;
            if (mode != "MODE1/2352" && mode != "MODE1/2048" && mode != "AUDIO") return false;'''),
            ('            if (t.gap) {', '''            if (t.num != int(g_tracks.size() + 1) || end < start || end > f.size / t.secsize || t.idx1 < start || t.idx1 >= end
                || f.size % t.secsize != 0 || t.gap > 4500 || g_tracks.size() >= 2) return false;
            if (t.gap) {'''),
        ]),
        adapt("selftest.cpp", [
            ('                sh2_call(c, entry);', '''                extern void ds_fallback(SH2Context&, uint32_t);
                if (std::getenv("DS_TEST_FALLBACK")) ds_fallback(c, entry);
                else sh2_call(c, entry);'''),
        ]),
        windows_display(),
        adapt("mmio.cpp", [
            ('    if (area == 6) { log_area("cache data array", a, \'R\');',
             '''    if (area == 4) return 0xFFFFFFFFu;
    if (area == 6) { log_area("cache data array", a, 'R');'''),
        ]),
        adapt("scu.cpp", [
            ('#include "saturn.h"', '#include "saturn.h"\n#include "stair_camera.h"'),
            ('#include "saturn.h"', '#include "saturn.h"\n#include "resume.h"'),
            ('bool scu_deliver(SH2Context& c) {', '''// P002 waits for the DMA0 handler to set bit 3 after a VDP1 list upload.
// A simultaneous interrupt can leave that wait with neither a pending
// completion nor its acknowledgement. The synchronous SCU advances BOTH
// addresses on completion. Reassert that interrupt only when the wait,
// transfer mode, exact byte count and both end addresses agree. This also
// works on a snapshot made inside the wait. Never repeat the transfer.
static bool lost_list_completion(const SH2Context& c) {
    if (c.cpu || c.r[0]!=0x060FE174 || c.r[2]!=8 || sat_interrupt_active()!=-1) return false;
    auto frame=resume::top[0];
    if (!frame || frame->site.entry!=0x06012666 || frame->site.pc!=0x06012682 ||
        ((g_ist|g_ims)&(1u<<IRQ_DMA0)) || (ld32(0x060FE174)&8)) return false;
    if (c.pr!=0x0600DA24 && c.pr!=0x0600DA3C) return false;
    auto& dma=g_dma[0];
    const unsigned src=c.pr==0x0600DA24 ? 0x060E9700 : 0x060EF700;
    const unsigned dst=c.pr==0x0600DA24 ? 0x05C00000 : 0x05C06000;
    return dma.md==0x10107 && dma.ad==0x101 && dma.en==0x100 &&
           dma.c && dma.c<=0x6000 && !(dma.c&31) && dma.c==c.r[3] &&
           dma.r==src+dma.c && dma.w==dst+dma.c;
}

bool scu_deliver(SH2Context& c) {
    if (SH2_UNLIKELY(lost_list_completion(c))) {
        sat_note("Restoring completed VDP1 DMA0 interrupt at field %llu", (unsigned long long)sat_vblanks());
        scu_raise(IRQ_DMA0);
    }'''),
            ('#include "stair_camera.h"', '#include "stair_camera.h"\n#include "world_view.h"'),
            ('    // 32-bit units;', '''    if (dst == 0x05C00000) {
        if (world_view::enabled) world_view::upload(src);
        stair_camera::upload(src);
    }
    // 32-bit units;'''),
            # The CD FIFO transfers whole words even for an odd-length file.
            ('for (uint32_t k = 0; k < n; ++k) st8(dst + k, ld8(src + k));', '''if (src == 0x05818000 || src == 0x05898000) {
                for (uint32_t k = 0; k < n; k += 2) {
                    const auto word = ld16(src);
                    st8(dst + k, word >> 8);
                    if (k + 1 < n) st8(dst + k + 1, word & 255);
                }
            } else {
                for (uint32_t k = 0; k < n; ++k) st8(dst + k, ld8(src + k));
            }'''),
        ]),
        adapt("video.cpp", [
            ('#include "saturn.h"', '#include "saturn.h"\n#include "checkpoint.h"\n#include "achievements.h"'),
            ('    ++g_vblanks;', '    ++g_vblanks;\n    achievements::field();'),
            ('bool compose = shot || host_wants_frame();',
             'bool compose = shot || host_wants_frame() || checkpoint::save_at==g_vblanks;'),
            ('    scu_raise(IRQ_VBLANK_IN);', '''    if (checkpoint::save_at==g_vblanks && !checkpoint::save())
        sat_fatal("Save state failed");
    scu_raise(IRQ_VBLANK_IN);'''),
            # Keep the runtime's native 263-line NTSC timing and TVSTAT.
        ]),
        # TVMR mode 1 packs two palette indices per 16-bit framebuffer word.
        # Keep the CPU's byte order and the erase-write operations in words.
        adapt("vdp1.cpp", [
            ('#include "video.h"', '#include "video.h"\n#include "stair_camera.h"\n#include "gpu_scene.h"'),
            ('static void line(const Cmd& c, Pt p0, Pt p1, int v, Rgb g0, Rgb g1) {',
             '''static void record_shape(const Cmd& c,Pt a,Pt b,Pt cc,Pt d,const Rgb* light) {
        gpu::Quad q{{{a.x,a.y},{b.x,b.y},{cc.x,cc.y},{d.x,d.y}},
                    c.srca,unsigned(c.w),unsigned(c.h),c.pmod,c.ctrl,c.colr,
                    unsigned(g_sys_x),unsigned(g_sys_y),g_ux0,g_uy0,g_ux1,g_uy1,{}};
        for(int i=0;i<4;i++) q.light[i]=light[i].r|(light[i].g<<5)|(light[i].b<<10);
        gpu::append(q);
}
static void line(const Cmd& c, Pt p0, Pt p1, int v, Rgb g0, Rgb g1) {
    if (gpu::recording && (c.ctrl&15)>=5) {
        Rgb light[]={g0,g1,g1,g0};
        record_shape(c,p0,p1,p1,p0,light);
    }'''),
            ('static void quad(const Cmd& c, Pt a, Pt b, Pt cc, Pt d) {', '''static void quad(const Cmd& c, Pt a, Pt b, Pt cc, Pt d) {
    if(gpu::recording)record_shape(c,a,b,cc,d,c.g);'''),
            ('    RecDraw* rec = nullptr;', '''#ifndef DS_RASTER_TEST
    if(world_view::enabled)gpu::start(g_draw_fb,(g_reg[TVMR]&1)!=0);
#endif
    RecDraw* rec = nullptr;'''),
            ('    g_next_keys.clear();', '''#ifndef DS_RASTER_TEST
    if(world_view::enabled)gpu::finish(g_tex,g_target,g_local_x,g_local_y);
#endif
    g_next_keys.clear();'''),
            ('        g_draw_fb ^= 1;', '''#ifndef DS_RASTER_TEST
        if(world_view::enabled)gpu::select(g_draw_fb,g_fb[g_draw_fb],sat_vblanks());
#endif
        g_draw_fb ^= 1;'''),
            # The first P002 command clears the screen. Clip setup, local
            # coordinates and VDP2 overlays (including the timer) stay fixed.
            # Offset the private copy before clipping.
            ('static void draw() {', '''#include "gpu_held.inc"
static int vertices(const uint8_t* b);
static void draw() {'''),
            ('            command(rc.b, a);', '''            if (stair_camera::height && a && a/32 < stair_camera::drawing.size() && (ctrl & 15) <= 7) {
                const auto& shift = stair_camera::drawing[a/32];
                int mask = vertices(rc.b);
                for (int k = 0; k < 4; ++k) if (mask & (1 << k)) {
                    int pos = 12 + k*4;
                    uint16_t x = cw(rc.b, pos) + shift[k].x;
                    uint16_t y = cw(rc.b, pos+2) + shift[k].y;
                    rc.b[pos] = uint8_t(x >> 8);
                    rc.b[pos+1] = uint8_t(x);
                    rc.b[pos+2] = uint8_t(y >> 8);
                    rc.b[pos+3] = uint8_t(y);
                }
            }
            if(gpu::recording)gpu::order(a,g_local_x,g_local_y);
            command(rc.b, a);'''),
            # Consecutive spans on one sloping quad can alternate between
            # X-major and Y-major. Switching the extra corner pixel with
            # them leaves diagonal gaps through which the sea is visible.
            ('int v, Rgb g0, Rgb g1) {', 'int v, Rgb g0, Rgb g1, int y_first = -1) {'),
            ('    int ends = 0;', '''    if (y_first < 0) y_first = adx >= ady;
    int ends = 0;'''),
            ('                pixel(x, y, k);                 // anti-aliasing: the corner between the two steps',
             '                pixel(y_first ? x : x+xi, y_first ? y : y-yi, k);'),
            ('                pixel(x, y, k);\n            }\n            err += 2 * adx;',
             '                pixel(y_first ? x-xi : x, y_first ? y+yi : y, k);\n            }\n            err += 2 * adx;'),
            ('    int n = std::max(left, right);', '''    int n = std::max(left, right);
    const bool y_first = std::abs(b.x-a.x) + std::abs(cc.x-d.x) >=
                         std::abs(b.y-a.y) + std::abs(cc.y-d.y);'''),
            ('        line(c, l, r, v, gl, gr);', '        line(c, l, r, v, gl, gr, y_first);'),
            # Two distinct end codes terminate a texture row. A scaled texel
            # or the extra corner pixel of a sloped edge can be sampled twice.
            # Counting that as two markers cuts strips out of scaled sprites.
            ('    int ends = 0;', '    int ends = 0, last_end_u = -1;'),
            ('                if (end && ++ends == 2) stop = true;', '''                if (end && u != last_end_u) {
                    last_end_u = u;
                    if (++ends == 2) stop = true;
                }'''),
            ('if (g_reg[TVMR] & 3) sat_fatal', 'if (g_reg[TVMR] & 2) sat_fatal'),
            ('x >= 512 || y >= 256', 'x >= ((g_reg[TVMR] & 1) ? 1024 : 512) || y >= 256'),
            ('    uint16_t& d = g_target[y * 512 + x];', '''    if (g_reg[TVMR] & 1) {
        if (!c.mon) {
            uint16_t& pair = g_target[512 * y + (x >> 1)];
            const int shift = (x & 1) ? 0 : 8;
            pair = (pair & ~(255u << shift)) | ((pix & 255u) << shift);
        }
        return;
    }
    uint16_t& d = g_target[y * 512 + x];'''),
            ('static void draw() {', '''bool ds_packed_pixels() { return g_reg[TVMR] & 1; }
static void draw() {'''),
        ]),
        adapt("vdp2.cpp", [
            # Process each band between hardware register changes independently.
            # RBG0 projection and back-screen state are local to the worker.
            ('''    for (int y = 0; y < f.h; ++y) {
        if (!raster.empty()) {
            bool changed = y == 0;
            for (; next_write < raster.size() && raster[next_write].line <= y; ++next_write, changed = true) {
                const RasterWrite& w = raster[next_write];
                for (int b = 0; b < w.size; ++b) cur[(w.off + b) & 0x1FF] = (uint8_t)(w.value >> (8 * (w.size - 1 - b)));
            }
            if (changed) { std::memcpy(g_vdp2_regs, cur, sizeof cur); setup(); }
        }''',
             '''    auto band = [&](int first,int last) {
        auto local_rbg=rbg;
        auto local_back=back;
        auto& rbg=local_rbg;
        auto& back=local_back;
        for(int y=first;y<last;++y) {'''),
            ('    if (!raster.empty()) std::memcpy(g_vdp2_regs, end_regs, sizeof end_regs);',
             '''    };
    if(enhanced && raster.empty())gpu::parallel_rows(f.h,band);
    else if(raster.empty())band(0,f.h);
    else for(int y=0;y<f.h;){
        for(;next_write<raster.size() && raster[next_write].line <= (y >> interlaced);++next_write){
            const RasterWrite& w=raster[next_write];
            for(int b=0;b<w.size;++b)cur[(w.off+b)&0x1FF]=uint8_t(w.value>>(8*(w.size-1-b)));
        }
        std::memcpy(g_vdp2_regs,cur,sizeof cur);
        setup();
        int end=next_write==raster.size()?f.h:std::min(f.h,raster[next_write].line<<interlaced);
        if(enhanced && end-y>=72)gpu::parallel_rows(end-y,[&](int a,int b){band(y+a,y+b);});
        else band(y,end);
        y=end;
    }
    if (!raster.empty()) std::memcpy(g_vdp2_regs, end_regs, sizeof end_regs);'''),
            ('void vdp2_compose(Frame& f) {', '''#include "gpu_scene.h"
#include "dialogue.h"
#include "gpu_layers.inc"
void vdp2_compose(Frame& f) {'''),
            ('    const std::vector<RasterWrite>& raster = video_raster_writes();',
             '''    const std::vector<RasterWrite>& raster = video_raster_writes();
    if(enhanced)gpu::layers.plane.side=raster.empty() && !(hide&2)?gpu_rotation_plane(rbg):0;'''),
            ('    if (!(tvmd & 0x8000)) return;', '''    // The in-game movie players use a direct-colour NBG0 bitmap under
    // a single blended sprite plane. P512 leaves the level in that plane
    // and P531 fades in an end title. At maximum attenuation the Saturn
    // mix still leaks 1/32 of the old picture, even into the black bars.
    const bool movie=(reg(0x20)&0x1d)==1 && (reg(0x28)&0x7f)==0x42 &&
                     reg(0xec)==0x40 && reg(0xe0)==0x8420;
    const bool clearSprites=movie && (reg(0x100)&31)==31;
    const bool scene=!movie && f.w==352 && f.h==240 && (tvmd&0x8000);
    const bool enhanced=gpu::prepare(scene,sat_vblanks());
    dialogue::begin(scene);
    if (!(tvmd & 0x8000)) return;'''),
            ('        for (int x = 0; x < f.w; ++x) {','''        const int side=enhanced?gpu::layers.side:0;
        if(enhanced)gpu_line(y);
        const int ty=y-dialogue::page.top;
        const bool text=dialogue::page.visible && unsigned(ty)<dialogue::height;
        for (int x = -side; x < f.w+side; ++x) {'''),
            ('                if (!nbg_pixel(s, x, y, p)) continue;', '''                // The US HUD and dialogue share a priority-7 cell plane.
                // Its 512-pixel page repeats on both sides of a 32:9 view.
                // Keep the full scene and scrolling background planes visible.
                if (n==0 && (x<0 || x>=f.w) && s.prio==7 && !s.bitmap &&
                    s.plane_w==1 && s.plane[0]==s.plane[1] && s.plane[2]==s.plane[3]) continue;
                if (!nbg_pixel(s, x, y, p)) continue;'''),
            ('(reg(0x00) & 7) >= 2', '(reg(0x00) & 7) >= 4'),
            ('    f.h = vdp2_lines();', '''    const bool interlaced = (tvmd & 0xC0) == 0xC0;
    f.h = vdp2_lines() * (1 + int(interlaced));'''),
            ('(uint32_t)y * 2 : 0)))', '(uint32_t)(y >> interlaced) * 2 : 0)))'),
            ('if (s.line) { bx = s.lx[y]; by = s.ly[y]; dx = s.ldx[y]; }',
             '''if (s.line) {
        const int line = (reg(0x00) & 0xC0) == 0xC0 ? (y >> 1) : y;
        bx = s.lx[line]; by = s.ly[line]; dx = s.ldx[line];
    }'''),
            ('    f.w = (tvmd & 7) == 1 ? 352 : 320;', '''    const bool hires = (tvmd & 6) == 2;
    f.w = ((tvmd & 1) ? 352 : 320) * (hires ? 2 : 1);'''),
            ('    const uint16_t* fb = vdp1_display();', '''    const uint16_t* fb = vdp1_display();
    extern bool ds_packed_pixels();
    const bool packed = ds_packed_pixels();
    auto fb_pixel = [&](int x, int y) -> uint16_t {
        if (!packed) return fb[y * 512 + (hires ? x / 2 : x)];
        return (fb[y * 512 + x / 2] >> ((x & 1) ? 0 : 8)) & 255;
    };'''),
            ('sprite_pixel(fb[y * 512 + x],', 'sprite_pixel(fb_pixel(x, y >> interlaced),'),
            ('            if (!(hide & 1) && !(wctl[L_SPRITE] && windowed(wctl[L_SPRITE], x, y)) && sprite_pixel(fb_pixel(x, y >> interlaced), l[L_SPRITE]))',
             '''            const bool hidden=clearSprites || (hide&1) || (wctl[L_SPRITE] && windowed(wctl[L_SPRITE],x,y));
            if (!enhanced && !hidden && sprite_pixel(fb_pixel(x,y >> interlaced),l[L_SPRITE]))'''),
            ('            const Pix& t = top >= 0 ? l[top] : back;', '''            if(enhanced) {
                gpu_background(x,y,top>=0?l[top]:back,second>=0?l[second]:back,hidden,
                               top==L_RBG0,second==L_RBG0);
                if(x<0 || x>=f.w) continue;
                // The sprite plane wins priority ties. Retain the native
                // frame for snapshots, CPU readback and original screenshots.
                if(!hidden && sprite_pixel(fb_pixel(x,y),l[L_SPRITE])) {
                    const auto pr=l[L_SPRITE].prio;
                    if(top<0 || pr>=l[top].prio){second=top;top=L_SPRITE;}
                    else if(second<0 || pr>=l[second].prio)second=L_SPRITE;
                }
            }
            const Pix& t = top >= 0 ? l[top] : back;'''),
            ('            uint32_t rgb = t.rgb;', '''            if(text && unsigned(x-dialogue::page.left)<dialogue::width)
                dialogue_pixel(x,y,top,t,u,add,enhanced);
            uint32_t rgb = t.rgb;'''),
        ]),
        adapt("machine.cpp", [
            ('#include "saturn.h"', '#include "saturn.h"\n#include "snapshot.h"\n#include "checkpoint.h"'),
            ('            g_slave_reset = false;', '''            if (g_slave_reset) resume::next[1]=nullptr;
            g_slave_reset = false;'''),
            ('            while (!g_slave_on) { g_slave_idle = true; to_master(); }', '''            while (!g_slave_on) { g_slave_idle = true; to_master(); }
            // A reused slave wakes up here, a newly started thread enters
            // here directly. Neither should run the BIOS on a saved stack.
            if (resume::next[1]) {
                g_slave_polls=0;
                resume::enter(g_slave);
                sat_fatal("Restored slave returned");
            }'''),
            ('void master_poll_devices() {', '''static uint64_t ds_until;
struct SavedInterrupt {
    SH2Context saved;
    uint32_t mask,vector;
    int outer;
    bool bios;
    uint64_t until;
};
static std::vector<SavedInterrupt> ds_interrupts;
struct InterruptFrame {
    resume::Active boundary;
    InterruptFrame(SH2Context& c,uint32_t vec,int outer,bool bios)
        : boundary(c,{0,0,uint32_t(ds_interrupts.size()),0}) {
        ds_interrupts.push_back({c,scu_mask(),vec,outer,bios,ds_until});
    }
    ~InterruptFrame() {
        ds_until=ds_interrupts.back().until;
        ds_interrupts.pop_back();
    }
};
static void ds_after_video();
void master_poll_devices() {'''),
            ('    video_tick(now);', '''    video_tick(now);
    ds_after_video();
}
static void ds_after_video() {'''),
            ('static bool advance(SH2Context& c, uint64_t until) {', '''static bool advance(SH2Context& c, uint64_t until) {
    ds_until=until;'''),
            ('    uint32_t target = ld32(c.vbr + vec * 4);', '''    uint32_t target = ld32(c.vbr + vec * 4);
    InterruptFrame frame(c,vec,outer,bios_is_dispatcher(vec,target));'''),
            ('    bios_boot();\n    uint32_t entry = bios_first_read();', '''    const uint32_t kAreaBlock=0x06002E00u;
    uint32_t entry=0,first=0;
    if (checkpoint::loading) {
        if (!checkpoint::restore()) return 1;
        first=entry=bios_first_read();
    } else {
    bios_boot();
    first=entry=bios_first_read();'''),
            ('    const uint32_t kAreaBlock = 0x06002E00u, first = entry;', ''),
            ('    for (;;) {\n        try {\n            SH2Func f = sh2_lookup(entry);', '''    }
    for (;;) {
        try {
            if (resume::pending(g_master)) {
                resume::enter(g_master);
                sat_fatal("Restored program returned");
            }
            SH2Func f = sh2_lookup(entry);'''),
            ('        } catch (ProgramStart& s) {', '''        } catch (checkpoint::Reload&) {
            snapshot::park_slave();
            if (!checkpoint::restore() && !checkpoint::recover()) return 1;
            first=entry=bios_first_read();
        } catch (checkpoint::InvalidContinuation&) {
            if (!checkpoint::recover()) return 1;
            first=entry=bios_first_read();
        } catch (ProgramStart& s) {'''),
            ('uint64_t sat_now() {', '''void ds_offset_clock(int64_t ns) {
    g_t0 += std::chrono::nanoseconds(ns);
}

uint64_t sat_now() {'''),
            ('    if (!cdrom_open(cfg.cue))', '''    extern bool ds_open_disc(const std::string&,void (*)());
    const bool prepareVideo=checkpoint::loading && !cfg.headless;
    if (!ds_open_disc(cfg.cue,prepareVideo ? video_init : nullptr))'''),
            ('    video_init();', '    if (!prepareVideo) video_init();'),
            ('    std::_Exit(1);', '''    extern void ds_fatal_dialog();
    ds_fatal_dialog();
    std::_Exit(1);'''),
            ('    backtrace(g_master);', '''    sat_note("GBR %08X r0..7 %08X %08X %08X %08X %08X %08X %08X %08X, r8..11 %08X %08X %08X %08X",
        g_master.gbr, g_master.r[0], g_master.r[1], g_master.r[2], g_master.r[3],
        g_master.r[4], g_master.r[5], g_master.r[6], g_master.r[7],
        g_master.r[8], g_master.r[9], g_master.r[10], g_master.r[11]);
    backtrace(g_master);'''),
            ('void sh2_call_unknown(SH2Context& c, uint32_t addr) {', '''extern const SH2Module* ds_find(uint32_t, bool);
extern bool ds_bind(SH2Context&, uint32_t);
void sh2_call_unknown(SH2Context& c, uint32_t addr) {
    if ((SH2_IS_WRAM_L(addr) || SH2_IS_WRAM_H(addr)) && ds_bind(c, addr)) return;'''),
            ('const SH2Module* m = sh2_identify(addr);', '''const SH2Module* m = sh2_identify(addr);
    if (!m) m = ds_find(addr, true);'''),
            ('    if (!m) {\n        uint8_t img[0x100];', '''    if (!m) m = ds_find(addr, true);
    if (!m) {
        uint8_t img[0x100];'''),
            ('    report_ints();\n    hot_spots();', '''    report_ints();
    peek(g_cfg.peek);
    hot_spots();'''),
        ]),
    ]
