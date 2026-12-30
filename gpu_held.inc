// Included by VDP1 after command(). P002 holds some dialogue scenes by
// replacing just the first command with END. A state saved at that point
// contains the finished picture and the remaining linked display list.
// Validate the saved list against every visible VDP1 pixel in scratch
// storage. Never run the CPUs, change video registers or flip a buffer.
#ifndef DS_RASTER_TEST
bool gpu::restore_held(){
    if(g_drawing || g_change_pending || (g_reg[TVMR]&3) || g_local_x!=176 || g_local_y!=120 ||
       g_sys_x!=351 || g_sys_y!=239 || vw(0)!=0x8000 || vw(4)!=0xc0 ||
       sx13(vw(12))!=-176 || sx13(vw(14))!=-120 || vw(20)!=176 || vw(22)!=120)return false;
    unsigned addr=vw(2)*8;
    std::array<bool,1024> visited{};
    std::vector<unsigned> list;
    unsigned budget=4*1024*1024;
    while(addr && !(addr&31) && addr<32768 && !visited[addr/32]){
        const auto ctrl=vw(addr);
        if(ctrl==0x8000)break;
        if((ctrl&~0x30u)!=0x1001 && (ctrl&~0x30u)!=0x1002)return false;
        int extent=1;
        for(unsigned axis:{12u,14u}){
            int lo=4096,hi=-4096;
            for(unsigned k=axis;k<28;k+=(ctrl&15)==1?8:4){
                int v=sx13(vw(addr+k));
                lo=std::min(lo,v);hi=std::max(hi,v);
            }
            extent=std::max(extent,hi-lo+1);
        }
        if(extent>1024 || unsigned(extent*extent)>budget)return false;
        budget-=extent*extent;
        visited[addr/32]=true;
        list.push_back(addr);
        addr=vw(addr+2)*8;
    }
    if(list.empty() || !addr || (addr&31) || addr>=32768 || vw(addr)!=0x8000)return false;

    std::vector<uint16_t> scratch(512*256);
    const int front=g_draw_fb^1;
    auto* target=g_target;
    g_target=scratch.data();
    start(front,false);
    recording=true;
    for(auto a:list)command(g_vdp1_vram+a,a);
    g_target=target;
    recording=false;
    for(unsigned y=0;y<240;++y){
        auto* line=scratch.data()+512*y;
        if(!std::equal(line,line+352,g_fb[front]+512*y))return false;
    }
    const bool identical=std::equal(g_fb[front],g_fb[front]+512*256,g_fb[front^1]);
    return finish_held(front,g_tex,g_fb[front],sat_vblanks(),list,identical);
}
#endif
