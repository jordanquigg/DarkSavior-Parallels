
// Only one SH-2 runs at a time. The other is suspended in its idle read or at
// the end of a poll, with all guest registers and resume points already saved.
void snapshot::restart_slave() {
    if (g_slave_on) {
        g_slave_thread=true;
        std::thread(slave_main).detach();
    }
}

void resume::finish_poll(SH2Context& c) {
    if (c.cpu) {
        // The first hand-off to the restored slave has already happened.
        if (pending(c)) invalid();
        return;
    }
    if (pending(c)) {
        // The poll was inside interrupt delivery. Its handler has its own
        // generated frames and can itself have yielded in a nested interrupt.
        auto marker=take(c,0,0);
        if (marker.pc>=ds_interrupts.size()) invalid();
        auto irq=ds_interrupts[marker.pc];
        {
            Active boundary(c,marker);
            enter(c);
        }
        if (ds_interrupts.size()!=marker.pc+1 || c.pc!=(irq.bios ? 0xFFFFFFE8u : kIntPC)) invalid();
        if (irq.bios) scu_set_mask(irq.mask);
        auto budget=c.budget;
        c=irq.saved;
        c.budget=budget;
        g_irq_active=irq.outer;
        ds_until=irq.until;
        ds_interrupts.pop_back();
    } else {
        if (!checkpoint::loading) invalid();
        snapshot::resume_video();
        ds_after_video();
    }
    // Finish scu_deliver and the remainder of advance, without advancing a
    // second CPU budget. Polls may have been split at a horizontal blank.
    const auto end=ds_until;
    scu_deliver(c);
    while (g_vtime<end) {
        g_vtime=std::min(end,video_next_line(g_vtime));
        master_poll_devices();
        scu_deliver(c);
    }
}
