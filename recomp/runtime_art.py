"""Validate a USA cartridge and generate game artwork on first launch."""
import hashlib
from pathlib import Path
import sys
import tempfile

if __package__:
    from .viewport_art import Rom, build
else:
    from viewport_art import Rom, build

USA_SHA256 = "9fb3c797f08fd69d7f52f1266d2f0ab6c37727a3b4e808910d5d5a9599b26986"
ROM_SIZE = 64 * 1024 * 1024


def prepare(source, destination, windows=False):
    if source.stat().st_size != ROM_SIZE:
        raise ValueError("Choose a Sonic Rush USA revision 0 ROM (64 MiB).")
    destination.mkdir(parents=True, exist_ok=True)
    # Work on the same bytes we verify, and keep the previous import usable
    # if validation or artwork extraction fails.
    with tempfile.TemporaryDirectory(dir=destination) as temporary:
        work = Path(temporary)
        staged_rom = work / "game.nds"
        with source.open("rb") as reader, staged_rom.open("wb") as writer:
            data = reader.read(ROM_SIZE + 1)
            if hashlib.sha256(data).hexdigest() != USA_SHA256:
                raise ValueError("Choose an unmodified Sonic Rush USA revision 0 ROM.")
            writer.write(data)
        del data
        rom = Rom.load(staged_rom)
        art = work / "viewport-art.bin"
        font = work / "lcd-font.bin"
        art.write_bytes(build(rom, font))
        names = [art, font]
        if windows:
            if __package__:
                from .desktop.metadata import desktop_bars
            else:
                from desktop.metadata import desktop_bars
            bars = work / "desktop-bars.bin"
            bars.write_bytes(desktop_bars(rom))
            names.append(bars)
        for file in names:
            file.replace(destination / file.name)
        if windows:
            staged_rom.replace(destination / staged_rom.name)


if __name__ == "__main__":
    try:
        prepare(Path(sys.argv[1]), Path(sys.argv[2]), windows="--windows" in sys.argv[3:])
    except (ValueError, OSError) as error:
        sys.exit(str(error))
