"""Read Nitro filesystem tables and archives from local bytes."""
from pathlib import Path
from struct import unpack_from, iter_unpack
from typing import NamedTuple


class File(NamedTuple):
    path: str
    start: int
    end: int


class Overlay(NamedTuple):
    file_id: int
    ram_address: int


def _check(ok):
    if not ok:
        raise ValueError("Invalid cartridge table or compressed stream")


def _part(data, start, size):
    _check(0 <= start <= start + size <= len(data))
    return data[start:start + size]


def _names(table, limit):
    _check(len(table) >= 8)
    count, = unpack_from('<H', table, 6)
    _check(1 <= count <= 4096 and count * 8 <= len(table))
    pending = [(0, '')]
    seen = set()
    names = {}
    while pending:
        index, prefix = pending.pop()
        _check(0 <= index < count and index not in seen)
        seen.add(index)
        pos, fid = unpack_from('<IH', table, index * 8)
        _check(pos >= count * 8)
        while True:
            tag = _part(table, pos, 1)[0]
            pos += 1
            if not tag:
                break
            size = tag & 127
            name = _part(table, pos, size).decode('ascii')
            _check(name not in ('', '.', '..') and not any(c in name for c in '/\\\0'))
            pos += size
            if tag & 128:
                child = int.from_bytes(_part(table, pos, 2), 'little')
                pending.append((child - 0xf000, prefix + name + '/'))
                pos += 2
            else:
                _check(fid < limit and fid not in names)
                names[fid] = prefix + name
                fid += 1
    _check(len(seen) == count and len(set(names.values())) == len(names))
    return names


def _files(table, fat, length):
    _check(len(fat) % 8 == 0)
    names = _names(table, len(fat) // 8)
    for fid, (start, end) in enumerate(iter_unpack('<II', fat)):
        _check(start <= end <= length)
        yield File(names.get(fid, f'__unnamed/{fid}'), start, end)


class Rom:
    @classmethod
    def load(cls, path):
        return cls(Path(path).read_bytes())

    def __init__(self, data):
        self.data = data
        _check(len(data) >= 0x58)
        f, fs, a, size, o, os = unpack_from('<6I', data, 0x40)
        entries = _files(_part(data, f, fs), _part(data, a, size), len(data))
        self.files = [File('/' + entry.path, entry.start, entry.end) for entry in entries]
        self.arm9_overlays = {}
        _check(os % 32 == 0)
        for oid, address, fid in iter_unpack('<II16xI4x', _part(data, o, os)):
            _check(fid < len(self.files) and oid not in self.arm9_overlays)
            self.arm9_overlays[oid] = Overlay(fid, address)


class Narc:
    def __init__(self, data):
        data = maybe_decompress(data)
        _check(len(data) >= 16 and data[:4] == b'NARC')
        length, pos, count = unpack_from('<IHH', data, 8)
        _check(length <= len(data) and pos == 16 and count == 3)
        blocks = []
        for tag in (b'BTAF', b'BTNF', b'GMIF'):
            _check(_part(data, pos, 4) == tag)
            size = int.from_bytes(_part(data, pos + 4, 4), 'little')
            blocks.append(_part(data, pos + 8, size - 8))
            pos += size
        _check(pos == length)
        allocation, names, payload = blocks
        n = int.from_bytes(_part(allocation, 0, 4), 'little')
        _check(len(allocation) == 4 + 8 * n)
        self.files = [(name, payload[start:end]) for name, start, end in
                      _files(names, allocation[4:], len(payload))]


def maybe_decompress(data):
    """Decode one LZ10 stream. Leave unrelated file formats unchanged."""
    if data[:1] != b'\x10':
        return data
    # Raw palettes and executable code can also start with 0x10. A valid
    # stream must begin with a literal because its history is empty.
    if len(data) >= 5 and data[4] & 128:
        return data
    target = int.from_bytes(_part(data, 1, 3), 'little')
    out = bytearray()
    pos = 4
    while len(out) < target:
        flags = _part(data, pos, 1)[0]
        pos += 1
        for bit in reversed(range(8)):
            if flags & (1 << bit):
                pair = int.from_bytes(_part(data, pos, 2), 'big')
                pos += 2
                distance = (pair & 4095) + 1
                length = (pair >> 12) + 3
                _check(distance <= len(out) and len(out) + length <= target)
                for _ in range(length):
                    out.append(out[-distance])
            else:
                out.extend(_part(data, pos, 1))
                pos += 1
            if len(out) == target:
                break
    return bytes(out)
