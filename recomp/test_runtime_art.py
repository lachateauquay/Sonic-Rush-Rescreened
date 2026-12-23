import hashlib
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from recomp import runtime_art


class ArtImport(unittest.TestCase):
    def test_wrong_rom_preserves_existing_import(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source = root / "input.nds"
            source.write_bytes(b"bad!")
            installed = root / "game.nds"
            installed.write_bytes(b"known")
            with patch.object(runtime_art,"ROM_SIZE",4):
                with self.assertRaisesRegex(ValueError,"unmodified"):
                    runtime_art.prepare(source,root,windows=True)
            self.assertEqual(installed.read_bytes(),b"known")
            self.assertEqual(sorted(p.name for p in root.iterdir()),["game.nds","input.nds"])

    def test_build_failure_preserves_art_and_save(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            source = root / "game.nds"
            source.write_bytes(b"rom")
            (root / "lcd-font.bin").write_bytes(b"font")
            (root / "rush.sav").write_bytes(b"save")
            with patch.object(runtime_art,"ROM_SIZE",3), \
                 patch.object(runtime_art,"USA_SHA256",hashlib.sha256(b"rom").hexdigest()), \
                 patch.object(runtime_art.Rom,"load"), \
                 patch.object(runtime_art,"build",side_effect=ValueError("bad art")):
                with self.assertRaisesRegex(ValueError,"bad art"):
                    runtime_art.prepare(source,root)
            self.assertEqual((root / "lcd-font.bin").read_bytes(),b"font")
            self.assertEqual((root / "rush.sav").read_bytes(),b"save")
