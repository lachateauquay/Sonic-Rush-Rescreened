// ZoneMap_DrawNodeLayer advances all seven clouds, but submits only those
// intersecting the native LCD. Snapshot BAC cells on the emulation thread.
template<class Read>
static void capture_map_clouds(SonicWorldMap& map,uint32_t work,Read read) {
    for(auto& cloud:map.clouds) cloud.count=0;
    if(work>0x023fe000u) return;
    const auto nodes=work+0x674;
    if(read(nodes+0x9a8)!=work+4) return;
    const auto counter=read(nodes+0x131c);
    if(!counter) return;
    for(int i=0;i<7;++i) {
        const auto entry=nodes+0xf94+i*16;
        const auto kind=read(entry+12);
        if(kind>=3) continue;
        const auto sprite=nodes+0x1004+kind*0x48;
        const auto bac=read(sprite+16);
        if(bac<0x02000000u || bac>0x023fffe0u || (read(sprite+8)&65535)!=20+kind) continue;
        const uint64_t address=uint64_t(bac)+read(bac+12)+read(sprite+0x24);
        if(address>0x023ffef0u) continue;
        const auto frame=uint32_t(address);
        const unsigned header=read(frame),count=header&65535;
        auto& cloud=map.clouds[i];
        if(!count || count>cloud.cells.size()/4) continue;
        const auto size=read(entry+8);
        cloud.w=size&65535;
        cloud.h=size>>16;
        const auto x=int32_t(read(entry)),y=int32_t(read(entry+4));
        if(cloud.w>136 || cloud.h>64 || x < -cloud.w-6 || x>654 ||
           y < -cloud.h || y>240) continue;
        // Match the guest's four 60-tick phases and Q12 EaseInterp.
        const int phase=(counter-1+i*240/7)%240;
        const int t=(phase/60&1)?59-phase%60:phase%60;
        const int r=(t*4096+30)/60;
        const int offset=6*(2*r-((r*r+2048)>>12))>>12;
        cloud.x=x+(phase<120?offset:-offset);
        cloud.y=y;
        const auto origin=read(frame+12);
        const auto palette=read(sprite+0x44)&15;
        const auto base=read(sprite+52)-read(0x02072c70);
        if(base>=0x40000) continue;
        if(!bus_debug_copy(9,frame+16,reinterpret_cast<uint8_t*>(cloud.cells.data()),8*count)) continue;
        // Store the base in 32-byte tiles and each cell's tile count.
        // The scanline's 1D mapping stride determines per-cell padding.
        cloud.baseTile=base>>5;
        for(unsigned j=0;j<count;++j) {
            auto* cell=cloud.cells.data()+4*j;
            cell[0]=(cell[0]&0xff00)|((cell[0]-int16_t(origin>>16))&255);
            cell[1]=(cell[1]&0xfe00)|((cell[1]-int16_t(origin))&511);
            cell[2]=((cell[2]+(palette<<12))&0xf000)|0x800|((header&65536)?(cell[2]&1023):0);
            cell[3]=0;
            if(!(header&65536)) {
                const int shape=(cell[0]>>14)*4+(cell[1]>>14);
                if(shape>=12) break;
                cell[3]=(read(0x02072d60+2*shape)&65535)*((cell[0]&0x2000)?2:1);
            }
        }
        cloud.count=count;
    }
}

// Decode the complete moving cell before the native LCD clips it.
// Keep the guest window's vertical mask, including the strip border.
static void capture_map_portrait(const LineJob& job) {
    const auto& u=job.unit[0];
    auto& map=g_sonic_world_maps[job.buffer];
    const int y=job.y;
    map.portraitX[y]=0;
    if(!moving_map_portrait(u) || !job.vram[0]) return;
    const int x=-(int32_t(u.refx_internal[0])>>8);
    const NdsGpu2dWindowState window{u.dispcnt,u.win};
    if(!(nds_gpu2d_window_mask(window,x<0?36:220,y,false)&4)) return;
    BgLine line{};
    decode_extended_line(u,0,2,y,job.palette[0],*job.vram[0],line,x,80);
    map.portraitX[y]=x;
    for(int i=0;i<80;++i) {
        const auto c=line.color[i];
        map.portrait[y*80+i]=(c&0x8000)?to_rgb32(rgb6(c&0x7fff)):0;
    }
}

// Called once on the middle world-map scanline. Keep the native panorama
// for OAM, paths and the 3D player. Sample extra scenery from that same
// frame's tile map, VRAM and palette, without extending the DS tile upload.
static void capture_map_landscape(const LineJob& job,const uint32_t* native) {
    auto& map=g_sonic_world_maps[job.buffer];
    map.landscape_ready=false;
    const auto& u=job.unit[0];
    if(job.world_map!=&map || !job.vram[0] || map.camera_x<0 ||
       u.pa[1]!=256 || u.pd[1]!=256 || u.pb[1] || u.pc[1]) return;
    map.screen_x=map.camera_x;
    map.screen_y=(u.refy_internal[1]>>8)-job.y;
    const unsigned base=((u.bgcnt[3]&0x3cu)<<12)+((u.dispcnt&0x07000000u)>>8);
    const unsigned strength=std::min(16u,unsigned(u.master_bright&31));
    map.corner_ready=false;
    if(job.oam[0]) for(int i=0;i<128;++i) {
        const auto* obj=job.oam[0]+i*8;
        if(!map_corner(view16(obj,0),view16(obj,2),view16(obj,4))) continue;
        Pixel line[256];
        for(int y=0;y<32;++y) {
            render_obj_line(u,0,152+y,line,256,obj,job.palette[0],*job.vram[0],
                            nullptr,false,-1,0,256,1);
            for(int x=0;x<32;++x) {
                const auto& pixel=line[8+x];
                auto color=pixel.color;
                if((u.master_bright>>14)==1) color=brighten(color,strength,0u);
                if((u.master_bright>>14)==2) color=darken(color,strength,15u);
                map.corner[y*32+x]=pixel.valid?to_rgb32(color):0;
            }
        }
        map.corner_ready=true;
        break;
    }
    // Apply the black 3D dimmer or BG3 brightness, matching the native
    // compositor on the extra rows, ignoring the coloured sky gradient.
    const uint32_t quad=job.bg0_3d && native && u.bldcnt==0x1841u &&
        native[5]==native[250] ? native[5] : 0;
    const unsigned shade=(quad&0x003f3f3fu)?0:(quad>>24)&31;
    for(int ty=0;ty<kSonicMapHeight;++ty) for(int tx=0;tx<kSonicMapWidth;++tx) {
        const auto tile=map.entry(tx,ty);
        const unsigned address=base+(tile&1023)*64;
        for(int iy=0;iy<8;++iy) {
            const auto row=bg_view64(*job.vram[0],0,address+8*((tile&2048)?7-iy:iy));
            for(int ix=0;ix<8;++ix) {
                const uint8_t index=row>>(8*((tile&1024)?7-ix:ix));
                const auto raw=index && (u.dispcnt&0x40000000u) ?
                    nds_vram_read_bg_extpal(0,(3u<<13)+((tile>>12)<<9)+2*index,2) :
                    view16(job.palette[0],2*index);
                auto color=rgb6(raw);
                if(shade) color=blend5(0,color,shade);
                else if((u.bldcnt&0xc8)==0xc8) color=darken(color,u.evy);
                else if((u.bldcnt&0xc8)==0x88) color=brighten(color,u.evy);
                if((u.master_bright>>14)==1) color=brighten(color,strength,0u);
                if((u.master_bright>>14)==2) color=darken(color,strength,15u);
                map.landscape[(ty*8+iy)*kSonicMapWidth*8+tx*8+ix]=to_rgb32(color);
            }
        }
    }
    // The native panorama is only 192 rows tall and centered on the LCD.
    // Replay the same OAM into the surrounding map tiles. The native pass
    // still owns the entire overlap, including its BG priorities and Sonic.
    if(job.oam[0] && !(u.dispcnt&0x0600u)) {
        constexpr int pad=96, width=512;
        Pixel line[width];
        const int x0=map.screen_x-pad;
        const int margin=(job.panorama.width-256)/2;
        for(int y=0;y<240;++y) {
            const int sy=y-map.screen_y;
            render_obj_line(u,0,sy,line,width,job.oam[0],job.palette[0],*job.vram[0],
                            nullptr,false,-1,pad,width-pad);
            for(int x=std::max(0,-x0);x<std::min(width,648-x0);++x) {
                if(unsigned(sy)<192 && x>=pad-margin && x<pad+256+margin) continue;
                if(!line[x].valid) continue;
                auto c=line[x].color;
                if((u.master_bright>>14)==1) c=brighten(c,strength,0u);
                if((u.master_bright>>14)==2) c=darken(c,strength,15u);
                map.landscape[y*648+x0+x]=to_rgb32(c);
            }
        }
    }
    if(job.oam[0] && !(u.dispcnt&0x0600u)) for(const auto& submitted:map.clouds) {
        if(!submitted.count) continue;
        auto cloud=submitted;
        const int sx=cloud.x-map.screen_x,sy=cloud.y-map.screen_y;
        if(sx>=-cloud.w && sx<256 && sy>=-cloud.h && sy<192) continue;
        const int shift=(u.dispcnt>>20)&3;
        unsigned tile=cloud.baseTile>>shift;
        for(unsigned j=0;j<cloud.count;++j) {
            auto* cell=cloud.cells.data()+4*j;
            cell[2]=(cell[2]&0xfc00)|((cell[2]+tile)&1023);
            tile+=(cell[3]+(1<<shift)-1)>>shift;
        }
        Pixel line[136];
        for(int y=std::max(0,-cloud.y);y<cloud.h && cloud.y+y<240;++y) {
            render_obj_line(u,0,y,line,cloud.w,reinterpret_cast<const uint8_t*>(cloud.cells.data()),
                            job.palette[0],*job.vram[0],nullptr,false,-1,0,256,cloud.count);
            for(int x=std::max(0,-cloud.x);x<cloud.w && cloud.x+x<648;++x) {
                if(!line[x].valid) continue;
                auto c=line[x].color;
                if(shade) c=blend5(0,c,shade);
                if((u.master_bright>>14)==1) c=brighten(c,strength,0u);
                if((u.master_bright>>14)==2) c=darken(c,strength,15u);
                map.landscape[(cloud.y+y)*648+cloud.x+x]=to_rgb32(c)&0xfdffffffu;
            }
        }
    }
    map.landscape_ready=true;
}
