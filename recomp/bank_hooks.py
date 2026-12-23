"""Shared Android hooks for both PC and on-device USA translation."""


def patch_banks(directory):
    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError(old)
        text = text.replace(old, new)

    patch_pause_menu(directory)
    patch_options_sound(directory)

    # The transform movie normally alternates two clamped camera targets.
    # Substitute only the local target Y inside G3i_LookAt_, after its load.
    entry = directory / "sonic_arm9_main_00.c"
    code = entry.read_text(encoding="utf8")
    anchor = "    g_cpu.R[6] = _v_02004518;"
    if "android_transform_camera(" not in code:
        assert code.count(anchor) == 1
        entry.write_text(code.replace(anchor, anchor + """
    if (g_cpu.R[14] == 0x022DFB18u || g_cpu.R[14] == 0x022DFC24u) {
        extern void android_transform_camera(unsigned*);
        android_transform_camera(g_cpu.R);
    }"""), encoding="utf8", newline="\n")

    # USA SceneChange_ToStage, after its literal loads and yield check.
    entry = directory / "sonic_arm9_main_15.c"
    code = entry.read_text(encoding="utf8")
    anchor = "    uint32_t _bxt_02055184 = g_cpu.R[12];"
    if "android_story_entry(" not in code:
        assert code.count(anchor)==1
        entry.write_text(code.replace(anchor,
            "    { extern void android_story_entry(unsigned*); android_story_entry(g_cpu.R); }\n" + anchor),
            encoding="utf8", newline="\n")

    # USA TalkDemo_CreateForZoneMap, before any script-dependent initialization.
    entry = directory / "sonic_arm9_main_18.c"
    text = entry.read_text(encoding="utf8")
    if "android_map_script(" not in text:
        mark = "L_02060EA0:"
        replace(mark, mark + "\n    { extern void android_map_script(void); android_map_script(); }")
        entry.write_text(text, encoding="utf8", newline="\n")

    # USA StageObj_Draw3DEx, after the yield check. Only the temporary
    # presentation coordinates change. Keep the cell observer read-only.
    entry = directory / "sonic_arm9_main_19.c"
    text = entry.read_text(encoding="utf8")
    original = text
    marker = "    uint32_t _b_0206A0AC = g_cpu.R[13];"
    if "android_hand_projection(" not in text:
        replace(marker, """    { extern void android_hand_projection(unsigned*);
      android_hand_projection(g_cpu.R); }
""" + marker)
    if "android_crane_frustum(" not in text:
        mark = "    uint32_t _cyc_0206A79C = 1u;"
        replace(mark, """    { extern void android_crane_frustum(const unsigned*);
      android_crane_frustum(g_cpu.R); }
""" + mark)
    if text != original:
        entry.write_text(text, encoding="utf8", newline="\n")

    # Observe the USA banks at instruction boundaries, before LCD rejection.
    for bank, sites in (("main_09", ("02032E68", "020329E8")),
                        ("replay_main_01", ("02032E68",)),
                        ("main_19", ("0206A0AC", "0206B044", "0206B608")),
                        ("overlay_coverage_04", ("02343624",)),
                        ("overlay_hot_00", ("02316BA0", "023168A4", "023078F4", "02307A80")),
                        ("replay_overlay1_00", ("023078F4", "02307A80")),
                        ("water_palace_00", ("02307ADC", "023078F4", "02307A80")),
                        ("overlay_hot_03", ("02355B20",))):
        source = directory / f"sonic_arm9_{bank}.c"
        text = source.read_text(encoding="utf8")
        original = text
        for site in sites:
            mark = f"L_{site}:"
            call = f"android_cell(0x{site}u, g_cpu.R);"
            if call not in text:
                replace(mark, mark + "\n    { extern void android_cell(unsigned,const uint32_t*); " + call + " }")
        if text != original:
            source.write_text(text, encoding="utf8", newline="\n")


def patch_pause_menu(directory):
    # USA PauseMenu_Create reads work->flags before laying out its rows.
    # Enable the native Quit row for first visits, including special stages.
    # Keep StoryProgress_IsStageNew and the emerald checks intact elsewhere.
    anchor = "    g_cpu.R[0] = _v_02055D54;"
    # Translation can split functions into different numbered files.
    matches = [p for p in directory.glob("sonic_arm9_main_*.c")
               if anchor.encode() in p.read_bytes()]
    if len(matches) != 1:
        raise ValueError("USA pause menu flags load missing or ambiguous")
    entry = matches[0]
    code = entry.read_text(encoding="utf8")
    if code.count(anchor) != 1:
        raise ValueError("Ambiguous USA pause menu flags load")
    if "_v_02055D54 |= 2u;" not in code:
        entry.write_text(code.replace(anchor, """    if (!(_v_02055D54 & 2u)) {
        _v_02055D54 |= 2u;
        bus_write_u16(_ea_02055D54, (uint16_t)_v_02055D54);
    }
""" + anchor), encoding="utf8", newline="\n")


def patch_options_sound(directory):
    # USA Task_RunMain tail-calls Task_RunList. Its normal BX LR can
    # tail-call SysSound_PlaySE instead, preserving LR and the guest stack.
    # Never do this for the VBlank list, which shares the same epilogue.
    anchor = "    uint32_t _bxt_02036E90 = g_cpu.R[14];"
    matches = []
    for source in directory.glob("sonic_arm9_main_*.c"):
        code = source.read_text(encoding="utf8")
        if anchor in code:
            matches.append((source, code))
    if len(matches) != 1 or matches[0][1].count(anchor) != 1:
        raise ValueError("Missing unique USA task list return")
    entry, code = matches[0]
    if "rush_take_option_sound(" in code:
        return
    entry.write_text(code.replace(anchor, anchor + """
    if (_bxt_02036E90 == 0x02000BE4u) {
        extern int rush_take_option_sound(void);
        int cue = rush_take_option_sound();
        if (cue >= 0) {
            g_cpu.R[0] = (unsigned)cue;
            _bxt_02036E90 = 0x02052105u;
        }
    }"""), encoding="utf8", newline="\n")
