import unittest
from struct import pack
from animation import Bac, RenderState, render, _block


def sample():
    table = pack("<II",4,0)
    layout = pack("<HH6h",2,0,-3,-4,5,4,3,4) + bytes(16)
    palette = pack("<I3H",6<<8,0,31,31<<5)
    tiles = pack("<I",64<<8) + bytes([1])+bytes(31)+bytes([34])+bytes(31)
    show = pack("<6H",0,12,2,1,7,0)
    script = (pack("<HHI",1,8,4) + pack("<HHIHH",2,12,4,2,0)
              + pack("<HHIHH",3,12,4,3,0) + show + show)
    sections = bytearray()
    offsets = []
    for part in (table,script,layout,palette,tiles):
        offsets.append(24+len(sections))
        sections.extend(pack("<I",len(part)+4)+part)
    return b"BAC\n"+pack("<5I",*offsets)+sections


class Tests(unittest.TestCase):
    def test_priority_and_reuse(self):
        bac = Bac(sample())
        anim, = bac.animations
        state = RenderState(bac,anim)
        self.assertEqual(len(anim.frames),2)
        for frame in anim.frames:
            state.apply(frame)
            image = render(bac,anim,state,frame)
            self.assertEqual(frame.duration,7)
            self.assertEqual((image["ox"],image["oy"]),(3,4))
            self.assertEqual(image["rgba"][:12],bytes.fromhex("ff0000ff 00ff00ff 00000000"))

    def test_indexed_bank(self):
        bac = Bac(sample())
        layout = bytearray(bac.layouts)
        layout[6] = 1
        layout[24] = 1
        # Address 1 must select the third 32-byte tile.
        bac.graphics = bytes(4) + pack("<I",96<<8) + bytes([17])*64 + bytes([34])*32
        bac.layouts = layout
        anim, = bac.animations
        frame = anim.frames[0]
        frame.tiles = [(4,1,0)]
        state = RenderState(bac,anim)
        state.apply(frame)
        image = render(bac,anim,state,frame)
        self.assertEqual(image["rgba"][:4],bytes.fromhex("00ff00ff"))

    def test_lz(self):
        self.assertEqual(_block(bytes.fromhex("10050000 40 61 1000"),0),b"aaaaa")
        with self.assertRaises(ValueError):
            _block(bytes.fromhex("10050000 80 1000"),0)

    def test_bad_input(self):
        data = sample()
        for bad in (b"",data[:-1],data[:42]+bytes(2)+data[44:]):
            with self.assertRaises(ValueError):
                Bac(bad)


if __name__ == "__main__":
    unittest.main()
