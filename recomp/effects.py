"""Apply the optional Android DS color compositor to the generated runner."""
from pathlib import Path


def patch_effects(runner):
    path = runner / "src/gpu2d.cpp"
    base = path.with_suffix(".original")
    if not base.exists():
        base.write_bytes(path.read_bytes())
    text = base.read_text(encoding="utf8")

    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError(old)
        text = text.replace(old, new)

    # Preserve the owner of each resolved pixel so the Android carousel
    # can position the scrolling name, portrait and backing independently.
    replace("options_front ? alpha.data() : nullptr, 0x13u,",
            "(options_front || frame.mode == NdsSonicPanorama::CharacterArt || map_panel) ? alpha.data() : nullptr, 0x13u,")
    # The special intro fades with a translucent full-screen 3D quad.
    # Only opaque runner pixels should survive the prompt removal.
    replace("foreground_mask[x] = ((top.target", """foreground_mask[x] =
                foreground_layers == 0x40 ? (top.alpha5 == 31 ? 0xffffffffu : 0u) :
                panorama == NdsSonicPanorama::WorldMap ?
                unsigned(top.target==4 || (top.target==16 && below.target==4)) :
                panorama == NdsSonicPanorama::CharacterArt ?
                (top.target | ((top.target == 4 ? top.color : below.target == 4 ? below.color : 0u)
                    & 0x20u ? 0x80u : 0u)) :
                // Main menu Back is a square 32x32 OBJ. The sliding items
                // are pairs of 64x32 OBJs crossing the same coordinates.
                (foreground_layers & 0x80) && top.target==16 &&
                (oam[8*top.slot+1]&0xc0)==0 && (oam[8*top.slot+3]&0xc0)==0x80
                    ? 0xfeffffffu :
                ((top.target""")
    replace("dst[x] = options_front && !alpha[x + crop] ? 0u : to_rgb32(color);",
            """dst[x] = options_front && !alpha[x + crop] ? 0u : to_rgb32(color);
        if (map_panel && alpha[x+crop])
            dst[x]=(dst[x]&0xffffffu)|0xfe000000u;
        if (frame.mode == NdsSonicPanorama::CharacterArt)
            dst[x] = (dst[x] & 0xffffffu) | (alpha[x + crop] << 24);""")

    # The guest submits node OAM a frame behind the BG3 scroll request.
    # Pin the navigation panorama to the camera used to place node OAM.
    # Preserve native sampling during camera cuts and invalid windows.
    replace("    int first_column = 0;", """    int first_column = 0;
    std::array<uint32_t, kSonicMapWidth*8*kSonicMapHeight*8> landscape{};
    std::array<uint32_t,32*32> corner{};
    bool corner_ready=false;
    std::array<int,192> portraitX{};
    std::array<uint32_t,80*192> portrait{};
    int screen_x=0, screen_y=0;
    bool landscape_ready=false;
    struct Cloud {
        int x=0,y=0,w=0,h=0;
        unsigned count=0,baseTile=0;
        std::array<uint16_t,4*32> cells{};
    };
    std::array<Cloud,7> clouds{};
    int camera_x = -1, submitted_x = -1;""")
    replace("    map.first_column = std::max(0, int(camera_x / 8u) - 1);",
            """    map.first_column = std::max(0, int(camera_x / 8u) - 1);
    capture_map_clouds(map,work,read_word);
    const auto previous_x = g_sonic_world_maps[g_front].submitted_x;
    map.submitted_x = g_sonic_world_map_hud_enabled ? int(camera_x) : -1;
    map.camera_x = map.submitted_x >= 0 && previous_x >= 0 &&
        std::abs(previous_x - map.submitted_x) < 16 ? previous_x : -1;""")
    replace("    int64_t scaled_x = int64_t{line_x} * kSonicAffineFraction + step_x * stage_crop;",
            """    if (world_map && world_map->camera_x >= 0 && u.pa[affine] == 256)
        line_x = (world_map->camera_x - world_map->first_column * 8) * 256;
    int64_t scaled_x = int64_t{line_x} * kSonicAffineFraction + step_x * stage_crop;""")

    # Keep the map extension in the same presentation buffer as BG3/OAM.
    replace("void render_sonic_panorama_line(", '#include "map_landscape.inc"\nvoid render_sonic_panorama_line(')
    replace("    std::array<uint32_t, kMaxAdaptiveWidth> alpha{};\n    compose_line6(engine, job.y,",
            """    if(!engine && frame.mode==NdsSonicPanorama::WorldMap)
        capture_map_portrait(job);
    const bool map_panel=!engine && frame.mode==NdsSonicPanorama::WorldMap &&
        (u.dispcnt&0x407u)==0x403u && (u.bgcnt[2]&0x7fbcu)==0x0484u;
    if(!engine && job.y==96 && frame.mode==NdsSonicPanorama::WorldMap)
        capture_map_landscape(job,line3d?line3d+(width-256)/2:nullptr);
    // The panel is moved over a saved map that already contains the player.
    // Resolve its BG2 and OBJ pixels without the native 3D model occluding them.
    if(map_panel) line3d=nullptr;
    std::array<uint32_t, kMaxAdaptiveWidth> alpha{};
    compose_line6(engine, job.y,""")
    replace("void nds_gpu2d_set_sonic_world_map(uint32_t work) {",
            """void nds_gpu2d_set_sonic_world_map(uint32_t work) {
    g_sonic_world_maps[g_front ^ 1].landscape_ready=false;""")
    replace("NdsSonicWorldMapHud nds_gpu2d_sonic_world_map_hud() {", """
const uint32_t* android_map_portrait(int y,int& x) {
    const auto& map=g_sonic_world_maps[g_front];
    x=map.portraitX[y];
    return x ? map.portrait.data()+y*80 : nullptr;
}
const uint32_t* android_map_landscape(int& x,int& y,const uint32_t*& corner) {
    const auto& map=g_sonic_world_maps[g_front];
    if(!map.landscape_ready) return nullptr;
    corner=map.corner_ready?map.corner.data():nullptr;
    x=map.screen_x;
    y=map.screen_y;
    return map.landscape.data();
}
NdsSonicWorldMapHud nds_gpu2d_sonic_world_map_hud() {""")
    # ZoneMap_DrawAlphaGradient shades the top of the native LCD. Drop
    # only pixels matching its coloured quad. The map character shares
    # the same 3D scanlines near the house. Keep the black dialogue dimmer.
    replace("const uint32_t c3 = extend_map_tint ? map_tint : line3d[x];",
            """const bool gradient = map_tint && (map_tint & 0x003f3f3fu);
            const uint32_t sample = extend_map_tint ? map_tint : line3d[x];
            const uint32_t c3 = gradient && sample == map_tint ? 0u : sample;""")

    # Preserve the upper LCD's two halves on the stats plane. Keep BG0
    # independent so the guide's speech can move below the map.
    replace("        if (map_hud) {\n            auto& frame", """        if (map_hud) {
            // These layers now share the main engine's map canvas and fade.
            const auto master = job.unit[0].master_bright;
            const auto strength = std::min(16u, unsigned(master & 31));
            const auto map_bright = [&](uint32_t color) {
                if ((master >> 14) == 1) return brighten(color, strength, 0u);
                if ((master >> 14) == 2) return darken(color, strength, 15u);
                return color;
            };
            auto& frame""")
    replace("const auto art = text & 0x8000u ? text : portrait;",
            "const auto art = text;")
    replace("guide[x] = art & 0x8000u ? to_rgb32(bright(",
            "guide[x] = art & 0x8000u ? to_rgb32(map_bright(")
    replace("stats[x] = to_rgb32(bright(color));", "stats[x] = to_rgb32(map_bright(color));")
    replace("stats[x] = 0u;", """stats[x] = 0u;
                if (x >= 128) {
                    if(!(portrait & 0x8000u)) continue;
                    const auto panel = portrait;
                    stats[x] = to_rgb32(map_bright(rgb6(static_cast<uint16_t>(panel))));
                }""")

    mark = 'uint8_t alpha5 = 0; // 3D-layer pixel: its 5-bit alpha 1..31 (0 = not 3D)'
    replace(mark, mark+'\n    uint8_t hud=0;\n    bool managed=false;\n    uint8_t slot=0;')
    mark = '            const bool left_hud = hud_meter || hud_counter;'
    replace(mark, mark+"""
            // Classify whole sprites before clipping or affine expansion.
            uint8_t anchor=0;
            const bool worldPrompt=managed && managed[n]==5;
            if(worldPrompt) anchor=0; // SwingSky overlaps the timer at its apex
            else if(managed && managed[n]==2) anchor=8; // bottom-centre reward
            else if(managed && managed[n]==3) anchor=3; // title card Go!
            else if(managed && managed[n]==6) anchor=9; // Demo Play
            else if(managed && managed[n]==7) anchor=10; // Press Start
            else if(managed && managed[n]==4) anchor=7; // enemy room label and digits
            else if(priority==0 && (a2>>12)==1) {
                // Hud_DrawTensionGauge stacks 32x8 strips up from y=170.
                // The last unscaled strip overlaps the lives counter's Y band.
                if(w==32 && h==8 && std::abs(hud_x-1)<=8 && hud_y>=18 && hud_y<170) anchor=5;
                else if(hud_y<18) anchor=hud_x<64 ? 2 : hud_x<192 ? 3 : 4;
                else if(hud_x<64) anchor=hud_y>=162 ? 6 : 5;
                else if(pause_hud && hud_x<192) anchor=7; // centered dialog
            }
""")
    for obj in ('Pixel p{0,0x10u,alpha,static_cast<uint8_t>(priority),0,true};',
                'Pixel p{rgb6(color), 0x10u, alpha,\n                        static_cast<uint8_t>(priority), 0, true};'):
        replace(obj, obj+'\n                p.hud=anchor;\n                p.managed=managed && managed[n] && !worldPrompt; p.slot=n;')
    mark = 'void render_engine_line(LineJob& job, int engine, LineScratch& sc) {'
    replace(mark, '#include "' + Path('recomp/world.inc').resolve().as_posix() + '"\n' + mark + """
    auto& world=worlds[job.buffer];
    if(engine==0 && margins::tracePlayer() && margins::visiblePlayer.valid) {
        const auto& p=margins::visiblePlayer;
        static int area=0,sumX=0,sumY=0;
        if(job.y==0) area=sumX=sumY=0;
        if(job.line3d && std::abs(job.y-p.screen[1])<32) {
            for(int x=std::max(0,p.screen[0]-30);x<std::min(256,p.screen[0]+30);++x) {
                const auto c=job.line3d[x];
                const int r=c&63,g=(c>>8)&63,b=(c>>16)&63;
                if((c&0x1f000000) && b>r+10 && b>g+8) {
                    ++area;
                    sumX+=x;
                    sumY+=job.y;
                }
            }
        }
        if(job.y==191)
            fprintf(stderr,"motion native %u %d %d %d %d %d %d %d %d %d %d\\n",p.clock,
                    p.position[0],p.position[1],p.screen[0],p.screen[1],p.origin[0],p.origin[1],
                    job.screen[0],area,sumX,sumY);
    }
    if(world.width && engine==0) world.paintProjectedLine(job);
    int lcd=job.screen[engine];
    sc.actor=world.width ? world.mask[lcd][job.y] : nullptr;
    if(world.width) world.engineByRow[lcd][job.y]=engine;
    int row=job.y+world.dy[engine];
    sc.worldRow=world.width && row>=0 && row<world.height ?
        world.pixels+row*world.width : nullptr;
    sc.worldX=world.dx[engine];
    sc.worldWidth=world.width;
    sc.pauseHud=world.width && world.pauseSprites;
    sc.projected3D=world.width && world.projected3D;
    sc.worldLayers=sc.worldRow && (world.stableDecorations || sc.projected3D)
        ? world.layers+row*world.width : nullptr;
    // HUD anchors belong to the whole LCD sprite. A scanline outside
    // the camera still contributes to a relocated reward or Go! prompt.
    sc.managed=world.width && world.stableDecorations ? world.nativeSkip[engine] : nullptr;
    sc.demoRow=false;
    if(!world.width && world.bossDemo) {
        sc.managed=world.nativeSkip[engine];
        sc.demoRow=engine==0 && world.demoRow(job,sc.actors);
    }
    sc.traceOwners=sc.worldLayers && !world.traceOwners.empty()
        ? world.traceOwners.data()+row*world.width : nullptr;
""")
    # Fill the expanded background while the GPU finishes this frame. All
    # latch calls are on the emulation thread, before any 2D worker dispatch.
    replace('void latch_line(int y, LineJob& job) {',
            'void latch_line(int y, LineJob& job, bool inline_world=false) {')
    replace('        latch_line(y, g_latch_job);', '        latch_line(y, g_latch_job,true);')
    replace('    latch_line(y, job);', '''    latch_line(y, job, true);
    prepare_dependencies(job);''')
    replace('    const unsigned n = g_worker_count ? g_worker_count : 1u;',
            '''    g_capture_apply_index = 0; // new ring starts at zero
    const unsigned n = g_worker_count ? g_worker_count : 1u;''')
    mark='void render_line_job(LineJob& job, LineScratch& sc) {'
    replace(mark, '''// A frame drains before the next y=0. Only lines touching
// the same world row require ordering. Claims are FIFO, so dependencies
// always point to a job which has already been claimed.
struct alignas(64) RowFence {
    std::atomic<bool> ready{false};
    int prior[3];
};
RowFence fences[192];
void prepare_dependencies(const LineJob& job) {
    auto& f=fences[job.y];
    f.ready.store(false,std::memory_order_relaxed);
    std::fill_n(f.prior,3,-1);
    const auto& w=worlds[job.buffer];
    if(margins::tracePlayer()) { f.prior[0]=job.y-1; return; }
    if(!w.width) return;
    static std::vector<int> last;
    if(!job.y) last.assign(w.height,-1);
    int count=0;
    for(int offset:{w.dy[0],w.dy[1],w.projectionY}) {
        int row=job.y+offset;
        if(unsigned(row)>=last.size() || last[row]==job.y) continue;
        f.prior[count++]=last[row];
        last[row]=job.y;
    }
}
''' + mark)
    mark='void worker_main(Pool* pool, LineScratch* sc) {'
    replace(mark, '''void render_ordered(LineJob& job,LineScratch& sc) {
    auto& f=fences[job.y];
    for(int dep:f.prior)
        if(dep>=0) while(!fences[dep].ready.load(std::memory_order_acquire))
            std::this_thread::yield();
    render_line_job(job,sc);
    f.ready.store(true,std::memory_order_release);
}
''' + mark)
    for index in ('index','c'):
        prefix='render_line_job(pool->jobs['+index+' % kJobSlots]'
        replace(prefix,prefix.replace('render_line_job','render_ordered'))
    replace('    ++g_threaded_lines;\n    pool->work_cv.notify_one();',
            '''    ++g_threaded_lines;
    if ((y & 7) == 7) pool->work_cv.notify_all();''')
    mark = '    // The 3D line and the wide-3D snapshot'
    replace(mark, """    if (!y && inline_world) worlds[job.buffer].begin(job,world_request);
    if (!y) android_finish_scanout();
""" + mark)
    # Android can widen the 2D map while keeping GPU3D at native width.
    # Use a centered, transparent 3D line at the panorama's width.
    replace("""    const int width = nds_gpu3d_output_width();
    const int crop = (width - frame.width) / 2;
    auto* dst = g_sonic_panorama_pixels""","""    const int raster_width = nds_gpu3d_output_width();
    const int width = std::max(raster_width,int(frame.width));
    const int crop = (width - frame.width) / 2;
    auto* dst = g_sonic_panorama_pixels""")
    replace("""    const auto* line3d = bg0 ? g_wide_3d_frame[job.buffer].data() + job.y * width : nullptr;""","""    const uint32_t* line3d = nullptr;
    std::array<uint32_t,kMaxAdaptiveWidth> centered{};
    if(bg0 && raster_width==width && raster_width>256)
        line3d=g_wide_3d_frame[job.buffer].data()+job.y*raster_width;
    else if(bg0 && job.line3d) {
        std::copy_n(job.line3d,256,centered.data()+(width-256)/2);
        line3d=centered.data();
    }""")
    replace('if (menu || map_hud || line_general_path','if (sc.actor || world.bossDemo || menu || map_hud || line_general_path')
    replace('int map_right = 256) {',
            'int map_right = 256, int slots = 128, Pixel* actors = nullptr, bool pause_hud = false, '
            'const uint8_t* managed = nullptr, int results_shift = 0, bool mapControl = false) {')
    mark = '    int object_origin = 0;'
    replace(mark, '''    // Split the extra space between the outer margins and the two columns.
    const int results_shift = panorama == NdsSonicPanorama::Results ? (visible_width-256)/4 : 0;
    const int model_shift = results_shift ? results_shift + margins::resultsInset - margins::resultsSlide : 0;
''' + mark)
    mark = '            if (output_sx <= -output_bw || output_sx >= out_width) continue;'
    replace(mark, '''            // Keep the name and act banners centered. Move whole tally cells together.
            const int middle = (sy + bh/2) & 255;
            if (results_shift && middle >= 32 && middle < 160) output_sx -= results_shift;
''' + mark)
    replace('extend_map_tint ? map_tint : line3d[x];',
            'extend_map_tint ? map_tint : (unsigned(x-model_shift) < unsigned(width) ? line3d[x-model_shift] : 0u);')
    # Keep the opaque 3D map character in front of cloud sprites.
    replace("""            if (a3)
                push(Pixel{c3 & 0x003F3F3Fu, 0x01u, 0, prio3d, 1, true, a3});""",
            """            if (a3) {
                Pixel model{c3 & 0x003F3F3Fu, 0x01u, 0, prio3d, 1, true, a3};
                if (panorama==NdsSonicPanorama::WorldMap && !engine && top.target==16 && a3==31) {
                    below=top;
                    top=model;
                } else push(model);
            }""")
    # Tally glyphs cross the old LCD edge. Only stretch the enclosing banners.
    replace('if (flat) obj_plates[side] = object;',
            'if (flat && (!results_shift || y < 32 || y >= 160)) obj_plates[side] = object;')
    replace('    if (obj_window) std::fill_n(obj_window, out_width, 0u);',
            '    if (actors) std::fill_n(actors, out_width, Pixel{});\n'
            '    if (obj_window) std::fill_n(obj_window, out_width, 0u);')
    replace("            if (engine == 0 && panorama == NdsSonicPanorama::Special && bg == 2 && outside) {",
            """            if(bg==2 && panorama==NdsSonicPanorama::WorldMap && !engine &&
               moving_map_portrait(u)) continue;
            if (engine == 0 && panorama == NdsSonicPanorama::Special && bg == 2 && outside) {""")
    # Extract the map X/B corner control before compositing its old
    # location. Leave native LCD scanout and all other scenes intact.
    replace("void render_obj_line(", """static bool moving_map_portrait(const Unit& u) {
    // USA TalkDemo slides an 80px BG2 cell between the LCD edge and
    // its resting pose. Leave stationary portraits and menu BG2 alone.
    const int x=-(int32_t(u.refx_internal[0])>>8);
    return (u.dispcnt&0x607u)==0x605u && u.bgcnt[1]==0x4604 && u.bgcnt[2]==0x4409 &&
        u.pa[0]==256 && !u.pc[0] && ((x<0 && x>-80) || (x>176 && x<256));
}
static bool map_corner(uint16_t a0,uint16_t a1,uint16_t a2) {
    return a0==0x0098 && a1==0x8008 && (a2>>12)==13;
}
void render_obj_line(""")
    replace("            const int priority=(a2>>10)&3;",
            """            if(mapControl && map_corner(a0,a1,a2)) continue;
            const int priority=(a2>>10)&3;""")
    # Keep the winning non-HUD object even when covered by a DS counter.
    for at in ('output_sx+dx+k', 'screen_x'):
        call = f'put_obj(out,out_width,{at},p);'
        if text.count(call) != (2 if at.endswith('+k') else 1):
            raise ValueError(call)
        text = text.replace(call, call+f' if(actors && !p.hud && !p.managed) put_obj(actors,out_width,{at},p);')
    replace('obj_window, wide && !scene, boost_margin, object_origin, map_right);',
            'obj_window, wide && !scene, boost_margin, object_origin, map_right, 128,\n'
            '                        sc.actor && width==256 ? sc.actors : nullptr, sc.pauseHud, sc.managed, results_shift, panorama==NdsSonicPanorama::WorldMap && engine==0);')
    mark = '            if(mapControl && map_corner(a0,a1,a2)) continue;'
    replace(mark, mark + '\n            if(managed && managed[n]==8) continue;')
    # Both the native and panoramic boss outputs use the same active LCD.
    end = 'panorama==NdsSonicPanorama::WorldMap && engine==0);'
    replace(end, end + """
        if(sc.demoRow && width>=256)
            for(int x=0;x<256;++x) if(sc.actors[x].valid)
                obj[(width-256)/2+x]=sc.actors[x];""")
    replace('for (int n=127;n>=0;--n)', 'for (int n=slots-1;n>=0;--n)')
    marker = 'struct LineScratch {'
    replace(marker, '#include "' + Path('recomp/effects.inc').resolve().as_posix() + '"\n' + """
static uint32_t world_rgb6(uint32_t argb) {
    return ((argb>>18)&63) | ((argb>>2)&0x3f00) | ((argb&252)<<14);
}
static decltype(g_fb) effect_aux{}, effect_ref{};
static int effect_mode=0;
struct LineScratch {
    uint8_t *actor=nullptr;
    bool demoRow=false;
    Pixel actors[256]{};
    uint32_t* worldRow=nullptr;
    uint8_t* worldLayers=nullptr;
    const uint8_t* managed=nullptr;
    uint32_t* traceOwners=nullptr;
    int worldX=0,worldWidth=0;
    bool pauseHud=false,projected3D=false;
    uint32_t *command=nullptr, *aux=nullptr;
""")
    line = "        out[x] = compose(u, top, below, (window_mask & 0x20u) != 0u);"
    replace(line, """        if (sc.actor && width==256) {
            sc.actor[x]=top.hud ? top.hud : (top.target==16 || top.alpha5 ? 1 : 0);
            if(sc.projected3D && sc.actor[x]==1) sc.actor[x]=0;
            // Blend against the visible scenery without changing DS capture.
            const int at=sc.worldX+x;
            if (sc.worldRow && unsigned(at)<unsigned(sc.worldWidth)) {
                auto& background=sc.worldRow[at];
                if (sc.worldLayers) {
                    Pixel native=top;
                    if(top.hud || top.managed || (sc.projected3D && top.alpha5)) {
                        native=(window_mask&16) ? sc.actors[x] : Pixel{};
                        if(!sc.projected3D && below.alpha5 &&
                           (!native.valid || below.priority<native.priority)) native=below;
                    }
                    auto& layer=sc.worldLayers[at];
                    if(native.valid && (native.target==16 || native.alpha5) &&
                       native.priority<=(layer>>5)) {
                        Pixel under{};
                        under.color=world_rgb6(background);
                        under.target=layer&31;
                        background=to_rgb32(compose(u,native,under,window_mask&32));
                        layer=(native.priority<<5)|native.target;
                        if(sc.traceOwners) sc.traceOwners[at]=native.target==16 ?
                            0x80000000u | (engine<<7) | native.slot : 3;
                    }
                    if(sc.actor[x]==1) sc.actor[x]=0;
                } else if (top.hud) {
                    // The resolved DS texel goes to the new HUD anchor.
                    // Restore the OBJ or polygon underneath at its world position.
                    const auto& p=sc.actors[x];
                    Pixel base=below;
                    base.color=world_rgb6(background);
                    if(p.valid && p.priority<=below.priority) {
                        if(below.alpha5) base=below;
                        background=to_rgb32(compose(u,p,base,window_mask&32));
                    } else if(below.alpha5) {
                        base.target=2;
                        background=to_rgb32(compose(u,below,base,window_mask&32));
                    }
                } else if(sc.actor[x]==1 && !(below.target&17) && !below.alpha5 &&
                          !(u.capture&0x80000000u)) {
                    below.color=world_rgb6(background);
                }
            }
        }
        if (sc.command) {
            android_effect(sc.command+x, sc.aux+x, u, top, below, window_mask & 0x20u);
            if (effect_mode==1) continue;
        }
""" + line)
    mark = "        if (need_comp)\n            compose_line6"
    replace(mark, """        // Captures and special frontend layers still need resolved CPU pixels.
        const bool offload=effect_mode && mode==1 && !cap && !foreground && !map_hud && !job.pc_raster;
        if (offload) {
            sc.command=dst;
            sc.aux=effect_aux[job.buffer][job.screen[engine]].data()+y*256;
        }
""" + mark)
    mark = '        if (mode == 0u) {\n            std::fill_n(dst, 256, 0xFFFFFFFFu);'
    replace(mark, """        if (offload) {
            sc.command=nullptr;
            if (effect_mode==2) {
                auto ref=effect_ref[job.buffer][job.screen[engine]].data()+y*256;
                for(int x=0;x<256;++x) ref[x]=to_rgb32(bright(comp6[x]));
            }
            return;
        }
""" + mark)
    text += """
extern "C" void android_cell(unsigned pc,const uint32_t* regs) {
    collect_cell(pc,regs);
}
void android_load_framing() { framing.load("camera-centers.txt"); }
static bool presentedBlack=false;
bool android_world_black() { return presentedBlack; }
const uint32_t* android_world(int request,int& published,int mode,bool& paused,bool ready) {
    if(!request) readyClock=0;
    else if(ready) readyClock=cell_read<uint32_t>(0x022c4580);
    framing.mode=mode;
    world_request=request;
    auto& frame=worlds[g_front];
    published=request && frame.width ? WorldViewport{frame.width,frame.height}.packed() : 0;
    // Opt-in capture on the same front buffer handed to Android. Record
    // fallback frames too, which ordinary sprite sweeps cannot see.
    static bool audit=[] {
        auto* marker=std::fopen("camera.once","r");
        if(!marker) return false;
        std::fclose(marker);
        std::remove("camera.once");
        return true;
    }();
    if(audit && request && !published)
        std::fprintf(stderr,"camera fallback %u\\n",cell_read<uint32_t>(0x022c4580));
    presentedBlack=published && frame.fadeBlack==16;
    if(!published) return nullptr;
    paused=frame.pauseHud;
    frame.finishWheels();
    frame.overlay();
    frame.tracePlacements();
    if(audit) {
        int dark=0;
        for(int y=0;y<12;++y) for(int x=0;x<16;++x) {
            int row=(2*y+1)*frame.height/24, col=(2*x+1)*frame.width/32;
            dark+=(frame.pixels[row*frame.width+col]&0xf8f8f8u)==0;
        }
        std::fprintf(stderr,"camera sample %u %d %d %d %d %d %d\\n",
                     frame.stageClock,frame.worldLeft,frame.worldTop,frame.width,
                     frame.height,dark,frame.fadeBlack);
    }
    return frame.pixels;
}
void android_set_reticle(bool enabled) { rush_hud::reticle=enabled; }
void android_effect_mode(int mode) { effect_mode=mode; }
void android_set_viewport_art(bool enabled) {
    viewportArtEnabled=enabled;
    // Read the catalogue during boot, before the mixer starts. First use
    // would otherwise allocate and decode it in a stage transition.
    if(enabled) (void)viewportArt();
}
const uint32_t* android_effect_plane(int lcd, bool ref) {
    return (ref ? effect_ref : effect_aux)[g_front][lcd].data();
}
"""
    header = Path('recomp/framing.hpp').resolve().as_posix()
    text = f'void android_finish_scanout();\n#include "margins.hpp"\n#include "{header}"\n' + text
    path.write_text(text, encoding="utf8")

    from bank_hooks import patch_banks
    patch_banks(runner.parents[1] / "title-banks")
