// Native scanout for a projected stage. The world picture already holds the
// backgrounds and the 3D actors, so only sprite texels can change it, and the
// LCD image itself is read only where the mask marks a relocated HUD texel.
static bool render_stage_line(const LineJob& job, int engine, LineScratch& sc, uint32_t* dst) {
    if (!sc.actor || !sc.projected3D || sc.demoRow || sc.command || (sc.worldRow && !sc.worldLayers)) return false;
    const Unit& u = job.unit[engine];
    if (u.dispcnt & NDS_GPU2D_DISPCNT_WINDOW_ENABLE_MASK) return false;
    const uint8_t* const palette = job.palette[engine];
    const NdsVramRendererView& vram = *job.vram[engine];
    std::memset(sc.actor, 0, 256);
    const rescreened::OamSlots* candidates = job.useObjSlots ? &job.objSlots[engine] : nullptr;
    if (!(u.dispcnt & 0x1000u)) return true;
    if (candidates && rescreened::OamSlots(*candidates).takeLast() < 0) return true;
    auto* const obj = sc.obj.data();
    render_obj_line(u, engine, job.y, obj, 256, job.oam[engine], palette, vram, sc.obj_window.data(),
                    false, -1, 0, 256, 128, sc.actors, sc.pauseHud, sc.managed, 0, false, candidates);
    uint8_t hits[256];
    int count = 0;
    unsigned back = 0, blended = 0;
    for (int x = 0; x < 256; ++x) {
        const Pixel& p = obj[x];
        if (!p.valid) continue;
        hits[count++] = uint8_t(x);
        back = std::max<unsigned>(back, p.priority);
        blended |= p.hud && p.alpha;
    }
    if (!count) return true;
    // Only a layer in front of a sprite decides what is on top. Layers behind
    // it matter when a HUD texel blends with them.
    blended |= u.bldcnt & 0x10u;
    const bool bg0_3d = engine == 0 && job.bg0_3d;
    const uint8_t active = bg_active_mask(u, bg0_3d);
    int layers = 0;
    for (int bg = 0; bg < 4; ++bg)
        if ((active & (1u << bg)) && (blended || (u.bgcnt[bg] & 3u) < back))
            decode_bg_line(u, engine, bg, job.y, palette, vram, sc.bg_lines[layers++]);
    const Pixel backdrop{rgb6(view16(palette, 0)), 0x20u, 0, 4, 5, true};
    const uint8_t prio3d = uint8_t(u.bgcnt[0] & 3u);
    const uint32_t* const line3d = bg0_3d ? job.line3d : nullptr;
    const auto ahead = [](const Pixel& a, const Pixel& b) {
        return a.priority < b.priority || (a.priority == b.priority && a.order < b.order);
    };
    const uint32_t fade = u.master_bright >> 14, strength = std::min<uint32_t>(16, u.master_bright & 31u);
    for (int i = 0; i < count; ++i) {
        const int x = hits[i];
        Pixel top = backdrop, below = backdrop;
        const auto push = [&](const Pixel& p) {
            if (ahead(p, top)) { below = top; top = p; }
            else if (ahead(p, below)) below = p;
        };
        for (int n = 0; n < layers; ++n) {
            const BgLine& l = sc.bg_lines[n];
            if (l.color[x] & 0x8000u) push(Pixel{rgb6(l.color[x] & 0x7FFFu), l.target, 0, l.prio, l.order, true});
        }
        push(obj[x]);
        if (line3d && ((line3d[x] >> 24) & 31u))
            push(Pixel{line3d[x] & 0x003F3F3Fu, 0x01u, 0, prio3d, 1, true, uint8_t((line3d[x] >> 24) & 31u)});
        const int at = sc.worldX + x;
        if (sc.worldRow && unsigned(at) < unsigned(sc.worldWidth)) {
            const Pixel& native = top.hud || top.managed || top.alpha5 ? sc.actors[x] : top;
            auto& layer = sc.worldLayers[at];
            if (native.valid && (native.target == 16 || native.alpha5) && native.priority <= (layer >> 5)) {
                Pixel under{};
                under.color = world_rgb6(sc.worldRow[at]);
                under.target = layer & 31;
                auto& world = worlds[job.buffer];
                const int spot = int(sc.worldRow - world.pixels) + at;
                if (native.target == 16 && world.pinned[engine][native.slot & 127]) world.coverWith(spot, WorldFrame::CoverPinned);
                else world.stageOver(spot);
                sc.worldRow[at] = to_rgb32(compose(u, native, under, true));
                layer = (native.priority << 5) | native.target;
                if (sc.traceOwners) sc.traceOwners[at] = native.target == 16 ? 0x80000000u | (engine << 7) | native.slot : 3;
            }
        }
        if (!top.hud) continue;
        sc.actor[x] = top.hud;
        uint32_t c = compose(u, top, below, true);
        if (fade == 1u) c = brighten(c, strength, 0u);
        if (fade == 2u) c = darken(c, strength, 15u);
        dst[x] = to_rgb32(c);
    }
    return true;
}
