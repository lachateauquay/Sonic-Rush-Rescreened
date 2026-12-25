static bool mapSpriteSubmitted(int x,int y,int w,int h) {
    return x>=-w && x<256 && y>=-h && y<192;
}

// Read the current animation cell and OBJ allocation without advancing it.
template<class Read>
static void capture_map_sprite(SonicWorldMap::Sprite& spriteOut,uint32_t sprite,Read read) {
    const auto bac=read(sprite+16);
    if(bac<0x02000000u || bac>0x023fffe0u) return;
    const uint64_t address=uint64_t(bac)+read(bac+12)+read(sprite+0x24);
    if(address<bac || address>0x023ffef0u) return;
    const auto frame=uint32_t(address);
    const unsigned header=read(frame),count=header&65535;
    if(!count || count>spriteOut.cells.size()/4 || address+16+count*8>0x02400000u) return;
    const auto origin=read(frame+12);
    const auto palette=read(sprite+0x44)&15;
    const auto base=read(sprite+52)-read(0x02072c70);
    if(base>=0x40000) return;
    if(!bus_debug_copy(9,frame+16,reinterpret_cast<uint8_t*>(spriteOut.cells.data()),8*count)) return;
    // Store the base in 32-byte tiles and each cell's tile count.
    // The scanline's 1D mapping stride determines per-cell padding.
    spriteOut.baseTile=base>>5;
    for(unsigned j=0;j<count;++j) {
        auto* cell=spriteOut.cells.data()+4*j;
        cell[0]=(cell[0]&0xff00)|((cell[0]-int16_t(origin>>16))&255);
        cell[1]=(cell[1]&0xfe00)|((cell[1]-int16_t(origin))&511);
        cell[2]=((cell[2]+(palette<<12))&0xf000)|0x800|((header&65536)?(cell[2]&1023):0);
        cell[3]=0;
        if(!(header&65536)) {
            const int shape=(cell[0]>>14)*4+(cell[1]>>14);
            if(shape>=12) return;
            cell[3]=(read(0x02072d60+2*shape)&65535)*((cell[0]&0x2000)?2:1);
        }
    }
    spriteOut.count=count;
}

template<class Read>
static void capture_map_dialogue_objects(SonicWorldMap& map,uint32_t nodes,Read read) {
    constexpr uint32_t talkDemoId=0x022c4da0, talkDemoTask=0x022c4da4;
    const auto talk=read(talkDemoTask);
    if(talk<0x02000000 || talk>0x023fffe4 || (read(talk+0x14)&1)) return;

    // Cream's house is the southern node. Its lower cells extend past
    // the LCD even though the map canvas continues below that boundary.
    if((read(talkDemoId)&65535)==26) {
        const auto node=nodes+16*16;
        if(read(node+8)==12 && !read(node+12) &&
           read(node)<menu::mapWorldWidth && read(node+4)<menu::mapWorldRows) {
            auto& house=map.dialogueHouse;
            house.x=read(node);
            house.y=read(node+4);
            capture_map_sprite(house,nodes+0x9ac+0x48*12,read);
        }
    }

    constexpr uint32_t rocksMain=0x02061701;
    const auto tail=read(0x022b4580);
    auto task=read(0x022b457c);
    for(int i=0;i<256 && task!=tail && task>=0x02000000 && task<=0x023fffe4;++i,task=read(task+4)) {
        if(read(task+8)!=rocksMain || (read(task+0x14)&1)) continue;
        const auto work=read(task+16);
        if(work<0x02000000 || work>0x023ffea0 || !read(work+0xc) || read(work+0xc)>=120) break;
        std::array<SonicWorldMap::Sprite,2> cells{};
        for(unsigned j=0;j<cells.size();++j) {
            const auto animator=work+0x10+0x48*j;
            if((read(animator+0x2c)&0x84000)==0x4000)
                capture_map_sprite(cells[j],animator,read);
        }
        for(unsigned j=0;j<map.debris.size();++j) {
            const auto type=read(work+0x158+(j&~3u))>>(8*(j&3))&255u;
            if(type>=cells.size()) continue;
            auto& rock=map.debris[j];
            rock=cells[type];
            rock.x=int32_t(read(work+0xc8+8*j))>>8;
            rock.y=int32_t(read(work+0xcc+8*j))>>8;
        }
        break;
    }
}

// ZoneMap_DrawNodeLayer advances all seven clouds, but submits only those
// intersecting the native LCD. Snapshot BAC cells on the emulation thread.
template<class Read>
static void capture_map_sprites(SonicWorldMap& map,uint32_t work,Read read) {
    for(auto& cloud:map.clouds) cloud.count=0;
    for(auto& label:map.labels) label.count=0;
    map.dialogueHouse.count=0;
    for(auto& rock:map.debris) rock.count=0;
    map.propCount=0;
    map.completeScenery=false;
    if(work>0x023fe000u) return;
    const auto nodes=work+0x674;
    if(read(nodes+0x9a8)!=work+4) return;
    const auto counter=read(nodes+0x131c);
    if(!counter) return;
    capture_map_dialogue_objects(map,nodes,read);
    map.completeScenery=viewportArt().mapReady;
    using Kind=SonicWorldMap::MapKind;
    auto add=[&](int x,int y,unsigned animation,Kind kind,int w,int h) {
        if(animation<32 && x>=-136 && x<784 && y>=-64 && y<304 &&
           map.propCount<map.props.size())
            map.props[map.propCount++]={x,y,uint8_t(animation),uint8_t(w),uint8_t(h),kind};
    };
    // USA DrawNodeIcons skips each label completely behind the DS window.
    // The label is static while culled. Sample its existing animator.
    for(unsigned i=0;i<map.labels.size();++i) {
        const auto index=read(0x023162f8+4*i);
        if(index>=17) continue;
        const auto point=nodes+16*index;
        if(read(point+12) || read(point)>menu::mapWorldWidth || read(point+4)>menu::mapWorldRows)
            continue;
        if(map.completeScenery) {
            add(int(read(point))-28,int(read(point+4))+7,23+i,Kind::Label,56,16);
            continue;
        }
        auto& label=map.labels[i];
        label.x=int(read(point))-28;
        label.y=int(read(point+4))+7;
        label.w=56;
        label.h=16;
        capture_map_sprite(label,nodes+0x10dc+0x48*i,read);
    }
    if(map.completeScenery) {
        for(unsigned i=0;i<17;++i) {
            const auto point=nodes+16*i;
            const auto type=read(point+12);
            const int x=int32_t(read(point)),y=int32_t(read(point+4));
            unsigned sprite=read(point+8);
            if(menu::unusedMapNode(x,y,sprite)) continue;
            if(type==1 || type==3) sprite=19;
            else if(type==2) sprite=0;
            else if(type!=0 || sprite>=20) continue;
            const auto animation=read(nodes+0x9ac+0x48*sprite+8)&65535;
            // TalkDemo 26 restores the house and its live debris with OBJ.
            if(animation!=12 || !map.dialogueHouse.count)
                add(x,y,animation,Kind::Landmark,32,32);
            if(type==0 && (i==4 || i==5 || (i>=9 && i<=11)))
                add(x,y,19,Kind::Landmark,32,32);
        }
        for(unsigned i=0;i<22;++i) {
            const auto group=nodes+17*16+i*100;
            const auto count=read(group);
            if(count>8) continue;
            for(unsigned dot=0;dot<count;++dot) {
                const auto type=read(group+4+4*dot);
                if(type>1) continue;
                const auto point=group+36+8*dot;
                add(int32_t(read(point)),int32_t(read(point+4)),type,Kind::Dot,8,8);
            }
        }
    }
    for(int i=0;i<7;++i) {
        const auto entry=nodes+0xf94+i*16;
        const auto kind=read(entry+12);
        if(kind>=3) continue;
        const auto sprite=nodes+0x1004+kind*0x48;
        if((read(sprite+8)&65535)!=20+kind) continue;
        auto& cloud=map.clouds[i];
        const auto size=read(entry+8);
        cloud.w=size&65535;
        cloud.h=size>>16;
        const auto x=int32_t(read(entry)),y=int32_t(read(entry+4));
        // A cloud can start above or left of the map and still overlap it.
        // Keep the signed anchor for the native-to-extended handoff.
        if(cloud.w>136 || cloud.h>64 || x < -cloud.w-6 || x>menu::mapWorldWidth+6 ||
           y < -cloud.h || y>menu::mapWorldRows) continue;
        // Match the guest's four 60-tick phases and Q12 EaseInterp.
        const int phase=(counter-1+i*240/7)%240;
        const int t=(phase/60&1)?59-phase%60:phase%60;
        const int r=(t*4096+30)/60;
        const int offset=6*(2*r-((r*r+2048)>>12))>>12;
        if(map.completeScenery) {
            add(x+(phase<120?offset:-offset),y,20+kind,Kind::Cloud,cloud.w,cloud.h);
            continue;
        }
        cloud.x=x+(phase<120?offset:-offset);
        cloud.y=y;
        capture_map_sprite(cloud,sprite,read);
    }
}

static void render_missing_map_props(const SonicWorldMap& map,int y,int cameraY,
                                     Pixel* out,int width,int left) {
    if(!map.completeScenery || map.camera_x<0 || unsigned(y)>=menu::mapWorldRows) return;
    const auto [begin,end]=menu::clipMapSpan(-left,menu::mapWorldWidth,width);
    const auto& art=viewportArt();
    for(size_t i=0;i<map.propCount;++i) {
        const auto& prop=map.props[i];
        const auto& frame=art.frames[art.mapFrames[prop.animation]];
        const int row=y-prop.y-frame.y;
        const int x=prop.x+frame.x-left;
        if(unsigned(row)>=unsigned(frame.h) || x>=end || x+frame.w<=begin) continue;
        const int sx=prop.x-map.camera_x,sy=prop.y-cameraY;
        using Kind=SonicWorldMap::MapKind;
        const bool centered=prop.kind==Kind::Landmark || prop.kind==Kind::Dot;
        // Match ZoneMap_DrawNodeLayer's actual submission bounds. Art
        // outside those bounds still belongs to the expanded map.
        if(sx>=-prop.w && sx<256+(centered?prop.w:0) &&
           sy>=-prop.h && sy<192+(centered?prop.h:0)) continue;
        for(int px=std::max(begin,x);px<std::min(end,x+frame.w);++px) {
            const uint32_t color=frame.colors[row*frame.w+px-x];
            auto& dst=out[px];
            if((color>>31) && (!dst.valid || frame.priority<dst.priority))
                dst=Pixel{color&0x003f3f3f,16,0,frame.priority,0,true};
        }
    }
}

// The original pass owns every submitted cell. Decode only the omitted
// cells, using signed task positions before OAM's coordinate wrap.
static void render_map_dialogue_objects(const SonicWorldMap& map,const Unit& u,int y,Pixel* out,
                                        int width,int origin,const uint8_t* palette,
                                        const NdsVramRendererView& vram,bool outsideRows) {
    const int worldY=u.refy_internal[1]>>8;
    if(map.camera_x<0) return;
    const auto [begin,end]=menu::clipMapSpan(origin-map.camera_x,menu::mapWorldWidth,width);
    const bool insideRow=unsigned(worldY)<menu::mapWorldRows;
    if(!outsideRows && u.pa[1]==256 && u.pd[1]==256 && !u.pb[1] && !u.pc[1]) {
        // The panoramic OAM output extends past the map near the atlas edges.
        // Trim that world layer before resolving BG priorities. The map HUD
        // and the selector are composed by the frontend on their own grids.
        std::fill(out,out+(insideRow?begin:width),Pixel{});
        if(insideRow) std::fill(out+end,out+width,Pixel{});
    }
    if(!insideRow) return;
    if(!outsideRows && (u.dispcnt&0x1000u))
        render_missing_map_props(map,worldY,worldY-y,out,width,map.camera_x-origin);
    const auto draw=[&](const SonicWorldMap::Sprite& sprite,int x,int top,bool guestCulled,unsigned priority) {
        if(!sprite.count) return;
        const unsigned shift=(u.dispcnt>>20)&3;
        unsigned tile=sprite.baseTile>>shift;
        constexpr int sizes[3][4][2]={
            {{8,8},{16,16},{32,32},{64,64}},
            {{16,8},{32,8},{32,16},{64,32}},
            {{8,16},{8,32},{16,32},{32,64}}
        };
        for(unsigned j=0;j<sprite.count;++j) {
            const auto* cell=sprite.cells.data()+4*j;
            const unsigned shape=cell[0]>>14,size=cell[1]>>14;
            if(shape>=3) break;
            const auto [w,h]=sizes[shape][size];
            const int sx=x+((int(cell[1])+256)&511)-256;
            const int sy=top+((int(cell[0])+128)&255)-128;
            const auto tileIndex=(cell[2]+tile)&1023;
            tile+=(cell[3]+(1<<shift)-1)>>shift;
            const bool nativeCell=sx+w>0 && sx<256 && sy+h>0 && sy<192;
            if((!guestCulled && nativeCell && !outsideRows) || y<sy || y>=sy+h) continue;
            const int dest=sx+origin;
            if(dest>=end || dest+w<=begin) continue;
            // A local rectangle requires neither affine group data nor
            // wrapped screen coordinates.
            const uint16_t oam[]{uint16_t(cell[0]&0xfc00),uint16_t(cell[1]&0xfe00),
                uint16_t((cell[2]&0xf000)|(priority<<10)|tileIndex),0};
            Pixel line[64];
            render_obj_line(u,0,y-sy,line,w,reinterpret_cast<const uint8_t*>(oam),palette,vram,
                            nullptr,false,-1,0,256,1);
            for(int px=std::max(begin,dest);px<std::min(end,dest+w);++px) {
                const auto& pixel=line[px-dest];
                if(pixel.valid && (!out[px].valid || pixel.priority<=out[px].priority))
                    out[px]=pixel;
            }
        }
    };
    const auto& house=map.dialogueHouse;
    const int houseX=house.x-map.camera_x;
    const int houseY=house.y-worldY+y;
    const bool houseCulled=houseX < -32 || houseX>=288 || houseY < -32 || houseY>=224;
    if(houseCulled || outsideRows) draw(house,houseX,houseY,houseCulled,3);
    for(const auto& rock:map.debris) draw(rock,rock.x,rock.y,false,0);
}

// Decode the complete moving cell before the native LCD clips it.
// Keep the guest window's vertical mask, including the strip border.
static bool capture_map_portrait(const LineJob& job) {
    const auto& u=job.unit[0];
    auto& map=g_sonic_world_maps[job.buffer];
    const int y=job.y;
    map.portraitX[y]=noMapPortrait;
    if(!map_dialogue_portrait(u) || !job.vram[0]) return false;
    const int x=-(int32_t(u.refx_internal[0])>>8);
    const NdsGpu2dWindowState window{u.dispcnt,u.win};
    if(!(nds_gpu2d_window_mask(window,std::clamp(x+40,36,220),y,false)&4)) return false;
    BgLine line{};
    decode_extended_line(u,0,2,y,job.palette[0],*job.vram[0],line,x,80);
    map.portraitX[y]=x;
    for(int i=0;i<80;++i) {
        const auto c=line.color[i];
        map.portrait[y*80+i]=(c&0x8000)?to_rgb32(rgb6(c&0x7fff)):0;
    }
    return true;
}

// Called once on the middle world-map scanline. Keep the native panorama
// for OAM, paths and the 3D player. Sample extra scenery from that same
// frame's tile map, VRAM and palette, without extending the DS tile upload.
static void capture_map_landscape(const LineJob& job,const uint32_t* native) {
    auto& map=g_sonic_world_maps[job.buffer];
    map.landscape_ready=false;
    const auto& u=job.unit[0];
    constexpr int worldWidth=kSonicMapWidth*8,worldRows=kSonicMapHeight*8;
    static_assert(worldWidth==menu::mapWorldWidth && worldRows==menu::mapWorldRows);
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
    // Dialogue selects both BG3 and OBJ for brightness decrease. Outside
    // the native rows, replayed sprites bypass the scanline compositor.
    const auto dimObject=[&](uint32_t color) {
        return (u.bldcnt&0xd8)==0xd8 ? darken(color,u.evy) : color;
    };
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
        const auto [begin,end]=menu::clipMapSpan(-x0,worldWidth,width);
        const int margin=(job.panorama.width-256)/2;
        for(int y=0;y<worldRows;++y) {
            const int sy=y-map.screen_y;
            render_obj_line(u,0,sy,line,width,job.oam[0],job.palette[0],*job.vram[0],
                            nullptr,false,-1,pad,width-pad);
            for(int x=begin;x<end;++x) {
                if(unsigned(sy)<192 && x>=pad-margin && x<pad+256+margin) continue;
                if(!line[x].valid) continue;
                auto c=dimObject(line[x].color);
                if((u.master_bright>>14)==1) c=brighten(c,strength,0u);
                if((u.master_bright>>14)==2) c=darken(c,strength,15u);
                map.landscape[y*worldWidth+x0+x]=to_rgb32(c);
            }
        }
    }
    const bool dialogueParts=map.dialogueHouse.count || std::any_of(map.debris.begin(),map.debris.end(),
                                                   [](const auto& rock){ return rock.count!=0; });
    const bool scenery=map.completeScenery && (u.dispcnt&0x1000u);
    if(dialogueParts || scenery) {
        const int begin=map.camera_x-(job.panorama.width-256)/2;
        const int end=begin+job.panorama.width;
        for(int y=0;y<worldRows;++y) {
            const int sy=y-map.screen_y;
            const bool lcdRow=unsigned(sy)<192;
            if(lcdRow && !scenery) continue;
            Pixel line[worldWidth]{};
            if(scenery) render_missing_map_props(map,y,map.screen_y,line,worldWidth,0);
            if(dialogueParts && !lcdRow) {
                auto sample=u;
                sample.refy_internal[1]=y*256;
                render_map_dialogue_objects(map,sample,sy,line,worldWidth,map.camera_x,
                                            job.palette[0],*job.vram[0],true);
            }
            for(int x=0;x<worldWidth;++x) {
                // The per-line panorama already composites these with OBJ
                // priorities, the avatar and any dialogue layers.
                if(!line[x].valid || (lcdRow && x>=begin && x<end)) continue;
                auto c=dimObject(line[x].color);
                if(shade) c=blend5(0,c,shade);
                if((u.master_bright>>14)==1) c=brighten(c,strength,0u);
                if((u.master_bright>>14)==2) c=darken(c,strength,15u);
                map.landscape[y*worldWidth+x]=to_rgb32(c);
            }
        }
    }
    const auto drawCulled=[&](const auto& submitted) {
        if(!submitted.count) return;
        auto cloud=submitted;
        const int sx=cloud.x-map.screen_x,sy=cloud.y-map.screen_y;
        if(mapSpriteSubmitted(sx,sy,cloud.w,cloud.h)) return;
        const int shift=(u.dispcnt>>20)&3;
        unsigned tile=cloud.baseTile>>shift;
        for(unsigned j=0;j<cloud.count;++j) {
            auto* cell=cloud.cells.data()+4*j;
            cell[2]=(cell[2]&0xfc00)|((cell[2]+tile)&1023);
            tile+=(cell[3]+(1<<shift)-1)>>shift;
        }
        Pixel line[136];
        const auto [left,right]=menu::clipMapSpan(cloud.x,cloud.w,worldWidth);
        const auto [top,bottom]=menu::clipMapSpan(cloud.y,cloud.h,worldRows);
        if(left==right || top==bottom) return;
        for(int y=top;y<bottom;++y) {
            render_obj_line(u,0,y-cloud.y,line,cloud.w,reinterpret_cast<const uint8_t*>(cloud.cells.data()),
                            job.palette[0],*job.vram[0],nullptr,false,-1,0,256,cloud.count);
            for(int x=left;x<right;++x) {
                const auto& pixel=line[x-cloud.x];
                if(!pixel.valid) continue;
                auto c=dimObject(pixel.color);
                if(shade) c=blend5(0,c,shade);
                if((u.master_bright>>14)==1) c=brighten(c,strength,0u);
                if((u.master_bright>>14)==2) c=darken(c,strength,15u);
                map.landscape[y*worldWidth+x]=to_rgb32(c)&0xfdffffffu;
            }
        }
    };
    if(job.oam[0] && !(u.dispcnt&0x0600u)) {
        for(const auto& label:map.labels) drawCulled(label);
        for(const auto& cloud:map.clouds) drawCulled(cloud);
    }
    map.landscape_ready=true;
}
