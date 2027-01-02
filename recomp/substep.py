"""Add a fast in-memory rollback to the pinned runner.

High refresh simulation keeps every guest tick at 60 Hz. The frames between
two ticks run the next tick with the engine's own speed multiplier reduced,
scan it out, and roll it back. The runner's file savestates are far too heavy
for that, so these helpers restore only what a tick can change. Generations
stay monotonic: a rolled back page never reuses a number, which keeps code,
texture and dispatch caches valid without flushing them.
"""

BUS = r'''
// ---- substep rollback ----
namespace {
struct SubstepPages {
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> generation;
};
SubstepPages g_substep_pages[5];
template<class Live> void substep_save(SubstepPages& base, const Live& live,
                                       const std::vector<uint32_t>& generation) {
    if (base.bytes.size() != live.size()) {
        base.bytes.assign(live.begin(), live.end());
        base.generation = generation;
        return;
    }
    for (size_t page = 0; page < generation.size(); ++page) {
        if (base.generation[page] == generation[page]) continue;
        const size_t at = page << kExecPageShift;
        std::memcpy(base.bytes.data() + at, live.data() + at, kExecPageSize);
        base.generation[page] = generation[page];
    }
}
template<class Live> unsigned substep_load(SubstepPages& base, Live& live,
                                           std::vector<uint32_t>& generation) {
    unsigned pages = 0;
    for (size_t page = 0; page < generation.size(); ++page) {
        if (base.generation[page] == generation[page]) continue;
        const size_t at = page << kExecPageShift;
        std::memcpy(live.data() + at, base.bytes.data() + at, kExecPageSize);
        if (++generation[page] == 0u) generation[page] = 1u;
        base.generation[page] = generation[page];
        ++pages;
    }
    return pages;
}
}
void nds_substep_bus_save() {
    substep_save(g_substep_pages[0], g_main_ram, g_main_ram_generation);
    substep_save(g_substep_pages[1], g_itcm, g_itcm_generation);
    substep_save(g_substep_pages[2], g_dtcm, g_dtcm_generation);
    substep_save(g_substep_pages[3], g_shared_wram, g_shared_wram_generation);
    substep_save(g_substep_pages[4], g_arm7_wram, g_arm7_wram_generation);
}
unsigned nds_substep_bus_load() {
    const unsigned pages =
        substep_load(g_substep_pages[0], g_main_ram, g_main_ram_generation) +
        substep_load(g_substep_pages[1], g_itcm, g_itcm_generation) +
        substep_load(g_substep_pages[2], g_dtcm, g_dtcm_generation) +
        substep_load(g_substep_pages[3], g_shared_wram, g_shared_wram_generation) +
        substep_load(g_substep_pages[4], g_arm7_wram, g_arm7_wram_generation);
    bus_fast_refresh();
    runtime_note_code_write();
    return pages;
}
'''

MOTION = r'''
// ---- substep motion ----
// The engine's speed value covers its own velocity integration. The ring
// manager ignores it, so a discarded step scales the velocity it is about to
// add. Objects that write a new position without any velocity stay at 60 Hz:
// placing them part of the way would be interpolation. Real ticks never enter.
int g_rush_scale = 0x100;
extern bool g_rush_motion;
std::FILE* g_rush_object_trace = nullptr;
extern bool g_rush_speculative;
namespace {
bool rush_ram(uint32_t a) { return a >= 0x02000000u && a < 0x023ffff0u && !(a & 1u); }
uint32_t rush_live(uint32_t a) {
    uint32_t v = 0;
    if (rush_ram(a)) std::memcpy(&v, g_main_ram.data() + (a & 0x3fffffu), 4);
    return v;
}
constexpr uint32_t kTaskCurrent = 0x022b4574u;
int32_t rush_part(int32_t delta) { return int32_t(int64_t(delta) * g_rush_scale / 0x100); }
}
extern "C" void rush_trace_object(uint32_t object) {
    if (g_rush_object_trace) std::fprintf(g_rush_object_trace, "%x %08x %08x %08x %d %d\n", g_rush_scale,
        object, rush_live(object + 0x68), rush_live(object + 0x88),
        int32_t(rush_live(object + 0x10)), int32_t(rush_live(object + 0x14)));
}
void rush_trace_scene() {
    if (!g_rush_object_trace) return;
    for (uint32_t n = 0; n < 2; ++n)
        std::fprintf(g_rush_object_trace, "%x camera%u %08x 0 %d %d\n", g_rush_scale, n, 0xca000000u + n,
            int32_t(rush_live(0x0236aad8u + 0x64u * n + 4u)), int32_t(rush_live(0x0236aad8u + 0x64u * n + 8u)));
    const uint32_t manager = rush_live(0x0236ac80u), work = rush_ram(manager) ? rush_live(manager + 0x10u) : 0u;
    if (!rush_ram(work)) return;
    for (uint32_t ring = work + 0x1a0u, n = 0; n < 64u; ++n, ring += 0x1cu)
        if (rush_live(ring + 0x10u) & 0xffffu)
            std::fprintf(g_rush_object_trace, "%x ring%u %08x 0 %d %d\n", g_rush_scale, n, 0xcb000000u,
                int32_t(rush_live(ring)), int32_t(rush_live(ring + 4u)));
}
// A discarded step must not collect a ring. The real tick can pass beside it,
// and the ring would vanish for one image and come back.
extern "C" uint32_t rush_touch(uint32_t hit) { return g_rush_speculative ? 0u : hit; }
bool g_rush_motion = true;
extern "C" void rush_step_rings(void) {
    if (!g_rush_motion) return;
    if (!g_rush_speculative || g_rush_scale >= 0x100) return;
    const uint32_t work = rush_live(rush_live(kTaskCurrent) + 0x10u);
    if (!rush_ram(work)) return;
    for (uint32_t ring = work + 0x1a0u, n = 0; n < 64u; ++n, ring += 0x1cu) {
        const uint32_t state = rush_live(ring + 0x10u);
        if (!(state & 0xffffu)) continue;
        const uint32_t flags = state >> 16;
        int32_t x = int32_t(rush_live(ring)), y = int32_t(rush_live(ring + 4u));
        if (flags & 0x400u) {
            // Pulled by a shield or boost. The puller has no speed to scale.
            continue;
        } else {
            // The manager adds a full velocity next. Leave only the wanted part.
            const uint32_t speed = rush_live(ring + 8u);
            const int32_t vx = int16_t(speed), vy = int16_t(speed >> 16) * (flags & 0x8000u ? -1 : 1);
            x += rush_part(vx) - vx;
            y += rush_part(vy) - vy;
        }
        bus_device_write32(9, ring, uint32_t(x));
        bus_device_write32(9, ring + 4u, uint32_t(y));
    }
}
'''
BUS += MOTION

VRAM = r'''
// ---- substep rollback ----
namespace {
std::array<uint8_t, kTotalVram> g_substep_vram;
std::array<uint8_t, 0x800> g_substep_palette, g_substep_oam;
std::array<uint8_t, 9> g_substep_cnt;
uint64_t g_substep_texture_generation = 0;
}
void nds_substep_vram_save() {
    nds_gpu2d_read_fence();
    g_substep_vram = g_vram;
    g_substep_palette = g_palette;
    g_substep_oam = g_oam;
    g_substep_cnt = g_cnt;
    g_substep_texture_generation = g_texture_generation;
}
void nds_substep_vram_load() {
    nds_gpu2d_drain(NDS_GPU2D_FENCE_FRAME);
    g_vram = g_substep_vram;
    g_palette = g_substep_palette;
    if (g_oam != g_substep_oam) {
        g_oam = g_substep_oam;
        for (auto& generation : g_oam_geometry) ++generation;
    }
    if (g_cnt != g_substep_cnt) {
        g_cnt.fill(0);
        g_lcdc = 0;
        g_abg.fill(0); g_aobj.fill(0); g_bbg.fill(0); g_bobj.fill(0);
        g_abg_ext.fill(0); g_aobj_ext = 0;
        g_bbg_ext.fill(0); g_bobj_ext = 0;
        g_texture.fill(0); g_texpal.fill(0); g_arm7.fill(0);
        for (unsigned bank = 0; bank < 9; ++bank) {
            g_cnt[bank] = g_substep_cnt[bank];
            apply_map(bank, g_cnt[bank], true);
        }
        refresh_renderer_views();
    }
    if (g_texture_generation != g_substep_texture_generation)
        g_substep_texture_generation = ++g_texture_generation;
}
'''

GPU2D = r'''
// ---- substep rollback ----
namespace {
std::array<Unit, 2> g_substep_unit;
int g_substep_front;
bool g_substep_capture, g_substep_present_capture;
}
void nds_substep_gpu2d_save() {
    drain_pool(NDS_GPU2D_FENCE_FRAME);
    g_substep_unit = g_unit;
    g_substep_front = g_front;
    g_substep_capture = g_frame_capture_active;
    g_substep_present_capture = g_present_capture_active;
}
void nds_substep_gpu2d_load() {
    drain_pool(NDS_GPU2D_FENCE_FRAME);
    g_unit = g_substep_unit;
    g_front = g_substep_front;
    g_frame_capture_active = g_substep_capture;
    g_present_capture_active = g_substep_present_capture;
}
// Display capture feeds guest VRAM, so a frame that uses it must be drawn.
bool nds_substep_capturing() {
    return ((g_unit[0].capture | g_unit[1].capture) & 0x80000000u) != 0;
}
'''

GPU3D = r'''
// ---- substep rollback ----
extern bool g_rush_geometry_only;
namespace { std::vector<uint8_t> g_substep_gpu3d; uint64_t g_substep_arm9_time; uint32_t g_substep_gpu3d_size; }
bool nds_substep_gpu3d_save() {
    if (g_substep_gpu3d.empty()) g_substep_gpu3d.resize(1u << 20);
    melonDS::Savestate state(g_substep_gpu3d.data(), uint32_t(g_substep_gpu3d.size()), true);
    g_rush_geometry_only = true;
    g_nds.GPU.GPU3D.DoSavestate(&state);
    g_rush_geometry_only = false;
    state.Finish();
    g_substep_gpu3d_size = state.Length();
    g_substep_arm9_time = g_nds.ARM9Timestamp;
    return !state.Error;
}
bool nds_substep_gpu3d_load() {
    melonDS::Savestate state(g_substep_gpu3d.data(), g_substep_gpu3d_size, false);
    g_rush_geometry_only = true;
    g_nds.GPU.GPU3D.DoSavestate(&state);
    g_rush_geometry_only = false;
    g_nds.ARM9Timestamp = g_substep_arm9_time;
    return !state.Error;
}
'''

RUNTIME = r'''
// ---- substep rollback ----
bool g_rush_park = false;
extern bool g_rush_speculative;
extern "C" int rush_skip_touch(void) { return g_rush_speculative && g_nds_active == NDS_ARM9; }
extern "C" int rush_park_tasks(void) { return g_rush_park && g_nds_active == NDS_ARM9; }
void nds_substep_runtime_load(const NdsRuntimeSaveState& in) {
    g_insn_count[0] = in.insn_count[0];
    g_insn_count[1] = in.insn_count[1];
    g_nds_active = in.active_cpu ? NDS_ARM7 : NDS_ARM9;
    g_runtime_cycles = 0;
    g_nds_terminal = false;
    g_nds_halt_reason = nullptr;
    g_nds_unwinding = 0;
    request_yield_poll();
}
'''

IO = r'''
// ---- substep rollback ----
// Same fields as io_peripheral_savestate_import, without the firmware image
// or any disk persistence: a presentation step must never touch a save file.
void nds_substep_peripherals_load(const NdsIoPeripheralSaveState& in) {
    g_romctrl = in.romctrl;
    g_card_transfer_pos = in.card_transfer_pos;
    g_card_transfer_len = in.card_transfer_len;
    g_card_deadline = in.card_deadline;
    g_card_end_event = in.card_end_event != 0u;
    g_card_irq_cpu = in.card_irq_cpu;
    std::memcpy(g_card_command, in.card_command, sizeof(g_card_command));
    g_card_mode = static_cast<CardCommandMode>(in.card_command_mode);
    g_card_data_mode = in.card_data_mode;
    g_card_response = in.card_response;
    g_auxspicnt = in.auxspicnt;
    g_auxspi_data = in.auxspi_data;
    g_auxspi_hold = in.auxspi_hold != 0u;
    g_auxspi_pos = in.auxspi_pos;
    g_auxspi_deadline = in.auxspi_deadline;
    g_spicnt = in.spicnt;
    g_spi_resp = in.spi_response;
    g_spi_deadline = in.spi_deadline;
    g_fw_hold = in.firmware_hold != 0u;
    g_fw_cmd = in.firmware_cmd;
    g_fw_status = in.firmware_status;
    g_fw_addr = in.firmware_addr;
    g_fw_data_pos = in.firmware_data_pos;
    g_rtc_io = in.rtc_io;
    g_rtc_input = in.rtc_input;
    g_rtc_inbit = static_cast<int>(in.rtc_inbit);
    g_rtc_inpos = static_cast<int>(in.rtc_inpos);
    std::memcpy(g_rtc_output, in.rtc_output, sizeof(g_rtc_output));
    g_rtc_outbit = static_cast<int>(in.rtc_outbit);
    g_rtc_outpos = static_cast<int>(in.rtc_outpos);
    g_rtc_cmd = in.rtc_cmd;
    std::memcpy(g_rtc_datetime, in.rtc_datetime, sizeof(g_rtc_datetime));
    g_rtc_status1 = in.rtc_status1;
    g_rtc_status2 = in.rtc_status2;
    g_rtc_clock_adjust = in.rtc_clock_adjust;
    g_rtc_free = in.rtc_free;
    g_rtc_irq_flag = in.rtc_irq_flag;
    g_rtc_clock_count = in.rtc_clock_count;
    g_rtc_processed_ticks = in.rtc_processed_ticks;
}
// A tick that talks to the cartridge save chip must not be speculated.
bool nds_substep_save_busy() { return g_auxspi_hold || g_cart_backup.dirty; }
'''

SAVESTATE = r'''
// ---- substep rollback ----
bool g_rush_own_state = false;
void nds_substep_bus_save();
unsigned nds_substep_bus_load();
void nds_substep_vram_save();
void nds_substep_vram_load();
void nds_substep_gpu2d_save();
void nds_substep_gpu2d_load();
bool nds_substep_gpu3d_save();
bool nds_substep_gpu3d_load();
void nds_substep_runtime_load(const NdsRuntimeSaveState&);
void nds_substep_peripherals_load(const NdsIoPeripheralSaveState&);
namespace {
struct SubstepCore {
    NdsSchedulerSaveState scheduler{};
    NdsCp15SaveState cp15{};
    NdsRuntimeSaveState runtime{};
    NdsIoCoreSaveState io{};
    NdsIoPeripheralSaveState peripherals{};
    NdsSpuSaveState spu{};
} g_substep;
}
bool nds_substep_save() {
    TransactionGuard transaction;
    if (!transaction.locked || !scheduler_savestate_export(&g_substep.scheduler)) return false;
    nds_substep_bus_save();
    cp15_savestate_export(&g_substep.cp15);
    runtime_savestate_export(&g_substep.runtime);
    if (!io_savestate_export(&g_substep.io) ||
        !io_peripheral_savestate_export(&g_substep.peripherals) ||
        !spu_savestate_export(&g_substep.spu)) return false;
    nds_substep_vram_save();
    nds_substep_gpu2d_save();
    return nds_substep_gpu3d_save();
}
bool nds_substep_load() {
    TransactionGuard transaction;
    std::string error;
    if (!transaction.locked) return false;
    NdsCp15SaveState cp15{};
    cp15_savestate_export(&cp15);
    if (std::memcmp(&cp15, &g_substep.cp15, sizeof(cp15)) != 0)
        cp15_savestate_import(g_substep.cp15, &error);
    nds_substep_runtime_load(g_substep.runtime);
    // The checks in these two are for files. A snapshot can land between two
    // register writes of a new sound, where the old channel position is past
    // the new length. That is normal and must be put back as it was.
    g_rush_own_state = true;
    const bool restored = spu_savestate_import(g_substep.spu, &error) && io_savestate_import(g_substep.io, &error);
    g_rush_own_state = false;
    if (!restored) {
        std::fprintf(stderr, "substep load: %s\n", error.c_str());
        return false;
    }
    nds_substep_peripherals_load(g_substep.peripherals);
    nds_substep_vram_load();
    nds_substep_gpu2d_load();
    if (!nds_substep_gpu3d_load() ||
        !scheduler_savestate_import(g_substep.scheduler, &error)) return false;
    nds_substep_bus_load();
    return true;
}
'''

CLEAR_PIXELS = '''// Same value as Pixel{}, written sixteen bytes at a time.
static inline void clear_pixels(Pixel* line, int width) {
    static_assert(sizeof(Pixel) == 16);
#ifdef __SSE2__
    const __m128i empty = _mm_set_epi32(0, 0, 0x00040000, 0);
    for (int x = 0; x < width; ++x) _mm_storeu_si128(reinterpret_cast<__m128i*>(line + x), empty);
#else
    std::fill_n(line, width, Pixel{});
#endif
}
'''

SCHEDULER_ROUND = r'''static void substep_round() {
    uint64_t planned = next_scheduled_event_time();
    const bool idle = nds_cpu_halted(0) && !nds_halt_wake_pending(0) && !nds_dma_cpu_stalled(0);
    constexpr uint64_t kSpeculativeCap = 4096;   // display events come sooner
    if (!idle && planned > g_sys_timestamp + kSpeculativeCap) {
        planned = g_sys_timestamp + kSpeculativeCap;
    }
    const uint64_t target = planned << kArm9ClockShift;
    if (g_slot[0].started && !g_slot[0].halted && g_slot[0].cycles < target) {
        if (nds_gxfifo_stalled()) {
            const uint64_t debt = static_cast<uint64_t>(nds_gpu3d_cycles_to_run()) << kArm9ClockShift;
            g_slot[0].cycles = std::min(target, g_slot[0].cycles + debt);
        } else {
            run_slice(0, static_cast<uint32_t>(target - g_slot[0].cycles));
        }
    }
    nds_tick_timers(0, g_slot[0].cycles);
    nds_gpu3d_run(g_slot[0].cycles);
    const uint64_t rendezvous = std::max(g_sys_timestamp + 1u, g_slot[0].cycles >> kArm9ClockShift);
    nds_tick_display(rendezvous);
    nds_run_system_events(rendezvous);
    g_sys_timestamp = rendezvous;
}

'''

APPEND = {"scheduler": "\n// ---- substep rollback ----\n", "bus": BUS, "vram": VRAM, "gpu2d": GPU2D, "gpu3d": GPU3D,
          "runtime_arm": RUNTIME, "io": IO, "savestate": SAVESTATE, "spu": "\n// ---- substep rollback ----\n"}


def once(text, old, new, count=1):
    if text.count(old) != count:
        raise ValueError("Review the substep hook: " + old[:60])
    return text.replace(old, new)


def patch_substeps(runner):
    for name, code in APPEND.items():
        path = runner / "src" / (name + ".cpp")
        text = path.read_text(encoding="utf8")
        if "---- substep rollback ----" in text:
            continue
        if name == "gpu2d":
            text = once(text, "    NdsEmuScope emu_region(NDS_EMU_RASTER2D);\n    submit_line(line);",
                        "    NdsEmuScope emu_region(NDS_EMU_RASTER2D);\n"
                        "    if (g_rush_skip_scanout) return;\n    submit_line(line);")
            text = "#include \"stage_planes.hpp\"\nextern int g_rush_scale;\nextern bool g_rush_stage_scanout, g_rush_parallax, g_rush_subpixel;\n" + text
            text = once(text, "void render_obj_line(const Unit& u, int engine, int line_y, Pixel* out,\n",
                        CLEAR_PIXELS + "void render_obj_line(const Unit& u, int engine, int line_y, Pixel* out,\n")
            text = "#ifdef __SSE2__\n#include <emmintrin.h>\n#endif\n" + once(
                text, "    std::fill_n(out, out_width, Pixel{});\n    if (actors) std::fill_n(actors, out_width, Pixel{});\n",
                "    clear_pixels(out, out_width);\n    if (actors) clear_pixels(actors, out_width);\n")
            text = once(text, "void render_engine_line(LineJob& job, int engine, LineScratch& sc) {\n",
                        '#include "stage_line.inc"\n'
                        "void render_engine_line(LineJob& job, int engine, LineScratch& sc) {\n")
            text = once(text, "    const bool menu = job.menu_foreground_layers && job.screen[engine] == 1 && mode == 1u;\n",
                        "    if (g_rush_stage_scanout && mode == 1u && !cap && !effect_mode && !job.pc_raster &&\n"
                        "        !job.menu_foreground_layers && !job.sonic_world_map_hud && render_stage_line(job, engine, sc, dst)) return;\n"
                        "    const bool menu = job.menu_foreground_layers && job.screen[engine] == 1 && mode == 1u;\n")
            text = once(text, "void nds_gpu2d_render_scanline(int line) {",
                        "bool g_rush_skip_scanout = false, g_rush_stage_scanout = false, g_rush_parallax = true, g_rush_subpixel = false;\nvoid nds_gpu2d_render_scanline(int line) {")
        if name == "scheduler":
            # A speculative step is discarded, so it runs the ARM9 alone between
            # display events. The sound CPU, mixer and clock wait for the real tick.
            text = once(text, "uint64_t next_scheduled_event_time() {",
                        "}\nbool g_rush_speculative = false;\nnamespace {\nuint64_t next_scheduled_event_time() {")
            text = once(text, "    const uint64_t spu = (g_sys_timestamp / 1024u + 1u) * 1024u;\n",
                        "    if (g_rush_speculative) return std::min(nds_next_system_event_time(), lcd);\n"
                        "    const uint64_t spu = (g_sys_timestamp / 1024u + 1u) * 1024u;\n")
            text = once(text, "void scheduler_run_round() {\n    RoundActivityGuard round_activity;\n",
                        "void scheduler_run_round() {\n    RoundActivityGuard round_activity;\n"
                        "    if (g_rush_speculative) { substep_round(); return; }\n")
            text = once(text, "void scheduler_init() {\n", SCHEDULER_ROUND + "void scheduler_init() {\n")
            # The ARM7 sleeps through most of a frame. Let the ARM9 run on until
            # something can wake it, and trade longer turns while both are busy.
            text = once(text, "    uint64_t planned = g_sys_timestamp + kIterCap;\n",
                        "    uint64_t planned = g_sys_timestamp + (g_rush_relaxed ? 512u : kIterCap);\n")
            text = once(text, "    if (ev < planned + 8u) planned = ev;\n", """    if (g_rush_relaxed && nds_cpu_halted(1) && !nds_halt_wake_pending(1) &&
        !nds_dma_cpu_stalled(0) && !nds_dma_cpu_stalled(1))
        planned = std::max(planned, std::min(ev, std::max(g_sys_timestamp + 1u, nds_next_timer_overflow_time())));
    if (ev < planned + 8u) planned = ev;
""")
            text = once(text, "bool g_rush_speculative = false;\n",
                        "bool g_rush_speculative = false, g_rush_relaxed = false;\n")
        if name == "io":
            text = once(text, "    g_if[cpu] |= bits;\n    irq_recompute(cpu);\n",
                        "    g_if[cpu] |= bits;\n    irq_recompute(cpu);\n"
                        "    // A longer turn ends as soon as it wakes the other processor.\n"
                        "    if (g_rush_relaxed && cpu != int(g_nds_active) && g_runtime_cycles && nds_halt_wake_pending(cpu))\n"
                        "        nds_reschedule_slice(active_system_timestamp());\n")
            text = once(text, "void nds_raise_irq(int cpu, uint32_t bits) {\n",
                        "extern bool g_rush_relaxed;\nvoid nds_raise_irq(int cpu, uint32_t bits) {\n")
        if name in ("spu", "io"):
            check = f"    if (!{name}_savestate_validate(in, error)) return false;\n"
            text = once(text, check, check.replace("(!", "(!g_rush_own_state && !"))
            text = once(text, f"bool {name}_savestate_import(", f"extern bool g_rush_own_state;\nbool {name}_savestate_import(")
        if name == "gpu3d":
            text = once(text, "void nds_gpu3d_vcount215() {",
                        "void nds_gpu3d_vcount215() {\n    if (g_rush_skip_scanout) return;")
            text = once(text, "void nds_gpu3d_vcount144() {\n",
                        "extern bool g_rush_skip_scanout;\nvoid nds_gpu3d_vcount144() {\n"
                        "    if (g_rush_skip_scanout) return;   // nothing was started at 215\n")
        path.write_text(text + code, encoding="utf8")
    path = runner / "vendor/melonds/GPU3D.cpp"
    text = path.read_text(encoding="utf8")
    if "g_rush_geometry_only" not in text:
        # Vertex and polygon arrays are rebuilt by the tick that follows a rollback.
        text = once(text, "void GPU3D::DoSavestate(Savestate* file) noexcept",
                    "}\nbool g_rush_geometry_only = false;\nnamespace melonDS\n{\n"
                    "void GPU3D::DoSavestate(Savestate* file) noexcept")
        text = once(text, "    for (Vertex& vtx : VertexRAM)\n",
                    "    if (!g_rush_geometry_only) for (Vertex& vtx : VertexRAM)\n")
        text = once(text, "    for(int i = 0; i < 2048*2; i++)\n",
                    "    if (!g_rush_geometry_only) for(int i = 0; i < 2048*2; i++)\n")
        # A rollback starts no picture. Each scanout starts its own at line 215.
        for call in ("SetupRenderThread(NDS.GPU)", "EnableRenderThread()"):
            line = "    if (softRenderer && softRenderer->IsThreaded())\n    {\n        softRenderer->" + call
            text = once(text, line, line.replace("if (soft", "if (!g_rush_geometry_only && soft"))
        path.write_text(text, encoding="utf8")


def patch_motion(directory):
    """Hook the shared object update and the ring manager."""
    from bank_hooks import insert, instruction_files
    sites = {"0206C5DC": "rush_trace_object(g_cpu.R[5]);",
             "0235BD10": "rush_step_rings();", "0235BF98": "g_cpu.R[0] = rush_touch(g_cpu.R[0]);"}
    files = instruction_files(directory, dict.fromkeys(sites, 1))
    for site, call in sites.items():
        types = "uint32_t" if "(g_cpu" in call else "void"
        result = "uint32_t" if "=" in call else "void"
        name = call.split("(")[0].split()[-1]
        insert(files[site][0], site, "    if (runtime_should_yield()) return;", name + "(",
               lambda anchor: anchor + f"\n    {{ extern {result} {name}({types}); {call} }}")


def patch_task_park(directory):
    """Return early from guest calls that a discarded step does not need.

    Task_RunMain idles during the scanout that follows a step. Touch_Update
    waits for the sound CPU, which a discarded step leaves frozen.
    """
    from bank_hooks import insert, instruction_files
    sites = {"02036FB8": "rush_park_tasks", "02037C60": "rush_skip_touch"}
    files = instruction_files(directory, dict.fromkeys(sites, 1))
    for site, test in sites.items():
        insert(files[site][0], site, "    if (runtime_should_yield()) return;", test + "(",
               lambda anchor: anchor + """
    { extern int %s(void);
      if (%s()) {
          g_cpu.R[15] = g_cpu.R[14] & ~3u;
          runtime_tick(arm9_refill_cycles(g_cpu.R[14]));
          if (runtime_unwinding()) return;
          if (runtime_call_should_return(g_cpu.R[15])) return;
          runtime_dispatch_with_exchange(g_cpu.R[14]);
          return;
      } }""" % (test, test))
