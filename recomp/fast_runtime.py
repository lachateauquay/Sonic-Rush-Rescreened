"""Runtime half of the straight-line ARM9 code: entry selection and slow paths."""

RUNTIME = r'''
// ---- straight-line ARM9 code ----
struct RushFastEntry { uint32_t pc; uint32_t overlay; uint32_t word; void (*fn)(void); };
#ifdef RUSH_FAST_CODE
extern "C" const RushFastEntry g_rush_fast[];
extern "C" const unsigned g_rush_fast_len;
#else   // Only the Windows build compiles the extra code.
static const RushFastEntry g_rush_fast[1] = {};
static const unsigned g_rush_fast_len = 0;
#endif
extern "C" {
// True once this cycle deadline needs the caller to unwind.
int rush_fast_service(uint32_t pc) {
    g_cpu.R[15] = pc;
    runtime_tick_slow(0u);
    if (g_nds_unwinding) return 1;
    return runtime_should_yield_slow() || g_nds_unwinding;
}
uint32_t rush_slow_r32(uint32_t a) { return bus_read_u32(a); }
uint32_t rush_slow_r16(uint32_t a) { return bus_read_u16(a); }
uint32_t rush_slow_r8(uint32_t a) { return bus_read_u8(a); }
void rush_slow_w32(uint32_t a, uint32_t v) { bus_write_u32(a, v); }
void rush_slow_w16(uint32_t a, uint32_t v) { bus_write_u16(a, static_cast<uint16_t>(v)); }
void rush_slow_w8(uint32_t a, uint32_t v) { bus_write_u8(a, static_cast<uint8_t>(v)); }
uint32_t rush_slow_cycles(uint32_t a, uint32_t width, uint32_t seq) { return runtime_mem_cycles(a, width, seq); }
uint64_t rush_ldr(uint32_t a) {
    const uint64_t cycles = runtime_mem_cycles(a, 4u, 0u);
    const uint32_t w = bus_read_u32(a & ~3u), rot = (a & 3u) * 8u;
    return cycles << 32 | (rot ? (w >> rot) | (w << (32u - rot)) : w);
}
uint64_t rush_ldrh(uint32_t a) {
    const uint64_t cycles = runtime_mem_cycles(a, 2u, 0u);
    const uint32_t h = bus_read_u16(a & ~1u);
    return cycles << 32 | ((a & 1u) ? (h >> 8) | (h << 24) : h);
}
uint64_t rush_ldrsh(uint32_t a) {
    const uint64_t cycles = runtime_mem_cycles(a, 2u, 0u);
    return cycles << 32 | ((a & 1u) ? uint32_t(int32_t(int8_t(bus_read_u8(a)))) : uint32_t(int32_t(int16_t(bus_read_u16(a)))));
}
uint32_t rush_str(uint32_t a, uint32_t v) {
    const uint32_t cycles = runtime_mem_cycles(a, 4u, 0u); bus_write_u32(a & ~3u, v); return cycles;
}
uint32_t rush_strh(uint32_t a, uint32_t v) {
    const uint32_t cycles = runtime_mem_cycles(a, 2u, 0u); bus_write_u16(a & ~1u, static_cast<uint16_t>(v)); return cycles;
}
}
uint32_t g_rush_fast_seen = 0u;
namespace {
bool g_rush_fast_on = false;
bool rush_fast_supported() {
    static const bool off = std::getenv("RUSH_NO_FAST") != nullptr;
    if (off || !g_rush_fast_len || !g_cp15_class_ready || g_runtime_deep_trace || !g_busf_main.data) return false;
    if (g_busf_dtcm_base != 0x027E0000u || g_busf_dtcm_limit < 0x4000u || g_memt_dtcm_base != 0x027E0000u ||
        g_memt_dtcm_size < 0x4000u) return false;
    for (uint32_t page = 0x2000u; page < 0x23E0u; ++page)   // the shared tail toggles; only its timing differs
        if (!((g_cp15_dcache_page[page >> 3] >> (page & 7u)) & 1u) || !((g_cp15_icache_page[page >> 3] >> (page & 7u)) & 1u)) return false;
    return true;
}
void (*rush_fast_entry(uint32_t pc, bool thumb, void (*plain)(void)))(void) {
    if (!g_rush_fast_on || g_nds_active != NDS_ARM9) return plain;
    const uint32_t key = pc | uint32_t{thumb};
    const RushFastEntry* end = g_rush_fast + g_rush_fast_len;
    const RushFastEntry* e = std::lower_bound(g_rush_fast, end, key, [](const RushFastEntry& x, uint32_t k) { return x.pc < k; });
    for (; e != end && e->pc == key; ++e)
        if (!e->overlay || bus_read_u32(pc & ~3u) == e->word) return e->fn;
    return plain;
}
}
// The fast code assumes the memory map the game sets once at boot.
void rush_fast_refresh() {
    g_rush_fast_seen = g_cp15_timing_generation;
    const bool on = rush_fast_supported();
    if (on == g_rush_fast_on) return;
    g_rush_fast_on = on;
    clear_dispatch_cache_all();
    link_epoch_bump();
    if (on) {   // stores no longer mark their bytes one by one
        std::memset(g_busf_main.written, 1, g_busf_main.mask + 1u);
        std::memset(g_busf_dtcm.written, 1, 0x4000u);
    }
}
'''


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Expected one match for {old[:60]!r}, found {text.count(old)}")
    return text.replace(old, new)


def patch_fast_runtime(runner):
    path = runner / "src/runtime_arm.cpp"
    text = path.read_text(encoding="utf8")
    if "straight-line ARM9 code" not in text:
        text = once(text, "uint32_t g_crs[kCRS] = {};\nuint32_t g_crs_depth = 0;\n",
                    '}\nextern "C" { uint32_t g_crs[kCRS] = {}; uint32_t g_crs_depth = 0; }\nnamespace {\n')
        text = once(text, "const CachedStaticLookup* lookup_static_cached_impl(",
                    "void (*rush_fast_entry(uint32_t pc, bool thumb, void (*plain)(void)))(void);\n"
                    "const CachedStaticLookup* lookup_static_cached_impl(")
        text = once(text, "    slot.fn = hit ? hit->fn : nullptr;\n",
                    "    slot.fn = hit ? rush_fast_entry(pc, thumb, hit->fn) : nullptr;\n")
        text = '#include <algorithm>\n' + text + RUNTIME
        path.write_text(text, encoding="utf8")
    path = runner / "src/scheduler.cpp"
    text = path.read_text(encoding="utf8")
    if "rush_fast_refresh" not in text:
        text = once(text, "void run_slice(int cpu, uint32_t quantum) {\n    if (g_slot[cpu].halted) return;\n",
                    "void run_slice(int cpu, uint32_t quantum) {\n    if (g_slot[cpu].halted) return;\n"
                    "    if (cpu == 0 && g_rush_fast_seen != g_cp15_timing_generation) rush_fast_refresh();\n")
        text = once(text, "bool g_rush_speculative = false, g_rush_relaxed = false;\n", "void rush_fast_refresh();\nextern uint32_t g_rush_fast_seen;\nextern \"C\" uint32_t g_cp15_timing_generation;\nbool g_rush_speculative = false, g_rush_relaxed = false;\n")
        path.write_text(text, encoding="utf8")
