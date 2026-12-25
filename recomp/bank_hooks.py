"""USA ARM9 presentation hooks indexed by guest instruction address.

Some instructions sit inside translated basic blocks rather than dispatch
entries. Keep their pinned instruction anchors until the translator offers
instruction-site extension hooks. Numbered bank paths are not an ABI.
"""
from collections import defaultdict
import re


CELL_SITES = {
    "020329E8": 1, "02032E68": 2, "0206A0AC": 1, "0206B044": 1, "0206B608": 1,
    "02343624": 1, "0235AB48": 1, "0235ABB8": 1, "0235BF00": 1, "02316BA0": 1,
    "023168A4": 1, "023078F4": 3, "02307A80": 3, "02307ADC": 1, "02355B20": 1,
}
SPECIAL_SITES = ("02004518", "02055184", "02060EA0", "0206A0AC", "0206A79C",
                 "02055D54", "02036E90", "0230BABC", "0230BAC0")


def instruction_files(directory, expected):
    pattern = re.compile(rb"^L_(" + b"|".join(site.encode() for site in sorted(expected)) + rb"):", re.M)
    found = defaultdict(list)
    for path in directory.glob("sonic_arm9_*.c"):
        for match in pattern.finditer(path.read_bytes()):
            found[match[1].decode()].append(path)
    for site, count in expected.items():
        if len(found[site]) != count:
            raise ValueError(f"Expected {count} USA ARM9 sites at {site}, found {len(found[site])}")
    return found


def insert(path, site, anchor, marker, edit):
    text = path.read_text(encoding="utf8")
    start = text.index(f"L_{site}:")
    next_label = text.find("\nL_", start)
    end = len(text) if next_label < 0 else next_label
    block = text[start:end]
    if block.count(anchor) != 1:
        raise ValueError(f"Unexpected translated instruction at {site}")
    if marker not in block:
        path.write_text(text[:start] + block.replace(anchor, edit(anchor)) + text[end:],
                        encoding="utf8", newline="\n")


def pause_hook(path):
    # The original LDRH reads work->flags. Preserve the load and set the
    # native Quit row bit before layout, limited to this instruction.
    insert(path, "02055D54", "    g_cpu.R[0] = _v_02055D54;", "_v_02055D54 |= 2u;",
           lambda anchor: """    if (!(_v_02055D54 & 2u)) {
        _v_02055D54 |= 2u;
        bus_write_u16(_ea_02055D54, (uint16_t)_v_02055D54);
    }
""" + anchor)


def patch_pause_menu(directory):
    pause_hook(instruction_files(directory, {"02055D54": 1})["02055D54"][0])


def patch_banks(directory):
    sites = instruction_files(directory, dict.fromkeys(SPECIAL_SITES, 1) | CELL_SITES)
    pause_hook(sites["02055D54"][0])
    # Task_RunMain may tail-call the guest sound routine from BX LR.
    # The VBlank list shares the epilogue and must keep its normal return.
    insert(sites["02036E90"][0], "02036E90", "    uint32_t _bxt_02036E90 = g_cpu.R[14];",
           "rush_take_option_sound(", lambda anchor: anchor + """
    if (_bxt_02036E90 == 0x02000BE4u) {
        extern int rush_take_option_sound(void);
        int cue = rush_take_option_sound();
        if (cue >= 0) {
            g_cpu.R[0] = (unsigned)cue;
            _bxt_02036E90 = 0x02052105u;
        }
    }""")
    # Replace the transform's local target Y after the translated load.
    insert(sites["02004518"][0], "02004518", "    g_cpu.R[6] = _v_02004518;",
           "android_transform_camera(", lambda anchor: anchor + """
    if (g_cpu.R[14] == 0x022DFB18u || g_cpu.R[14] == 0x022DFC24u) {
        extern void android_transform_camera(unsigned*);
        android_transform_camera(g_cpu.R);
    }""")
    # SceneChange_ToStage, after its yield check and before its branch.
    insert(sites["02055184"][0], "02055184", "    uint32_t _bxt_02055184 = g_cpu.R[12];",
           "android_story_entry(", lambda anchor:
           "    { extern void android_story_entry(unsigned*); android_story_entry(g_cpu.R); }\n" + anchor)
    # TalkDemo_CreateForZoneMap, before script-dependent initialization.
    insert(sites["02060EA0"][0], "02060EA0", "L_02060EA0:", "android_map_script(",
           lambda anchor: anchor + "\n    { extern void android_map_script(void); android_map_script(); }")
    # StageObj_Draw3DEx: the observer samples before LCD rejection. Only
    # the placement hooks, which run after the yield check, modify registers.
    insert(sites["0206A0AC"][0], "0206A0AC", "    uint32_t _b_0206A0AC = g_cpu.R[13];",
           "android_hand_projection(", lambda anchor: """    { extern void android_hand_projection(unsigned*);
      android_hand_projection(g_cpu.R); }
""" + anchor)
    insert(sites["0206A79C"][0], "0206A79C", "    uint32_t _cyc_0206A79C = 1u;",
           "android_crane_frustum(", lambda anchor: """    { extern void android_crane_frustum(const unsigned*);
      android_crane_frustum(g_cpu.R); }
""" + anchor)
    # SpecialStage_State_PlayDraw brackets the guest's active-effects draw.
    # The current camera has already been applied at both sites.
    for site, entering in (("0230BABC", 1), ("0230BAC0", 0)):
        call = f"android_special_reticles({entering});"
        insert(sites[site][0], site, f"    uint32_t _cyc_{site} = 1u;", call,
               lambda anchor: "    { extern void android_special_reticles(int); " + call + " }\n" + anchor)
    for site in CELL_SITES:
        call = f"android_cell(0x{site}u, g_cpu.R);"
        for path in sites[site]:
            insert(path, site, f"L_{site}:", call, lambda anchor:
                   anchor + "\n    { extern void android_cell(unsigned,const uint32_t*); " + call + " }")
