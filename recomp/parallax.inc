// Zone backdrops separated into layers. See parallax_art.py.
struct ParallaxLayer { int y, rows, width; unsigned speed; bool fade; std::vector<uint8_t> texels, lock, cover;
    // Rows with their dither held still, built the first time they are seen.
    mutable std::vector<uint8_t> held[16];
    std::vector<uint8_t> dithered;
    const uint8_t* row(int y, int px, int py) const {
        const uint8_t* const plain = texels.data() + size_t(y) * width;
        const int phase = (py & 3) * 4 + (px & 3);
        if (!phase || !dithered[y]) return plain;
        auto& plane = held[phase];
        if (plane.empty()) plane.assign(texels.size() + rows, 0);
        uint8_t* const out = plane.data() + size_t(y) * width;
        uint8_t& done = plane[texels.size() + y];
        if (!done) {
            for (int x = 0; x < width; ++x) {
                const int m = lock[size_t(y) * width + x];
                const int fy = y - (phase >> 2 & m), fx = (x + width - (phase & m)) % width;
                const size_t from = size_t(std::max(0, fy)) * width + fx;
                out[x] = m && fy >= 0 && lock[from] == m ? texels[from] : plain[x];
            }
            done = 1;
        }
        return out;
    }
};
struct ParallaxZone {
    struct Probe { uint16_t y; uint8_t texels[256]; } probes[8];
    std::vector<ParallaxLayer> layers;
};
static const std::array<ParallaxZone, 7>* parallaxArt() {
    static const auto art = []() -> std::unique_ptr<std::array<ParallaxZone, 7>> {
        std::unique_ptr<std::FILE, int(*)(std::FILE*)> file{std::fopen("parallax-art.bin", "rb"), std::fclose};
        if (!file) return {};
        const auto get = [&](void* to, size_t size) { return std::fread(to, 1, size, file.get()) == size; };
        auto zones = std::make_unique<std::array<ParallaxZone, 7>>();
        char magic[4];
        if (!get(magic, 4) || std::memcmp(magic, "RPX2", 4)) return {};
        for (auto& zone : *zones) {
            uint16_t count;
            if (!get(&count, 2) || count > 64) return {};
            for (auto& p : zone.probes) if (!get(&p.y, 2) || !get(p.texels, 256)) return {};
            for (int n = 0; n < count; ++n) {
                uint16_t h[4];
                if (!get(h, 8) || !h[1] || !h[2] || h[0] + h[1] > 512 || h[2] > 2048) return {};
                ParallaxLayer l{h[0], h[1], h[2], h[3] & 0x7fffu, h[3] >= 0x8000u, std::vector<uint8_t>(size_t(h[1]) * h[2]), std::vector<uint8_t>(size_t(h[1]) * h[2]), std::vector<uint8_t>(h[1])};
                l.dithered.resize(h[1]);
                if (!get(l.texels.data(), l.texels.size()) || !get(l.lock.data(), l.lock.size())) return {};
                // 0 nothing on this row, 1 partly covered, 2 hides everything behind it
                for (int y = 0; y < l.rows; ++y) {
                    const auto row = l.texels.begin() + size_t(y) * l.width;
                    const auto held = l.lock.begin() + size_t(y) * l.width;
                    if (std::any_of(held, held + l.width, [](uint8_t m) { return m != 0; })) l.dithered[y] = 1;
                    const auto holes = std::count(row, row + l.width, uint8_t{0});
                    l.cover[y] = holes == l.width ? 0 : holes || (l.fade && y < 16) ? 1 : 2;
                }
                zone.layers.push_back(std::move(l));
            }
        }
        return zones;
    }();
    return art.get();
}
// The layers replace one particular picture. Boss arenas and other scenes
// load something else into the same plane, and keep their own drawing.
static const ParallaxZone* parallax_zone(int zone, const Unit& u, const uint8_t* palette, const NdsVramRendererView& vram) {
    const auto* art = g_rush_parallax ? parallaxArt() : nullptr;
    if (!art || unsigned(zone) >= 7u || (u.bgcnt[1] & 0x40u)) return nullptr;
    const auto& z = (*art)[zone];
    for (const auto& p : z.probes) {
        BgLine line;
        decode_text_line(u, 0, 1, p.y - int(u.bgy[1]), palette, vram, line, -int(u.bgx[1]), 256);
        for (int x = 0; x < 256; ++x) {
            const unsigned color = line.color[x] ? line.color[x] & 32767u : ~0u;
            if (color != (p.texels[x] ? view16(palette, 2 * p.texels[x]) & 32767u : ~0u)) return nullptr;
        }
    }
    return &z;
}
// Draw one backdrop row. Rows outside every layer are left alone.
static bool parallax_row(const ParallaxZone& zone, int y, int scrollY, int camera, const uint32_t* colors, uint32_t* dst, int width) {
    int first = -1;
    const int count = int(zone.layers.size());
    for (int n = count; n-- > 0;) {
        const auto& l = zone.layers[n];
        if (unsigned(y - l.y) < unsigned(l.rows) && l.cover[y - l.y] == 2) { first = n; break; }
    }
    if (first < 0) return false;
    for (int n = first; n < count; ++n) {
        const auto& l = zone.layers[n];
        if (unsigned(y - l.y) >= unsigned(l.rows) || !l.cover[y - l.y]) continue;
        const unsigned scroll = unsigned(uint64_t(std::max(0, camera)) * l.speed >> 16);
        int at = int(scroll % unsigned(l.width));
        const uint8_t* const row = l.row(y - l.y, int(scroll), scrollY);
        for (int x = 0; x < width;) {
            const int run = std::min(width - x, l.width - at);
            if (n == first) for (int i = 0; i < run; ++i) dst[x + i] = colors[row[at + i]];
            else if (l.fade && y - l.y < 16) for (int i = 0; i < run; ++i)
                dst[x + i] = to_rgb32(blend5(world_rgb6(colors[row[at + i]]), world_rgb6(dst[x + i]), 2u * (y - l.y)));
            else for (int i = 0; i < run; ++i) if (row[at + i]) dst[x + i] = colors[row[at + i]];
            x += run;
            at = 0;
        }
    }
    return true;
}
