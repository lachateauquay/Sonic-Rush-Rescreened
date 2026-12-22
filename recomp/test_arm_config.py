import struct
import unittest

from arm_config import copies, config, seeds


class TestDiscovery(unittest.TestCase):
    def test_signed_calls(self):
        data = struct.pack('<IIHHHH', 0xe92d4010, 0xebfffffd,
                           0xb510, 0x4770, 0xf7ff, 0xfffc)
        self.assertEqual(seeds(data, [(0x1000, data)]), [0x1000, 0x1009])

    def test_dispatch(self):
        data = struct.pack("<IIIIHH", 0xe59fc004, 0xe59f0000, 0xe12fff1c,
                           0x1011, 0xb510, 0xb084)
        self.assertEqual(seeds(data, [(0x1000, data)]), [0x1000, 0x1011])
        self.assertEqual(seeds(data[:12], [(0x1000, data[:12])]), [])

    def test_copy(self):
        data = struct.pack('<7I', 16, 28, 12, 0, 4096, 4, 0)
        self.assertEqual(copies(data, 0), [(4096, 12, 4)])
        with self.assertRaises(ValueError):
            copies(data[:20] + bytes(8), 0)

    def test_header(self):
        rom = bytearray(68)
        struct.pack_into('<4I', rom, 32, 64, 4096, 4096, 4)
        self.assertIn('entry_pc = 0x00001000', config(rom, 9))
        for n in (20, 67):
            with self.assertRaises(ValueError):
                config(rom[:n], 9)


if __name__ == '__main__':
    unittest.main()
