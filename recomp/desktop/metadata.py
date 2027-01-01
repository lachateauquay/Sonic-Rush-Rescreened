"""The persisted display indices and their game-native text."""

modes = [(960,720),(1024,768),(1280,720),(1280,800),(1280,960),
         (1600,900),(1920,1080),(1920,1200),(2560,1440),
         # Append only. Existing display.cfg files store the list index.
         (800,600),(1024,576),(1152,864),(1280,768),(1360,768),(1366,768),
         (1440,900),(1536,864),(1600,1000),(1600,1200),(1680,1050),
         (1920,1440),(2048,1152),(2048,1536),(2160,1440),(2304,1296),
         (2560,1080),(2560,1600),(2880,1620),(2880,1800),(3200,1800),
         (3440,1440),(3840,1600),(3840,2160),(3840,2400),
         (640,480),(768,576),(800,480),(854,480),(960,540),(1024,600),
         (1152,648),(1280,854),(1440,810),(1440,1080),(1536,960),
         (1728,1080),(1800,1200),(1920,800),(2256,1504),(2400,1600),
         (2560,1920),(3000,2000),(3200,2000),(4096,2160),(5120,2880)]
if len(set(modes)) != len(modes):
    raise ValueError("Duplicate Windows display resolution")


def desktop_bars(rom):
    if __package__ == "recomp.desktop":
        from ..viewport_art import Bac, maybe_decompress, lcd_rows
    else:
        from viewport_art import Bac, maybe_decompress, lcd_rows

    entry = next(e for e in rom.files if e.path == "/act/mnu_opti_eng.bac")
    sheet = Bac(maybe_decompress(rom.data[entry.start:entry.end]))
    settings = (("RESOLUTION", tuple(f"{w}X{h}" for w,h in modes)),
                ("BACKEND", ("D3D11", "D3D12", "VULKAN")),
                ("MODE", ("WINDOWED", "BORDERLESS", "FULLSCREEN")),
                ("VSYNC", ("OFF", "ON")),
                ("BUFFER", ("DOUBLE", "TRIPLE")),
                ("3D SCALE", ("1X", "2X", "3X", "4X")),
                ("SUPERSAMPLE", ("OFF", "2X", "3X", "4X")),
                ("DISPLAY", ("OPEN",)),
                ("RESOLUTION", ("DESKTOP",)))
    return b"".join(lcd_rows(sheet, settings))
