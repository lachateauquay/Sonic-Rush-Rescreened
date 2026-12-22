"""BAC sprite streams and a software OBJ renderer."""
from dataclasses import dataclass
import struct


@dataclass
class Frame:
    duration: int
    palettes: list
    tiles: list
    layout: int


@dataclass
class Animation:
    mode: int
    frames: list


def _read(fmt, data, offset):
    if offset < 0:
        raise ValueError("negative offset")
    try:
        return struct.unpack_from("<" + fmt, data, offset)
    except struct.error as error:
        raise ValueError("truncated record") from error


def _block(data, offset):
    header, = _read("I", data, offset)
    size = header >> 8
    pos = offset + 4
    if size > 4194304:
        raise ValueError("oversized block")
    if header & 255 == 0:
        if pos + size > len(data):
            raise ValueError("short raw block")
        return data[pos:pos+size]
    if header & 255 != 16:
        raise ValueError("unknown compression")
    out = bytearray()
    while len(out) < size:
        flags, = _read("B", data, pos)
        pos += 1
        for bit in reversed(range(8)):
            if len(out) == size:
                break
            if flags & (1 << bit):
                a, b = _read("BB", data, pos)
                pos += 2
                back = 1 + ((a & 15) << 8) + b
                if back > len(out):
                    raise ValueError("invalid LZ distance")
                for _ in range(min(size-len(out), 3+(a >> 4))):
                    out.append(out[-back])
            else:
                out.extend(_read("B", data, pos))
                pos += 1
    return bytes(out)


class Bac:
    def __init__(self, data):
        if data[:4] != b"BAC\n":
            raise ValueError("invalid BAC signature")
        offsets = _read("5I", data, 4) + (len(data),)
        sections = []
        for start, end in zip(offsets, offsets[1:]):
            if start < 24 or end-start < 4 or _read("I", data, start)[0] != end-start:
                raise ValueError("invalid section")
            sections.append(data[start:end])
        table, script, self.layouts, self.colors, self.graphics = sections
        if len(table) % 8 != 4:
            raise ValueError("invalid animation directory")
        self.animations = []
        entries = list(struct.iter_unpack("<II", table[4:]))
        for (start, mode), (end, _) in zip(entries, entries[1:]+[(len(script),0)]):
            if not 4 <= start < end <= len(script):
                raise ValueError("invalid script range")
            self.animations.append(Animation(mode, list(self._frames(script[start:end]))))

    @staticmethod
    def _frames(data):
        i = 0
        tiles, palettes = [], []
        layout = None
        while i < len(data):
            op, size = _read("HH", data, i)
            if size < 4 or i+size > len(data):
                raise ValueError("invalid command length")
            payload = data[i+4:i+size]
            i += size
            if op == 1:
                layout, = _read("I", payload, 0)
            elif op in (2, 3):
                if len(payload) % 8:
                    raise ValueError("invalid transfer")
                (tiles if op == 2 else palettes).extend(struct.iter_unpack("<IHH", payload))
            elif op == 0:
                duration, = _read("H", payload, 4)
                yield Frame(duration, palettes, tiles, layout)
                tiles, palettes = [], []
            elif op == 4:
                break
            elif op != 7:
                raise ValueError("unknown command")

    def palette_colors(self, offset):
        raw = _block(self.colors, offset)
        if len(raw) % 2:
            raise ValueError("odd palette length")
        return [bytes(((v >> shift & 31)*255+15)//31 for shift in (0,5,10)) + b"\xff"
                for v, in struct.iter_unpack("<H", raw)]


class RenderState:
    def __init__(self, bac, animation):
        self.bac = bac
        self.pal = {}
        self.tiles = bytearray()
        self.has_tiles = self.has_palette = False

    def apply(self, frame):
        pos = 0
        for offset, count, mode in frame.tiles:
            size = count * (64 if mode == 1 else 32)
            block = _block(self.bac.graphics, offset)
            if len(block) < size:
                raise ValueError("short tile transfer")
            # Indexed layouts address the full shared graphics bank.
            if frame.layout is not None and _read("H", self.bac.layouts, frame.layout+2)[0]:
                size = len(block)
            self.tiles[pos:pos+size] = block[:size]
            pos += size
            self.has_tiles = True
        for offset, count, slot in frame.palettes:
            colors = self.bac.palette_colors(offset)
            if len(colors) < count:
                raise ValueError("short palette")
            self.pal[slot] = colors[:count]
            self.has_palette = True


_SHAPES = (((8,8),(16,16),(32,32),(64,64)),
           ((16,8),(32,8),(32,16),(64,32)),
           ((8,16),(8,32),(16,32),(32,64)))


def render(bac, animation, state, frame):
    if frame.layout is None or not state.has_tiles or not state.pal:
        return None
    n, indexed, left, top, right, bottom, ox, oy = _read("HH6h", bac.layouts, frame.layout)
    w, h = right-left, bottom-top
    if not n or w <= 0 or h <= 0:
        return None
    if w*h > 4194304:
        raise ValueError("oversized image")
    rgba = bytearray(4*w*h)
    objects = []
    cursor = 0
    for i in range(n):
        a, b, c = _read("3H", bac.layouts, frame.layout+16+8*i)
        if a >> 14 == 3:
            raise ValueError("invalid OBJ shape")
        sw, sh = _SHAPES[a >> 14][b >> 14]
        stride = 64 if animation.mode == 1 else 32
        start = (c & 1023)*64 if indexed else cursor
        cursor += sw*sh//64*stride
        objects.append(((c >> 10 & 3, i), start, a, b, c, sw, sh))
    for _, start, a, b, c, sw, sh in sorted(objects, reverse=True):
        pal = state.pal.get(c >> 12)
        if not pal:
            continue
        for y in range(sh):
            dy = (a & 255)+y-oy-top
            if not 0 <= dy < h:
                continue
            sy = sh-1-y if b & 8192 else y
            for x in range(sw):
                dx = (b & 511)+x-ox-left
                if not 0 <= dx < w:
                    continue
                sx = sw-1-x if b & 4096 else x
                if animation.mode == 4:
                    pixel = sy*sw+sx
                else:
                    pixel = ((sy//8)*(sw//8)+sx//8)*64+(sy%8)*8+sx%8
                addr = start + (pixel if stride == 64 else pixel//2)
                if addr >= len(state.tiles):
                    continue
                color = state.tiles[addr]
                if stride == 32:
                    color = color >> (4*(pixel%2)) & 15
                if 0 < color < len(pal):
                    dest = (dy*w+dx)*4
                    rgba[dest:dest+4] = pal[color]
    return dict(w=w, h=h, ox=-left, oy=-top, rgba=rgba)
