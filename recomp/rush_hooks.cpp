// USA rev 0 presentation hooks for the ARM9 function executor.
#include "function_provider.h"
#include "runtime_arm.h"
#include "state.h"
#include "function_cost.h"
#include <algorithm>
#include <vector>

extern "C" {
extern const FnBundle RUSH_FUNCTION_BUNDLE;
void android_cell(unsigned, const uint32_t*);
void android_crane_frustum(const unsigned*);
void android_hand_projection(unsigned*);
void android_map_script();
void android_special_reticles(int);
void android_story_entry(unsigned*);
void android_transform_camera(unsigned*);
int rush_take_option_sound();
}

namespace {
struct Site { uint32_t pc, instruction; };
constexpr Site sites[] = {
#include "rush_sites.inc"
};

// TalkDemo_CreateForZoneMap is the only Thumb callback. The dispatch
// key carries the T bit, while the cartridge guard uses the byte address.
uint32_t dispatch_pc(uint32_t pc) { return pc == 0x02060EA0 ? pc | 1u : pc; }

bool observe(uint32_t pc) {
    pc &= ~1u;
    const auto* site = std::lower_bound(std::begin(sites), std::end(sites), pc,
        [](const Site& site, uint32_t at) { return site.pc < at; });
    // The two overlays share an address range. Never run a callback for
    // different code, including a mod that replaced the instruction.
    if (site == std::end(sites) || site->pc != pc || bus_read_u32(pc) != site->instruction)
        return false;
    auto* r = g_cpu.R;
    switch (pc) {
    case 0x02055D54: { // LDRH r0,[r4,#4] reads the native pause rows.
        const uint32_t addr = r[4] + 4;
        const auto flags = bus_read_u16(addr);
        if (!(flags & 2)) bus_write_u16(addr, flags | 2);
        break;
    }
    case 0x02036E90: // Task_RunMain epilogue, excluding the VBlank list.
        if (r[14] == 0x02000BE4) {
            const int cue = rush_take_option_sound();
            if (cue >= 0) {
                r[0] = unsigned(cue);
                r[15] = 0x02052104;
                g_cpu.cpsr |= 0x20u;
                runtime_tick(kNdsFunctionCycles);
                return true;
            }
        }
        break;
    case 0x0200451C: // The preceding LDR at 02004518 has populated r6.
        if (r[14] == 0x022DFB18 || r[14] == 0x022DFC24) android_transform_camera(r);
        break;
    case 0x02055184: android_story_entry(r); break;
    case 0x02060EA0: android_map_script(); break;
    case 0x0206A0AC:
        android_cell(pc, r);
        android_hand_projection(r);
        break;
    case 0x0206A79C: android_crane_frustum(r); break;
    case 0x0230BABC: android_special_reticles(1); break;
    case 0x0230BAC0: android_special_reticles(0); break;
    default: android_cell(pc, r); break;
    }
    return false; // still execute the guest instruction
}
}

void rush_install_hooks() {
    // A place is observed by the dispatch loop. A compiled block can run
    // straight across an interior place, so use the counted interpreter for
    // just those functions. The unmodified bundle still supplies all code
    // identities and indices used by direct calls.
    static FnBundle bundle = RUSH_FUNCTION_BUNDLE;
    static std::vector<FnEntry> entries;
    if (entries.empty()) {
        std::vector<bool> interior(bundle.functions);
        for (unsigned n = 0; n < bundle.functions; ++n) {
            const auto& fn = bundle.function[n];
            for (unsigned i = 0; i < fn.ranges; ++i) {
                const auto& range = bundle.range[fn.range + i];
                for (const auto& site : sites)
                    if (((fn.start ^ dispatch_pc(site.pc)) & 1) == 0 && dispatch_pc(site.pc) != fn.start &&
                        site.pc >= range.first && site.pc < range.end)
                        interior[n] = true;
            }
        }
        for (unsigned i = 0; i < bundle.entries; ++i) {
            const auto& entry = bundle.entry[i];
            if (!interior[entry.function]) entries.push_back(entry);
        }
        bundle.entries = static_cast<uint32_t>(entries.size());
        bundle.entry = entries.data();
    }
    nds_function_native_use(bundle, nds_function_options());
    for (const auto& site : sites) nds_function_native_place(dispatch_pc(site.pc), observe);
}
