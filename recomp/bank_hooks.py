"""Build the guarded USA ARM9 presentation sites used by rush_hooks.cpp."""
import struct


# 0206A0AC serves both the cell observer and the hand projection.
# The transform callback needs r6 after the LDR at 02004518.
SITES = (
    0x0200451C, 0x020329E8, 0x02032E68, 0x02036E90, 0x02055184, 0x02055D54,
    0x02060EA0, 0x0206A0AC, 0x0206A79C, 0x0206B044, 0x0206B608, 0x023078F4,
    0x02307A80, 0x02307ADC, 0x0230BABC, 0x0230BAC0, 0x023168A4, 0x02316BA0,
    0x02343624, 0x02355B20, 0x0235AB48, 0x0235ABB8, 0x0235BF00,
)


def site_table(main, overlay):
    """Read instruction guards from the verified cartridge, before translation."""
    lines = []
    for pc in SITES:
        image, base = (main, 0x02000000) if pc < 0x022C5C80 else (overlay, 0x022C5C80)
        if not 0 <= pc - base <= len(image) - 4:
            raise ValueError(f"Missing USA instruction at {pc:08X}")
        word, = struct.unpack_from("<I", image, pc - base)
        lines.append(f"{{0x{pc:08x}u, 0x{word:08x}u}},\n")
    return "".join(lines)
