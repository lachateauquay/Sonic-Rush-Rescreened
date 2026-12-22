"""Export the static DS cartridge banner icon for local Android and Windows packaging."""

import argparse
import struct
import zlib
from pathlib import Path


def read_banner(rom):
    rom.seek(0x68)
    (offset,) = struct.unpack("<I", rom.read(4))
    if not offset:
        raise ValueError("ROM has no banner")
    rom.seek(offset + 0x20)
    tiles = rom.read(512)
    palette = rom.read(32)
    if len(tiles) != 512 or len(palette) != 32:
        raise ValueError("Truncated ROM banner icon")
    return tiles, struct.unpack("<16H", palette)


def banner_png(tiles, palette, scale=4):
    colors = []
    for index, value in enumerate(palette):
        rgb = [(value >> shift) & 31 for shift in (0, 5, 10)]
        colors.append(bytes([*((c << 3) | (c >> 2) for c in rgb), 255 if index else 0]))

    scanlines = bytearray()
    for y in range(32):
        row = bytearray([0])  # PNG filter None
        for x in range(32):
            tile = (y // 8) * 4 + x // 8
            packed = tiles[tile * 32 + (y % 8) * 4 + (x % 8) // 2]
            index = (packed >> (4 * (x % 2))) & 15
            row.extend(colors[index] * scale)
        scanlines.extend(row * scale)

    def chunk(name, data):
        return (
            struct.pack(">I", len(data))
            + name
            + data
            + struct.pack(">I", zlib.crc32(name + data))
        )

    size = 32 * scale
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(scanlines))
        + chunk(b"IEND", b"")
    )


def banner_ico(tiles, palette):
    """Wrap pixel-aligned PNG sizes in a Windows icon directory."""
    scales = (1, 2, 4, 8)
    directory = bytearray(struct.pack("<HHH", 0, 1, len(scales)))
    images = bytearray()
    for scale in scales:
        image = banner_png(tiles, palette, scale)
        size = (32 * scale) % 256  # ICO represents 256 with zero.
        offset = 6 + 16 * len(scales) + len(images)
        directory.extend(struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(image), offset))
        images.extend(image)
    return bytes(directory + images)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rom", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    with args.rom.open("rb") as rom:
        args.output.write_bytes(banner_png(*read_banner(rom)))
