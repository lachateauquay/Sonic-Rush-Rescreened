"""Generate supplementary function-finder seeds for two raw NDS CPU images."""
import argparse
import hashlib
from pathlib import Path
from struct import unpack_from, iter_unpack


def copies(data, base):
    """Recognize a trailing autoload list by its pointer triple and exact fit."""
    end = base + len(data)
    for offset in range(0, min(len(data) - 11, 4096), 4):
        start, limit, source = unpack_from('<III', data, offset)
        if not (limit == end and base <= source < start < end):
            continue
        if (end - start) % 12 or (source | start) & 3:
            continue
        rows = []
        for target, size, bss in iter_unpack('<III', data[start-base:]):
            if (not size or (size | target) & 3 or source + size > start
                    or target + size + bss > 2**32):
                raise ValueError('invalid autoload record')
            rows.append((target, source, size))
            source += size
        if source != start:
            raise ValueError('autoload payload length mismatch')
        return rows
    return []


def seeds(data, regions):
    # Accept a saved-LR prologue only with a matching pointer or direct call.
    refs = {word for word, in iter_unpack('<I', data)}
    candidates = set()
    structural = set()
    for address, chunk in regions:
        for i, (word,) in enumerate(iter_unpack('<I', chunk)):
            pc = address + 4*i
            if word & 0xffffc000 == 0xe92d4000:
                candidates.add(pc)
            # Literal-loaded tail dispatch, possibly setting r0-r3 first.
            if word >> 12 == 0xe59fc:
                literal = i*4 + 8 + (word & 4095)
                if literal + 4 <= len(chunk) and literal % 4 == 0:
                    dest, = unpack_from("<I", chunk, literal)
                    for j in range(i*4+4, min(i*4+24, literal), 4):
                        op, = unpack_from("<I", chunk, j)
                        if op == 0xe12fff1c:
                            structural.add(pc)
                            refs.add(dest)
                            break
                        if (op & 0xffffc000) != 0xe59f0000:
                            break
            if word >> 24 == 0xeb:
                rel = (word & 0x7fffff) - (word & 0x800000)
                refs.add(pc + 8 + 4*rel)
            if word >> 25 == 0x7d:
                rel = (word & 0x7fffff) - (word & 0x800000)
                refs.add((pc + 8 + 4*rel + ((word >> 23) & 2)) | 1)
        prev = 0
        for i, (half,) in enumerate(iter_unpack('<H', chunk)):
            pc = address + 2*i
            if half >> 8 == 0xb5:
                candidates.add(pc | 1)
            # PUSH {...,lr} followed by local stack allocation.
            if prev >> 8 == 0xb5 and 0xb080 < half < 0xb100:
                structural.add((pc-2) | 1)
            if prev >> 11 == 0x1e and half >> 11 in (0x1d, 0x1f):
                dest = pc + 2 + (((prev & 1023) - (prev & 1024)) << 12) + 2*(half & 2047)
                refs.add(dest | 1 if half & 4096 else dest & ~3)
            prev = half
    return sorted((candidates & refs) | structural)


def config(rom, cpu):
    if len(rom) < 64:
        raise ValueError('short header')
    pos, entry, base, size = unpack_from('<IIII', rom, 32 if cpu == 9 else 48)
    if (pos < 64 or pos+size > len(rom) or (entry | base | size | pos) & 3
            or not base <= entry < base+size <= 2**32):
        raise ValueError(f'invalid ARM{cpu} image')
    data = rom[pos:pos+size]
    rows = copies(data, base)
    regions = [(base, data[:rows[0][1]-base] if rows else data)]
    isa = 'armv5te' if cpu == 9 else 'armv4t'
    lines = ['[program]', f'name = "Cartridge ARM{cpu}"', f'id = "arm{cpu}"',
             f'cpu = "arm{cpu}"', f'isa = "{isa}"', f'load_address = {base:#010x}',
             f'size = {size:#x}', f'entry_pc = {entry:#010x}',
             'authoritative_entry_points = false', '', '[identity]',
             f'sha1 = "{hashlib.sha1(data).hexdigest()}"']
    for target, source, length in rows:
        lines.extend(['', '[[code_copy]]', f'runtime_start = {target:#010x}',
                      f'source_start = {source:#010x}', f'size = {length:#x}'])
        if cpu == 7 or target < 0x02000000:
            regions.append((target, data[source-base:source-base+length]))
    for key in sorted(set(seeds(data, regions)) | {entry}):
        mode = 'thumb' if key & 1 else 'arm'
        lines.extend(['', '[[entry_point]]', f'addr = {key & ~1:#010x}', f'mode = "{mode}"'])
    return '\n'.join(lines) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('rom', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    # Read only through the last CPU image.
    with args.rom.open('rb') as f:
        header = f.read(64)
        if len(header) < 64:
            parser.error('short header')
        ends = [sum(unpack_from('<I8xI', header, i)) for i in (32, 48)]
        if max(ends) > args.rom.stat().st_size:
            parser.error('truncated CPU image')
        rom = header + f.read(max(0, max(ends)-64))
    results = {cpu: config(rom, cpu) for cpu in (7, 9)}
    args.output.mkdir(parents=True, exist_ok=True)
    for cpu, result in results.items():
        (args.output / f'arm{cpu}.toml').write_bytes(result.encode('ascii'))


if __name__ == '__main__':
    main()
