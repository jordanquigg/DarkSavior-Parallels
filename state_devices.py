"""Append save-state visitors to the private copies of the pinned Saturn services.

Each visitor lives in the device's translation unit so private state stays private.
Only values that live across a vertical blank belong here. The host retains
audio and video devices, the mounted disc, lookup tables and diagnostic logs.
"""
from pathlib import Path


def attach(path: Path, name: str):
    code = VISITORS.get(name)
    if code is None:
        return
    with path.open("a", encoding="utf-8") as out:
        out.write('\n#include "snapshot.h"\n')
        out.write(f"void snapshot::{path.stem}(Archive& a) {{\n{code}\n}}\n")
        if name == "machine.cpp":
            out.write(Path("resume_machine.inc").read_text(encoding="utf-8"))
        if name == "video.cpp":
            out.write(RESUME_VIDEO)


VISITORS = {
    "core.cpp": """
    a(g_wram_l,g_wram_h);
    for (auto& m:g_active) {
        uint32_t crc=m ? m->crc : 0;
        a(crc);
        if (a.reading) {
            m=nullptr;
            for (int i=0;crc && i<g_sh2_nmodules;++i)
                if (g_sh2_modules[i]->crc==crc) m=g_sh2_modules[i];
            require(!crc || m);
        }
    }""",
    "machine.cpp": """
    a(g_master,g_slave,g_vtime,ds_until,g_starts,g_overlays,g_irq_active,g_ints,
      g_slave_on,g_slave_idle,g_slave_polls);
    require(g_master.cpu==0 && (!g_slave_on || g_slave.cpu==1));
    require(ds_until>=g_vtime && ds_until-g_vtime<=kBudget*kNsPerSafePoint);
    a.array(ds_interrupts,16);
    require((g_irq_active<0)==ds_interrupts.empty());
    for (const auto& irq:ds_interrupts)
        require(!irq.saved.cpu && irq.vector<128 && irq.outer>=-1 && irq.outer<128);
    cpu_stack(a,0);
    if (g_slave_on) cpu_stack(a,1);""",
    "bios.cpp": """
    // BUP files are external saves. The next BIOS operation reads the current
    // disk directory, so loading an old state cannot roll back a later save.
    a(g_first_read,g_pal,g_uint,g_uipr,g_sem);""",
    "mmio.cpp": "    a(g_backup,g_cache);",
    "onchip.cpp": "    a(g_oc);",
    "scu.cpp": "    a(g_ist,g_ims,g_t0c,g_t1s,g_t1md,g_regs,g_dma);",
    "scudsp.cpp": "    a(g);",
    "smpc.cpp": """
    a(g_ireg,g_oreg,g_sr,g_sf,g_port,g_smem,g_irq,g_peri_pending,g_area,
      g_host_vblank,g_host_pressed);
    // Do not save host scripts, input history, bindings or physical devices.
    if (a.reading) { g_script_pos=0; g_script_pressed=0; }
    """,
    "cdblock.cpp": """
    a(g_block,g_filter,g_cddev,g_lastbuf,g_hirq,g_hmask,g_cr,g_out,g_cmd_busy,
      g_next_peri,g_status,g_fad,g_play_end,g_play_start,g_repeat,g_repeat_left,
      g_repeats_done,g_cmd_start,g_cmd_end,g_audio_play,g_play_t0,g_play_done,
      g_seek_end,g_no_sector_yet,g_getlen,g_xfer,g_xpos,g_xdelete,g_xpart,
      g_xcount,g_calcsize,ds_skip_waiting);
    a.array(g_free,kBlocks);
    a.array(g_words,65536);
    a.array(g_xblocks,kBlocks);
    a.queue(g_cdda,44100*2*10);
    auto check_blocks=[](const auto& list) {
        for (auto i:list) require(i>=0 && i<kBlocks);
    };
    check_blocks(g_free);
    check_blocks(g_xblocks);
    for (auto& part:g_part) { a.queue(part,kBlocks); check_blocks(part); }
    require(g_getlen==2048 || g_getlen==2336 || g_getlen==2340 || g_getlen==2352);
    require(g_xfer==X_NONE || g_xfer==X_WORDS || g_xfer==X_SECTORS);
    if (g_xfer==X_SECTORS) require(g_xpart>=0 && g_xpart<kParts);
    a.count(g_dir,65536);
    for (auto& f:g_dir) { a(f.fad,f.size,f.attr,f.fn); a.array(f.name,1024); }
    """,
    "video.cpp": """
    a(g_line_abs,g_vblanks,g_field_regs,g_vdp1_vbout);
    a.array(g_raster,65536);
    for (const auto& w:g_raster)
        require(w.off+unsigned(w.size)<=sizeof g_field_regs && (w.size==1 || w.size==2 || w.size==4));
    a.frame_offset=a.pos;
    a(g_frame.w,g_frame.h);
    require(g_frame.w>0 && g_frame.w<=704 && g_frame.h>0 && g_frame.h<=512);
    a.array(g_frame.px,704*512);
    require(g_frame.px.size()==size_t(g_frame.w*g_frame.h));""",
    "vdp1.cpp": """
    a(g_vdp1_vram,g_fb,g_draw_fb,g_reg,g_change_pending,g_erase_pending,g_erase_field,
      g_drawing,g_draw_end,g_frame_changes,g_draws,g_sys_x,g_sys_y,g_ux0,g_uy0,g_ux1,
      g_uy1,g_local_x,g_local_y,g_fields,g_alpha,g_show_ifb,g_ifb);
    require(g_draw_fb==0 || g_draw_fb==1);
    a.array(g_next_keys,65536);
    for (auto f:{&g_rec_prev,&g_rec_last,&g_rec_cur}) {
        a(f->ewdr,f->ewlr,f->ewrr,f->field,f->scroll);
        a.array(f->vram,sizeof g_vdp1_vram);
        require(f->vram.empty() || f->vram.size()==sizeof g_vdp1_vram);
        a.count(f->draws,4096);
        for (auto& d:f->draws) {
            a(d.sys_x,d.sys_y,d.ux0,d.uy0,d.ux1,d.uy1,d.lx,d.ly);
            a.array(d.cmds,20000);
        }
        // Consume the old draw history for snapshot compatibility only.
        if (a.reading) *f=RecFrame{};
    }
    if (a.reading) {
        g_tex=g_vdp1_vram;
        g_target=g_fb[g_draw_fb];
        g_show_ifb=false;
        g_alpha=0;
        std::fill_n(g_ifb,512*256,0);
    }""",
    "vdp2.cpp": "    a(g_vdp2_vram,g_vdp2_cram,g_vdp2_regs);",
    "sound.cpp": """
    a(g_on,g_samples,g_debt,g_peak_frames);
    // Musashi's data fields precede the host cycle tables and callbacks.
    // Copy only those fields, keeping the live native pointers.
    a.block(ds_m68k_data(),ds_m68k_size());""",
    "scsp.cpp": """
    a(g_sound_ram,g_com,g_timer,g_scieb,g_scipd,g_scilv,g_mcieb,g_mcipd,g_main_line,
      g_samples,g_stack,g_stack_pos,g_dsp,g_noise,g_rbl,g_rbp,g_cpu_level);
    require(g_stack_pos<64 && g_dsp.last_step>=0 && g_dsp.last_step<=128);
    for (auto& s:g_slot) {
        a(s.r,s.active,s.keyed,s.backwards,s.pos,s.eg_state,s.eg_vol,s.ar,s.d1r,s.d2r,
          s.rr,s.dl,s.plfo.phase,s.alfo.phase);
        if (a.reading) compute_lfo(s);
    }""",
}

RESUME_VIDEO = """
// The snapshot is taken after composition, before VBlank-IN is delivered.
// Complete this one raster line and any remaining lines in the same CPU poll.
void snapshot::resume_video() {
    const auto field=std::to_string(g_vblanks);
    if (listed(g_cfg.dump,field)) dump("",g_vblanks);
    if (listed(g_cfg.shots,field)) write_png(g_cfg.out+"/shot-"+field+".png",g_frame);
    checkpoint::loaded();
    host_present(g_frame);
    scu_raise(IRQ_VBLANK_IN);
    scu_frame_event(0);
    host_pace(g_line_abs*(kFrameNs/kLines));
    scu_raise(IRQ_HBLANK_IN);
    scu_line(int(g_line_abs%kLines));
    video_tick(sat_now());
}
"""
