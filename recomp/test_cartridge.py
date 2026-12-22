import unittest
from struct import pack
from cartridge import Rom, Narc, maybe_decompress


def archive():
    def block(tag, body):
        return tag + pack('<I', len(body)+8) + body
    tables = (block(b'BTAF', pack('<III', 1, 0, 3)) +
              block(b'BTNF', pack('<IHH', 8, 0, 1) + b'\x01x\0') +
              block(b'GMIF', b'abc'))
    return pack('<4s4xIHH', b'NARC', 16+len(tables), 16, 3) + tables


class Tests(unittest.TestCase):
    def test_rom(self):
        names = pack('<IHHIHH', 16, 1, 2, 21, 1, 0xf000) + b'\x81d\x01\xf0\0\x01x\0'
        header = bytes(64) + pack('<6I', 136, len(names), 88, 16, 104, 32)
        fat = pack('<4I', 0, 1, 1, 3)
        image = header + fat + pack('<II16xI4x', 3, 123, 0) + names
        rom = Rom(image)
        self.assertEqual(rom.files[1], ('/d/x', 1, 3))
        self.assertEqual(rom.arm9_overlays[3], (0, 123))
        with self.assertRaises(ValueError):
            Rom(image.replace(b'\x81d\x01', b'\x81d\x00'))

    def test_archive(self):
        self.assertEqual(Narc(archive()).files, [('x', b'abc')])
        for invalid in [archive()[:-1], archive().replace(b'GMIF', b'ABCD')]:
            with self.assertRaises(ValueError):
                Narc(invalid)

    def test_lz(self):
        self.assertEqual(maybe_decompress(bytes.fromhex('10080000 20 6162 3001')), b'abababab')
        for raw in [b'plain', bytes.fromhex('10223344ff')]:
            self.assertEqual(maybe_decompress(raw), raw)
        for invalid in ['10040000 40 61 0002', '10040000 00 61']:
            with self.assertRaises(ValueError):
                maybe_decompress(bytes.fromhex(invalid))
