"""Offline contract tests for the Windows ROM-to-APK launcher."""
import hashlib
import io
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from zipfile import ZipFile

from recomp.windows import builder


import tempfile

from recomp.bank_hooks import patch_pause_menu


class PauseBankTest(unittest.TestCase):
    def test_unique_target_across_generator_layouts(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            anchor = "L_02055D54:\n    g_cpu.R[0] = _v_02055D54;\n"
            with self.assertRaises(ValueError):
                patch_pause_menu(root)
            for suffix in ("15", "19", "21"):
                bank = root / f"sonic_arm9_main_{suffix}.c"
                bank.write_text(anchor)
                patch_pause_menu(root)
                first = bank.read_bytes()
                self.assertEqual(first.count(b"_v_02055D54 |= 2u;"), 1)
                patch_pause_menu(root)
                self.assertEqual(bank.read_bytes(), first)
                bank.write_text(anchor * 2)
                with self.assertRaises(ValueError):
                    patch_pause_menu(root)
                bank.unlink()
            for suffix in ("15", "19"):
                (root / f"sonic_arm9_main_{suffix}.c").write_text(anchor)
            with self.assertRaises(ValueError):
                patch_pause_menu(root)


class WindowsBuilder(unittest.TestCase):
    def test_parallel_status_lines(self):
        writes = []
        names = [f"deps/tool-{i}.zip" for i in range(32)]
        with patch.object(builder.sys, "stdout") as stream:
            stream.write.side_effect = writes.append
            with builder.concurrent.futures.ThreadPoolExecutor(4) as pool:
                list(pool.map(lambda name: builder.report_dependency("Downloading", name), names))
            self.assertEqual(stream.flush.call_count, len(names))
        self.assertCountEqual(writes, [f"Downloading {name}\n" for name in names])

    def test_local_apk_requires_exactly_one_verified_rom(self):
        with TemporaryDirectory() as temp, patch.object(builder, "ROM_SHA", hashlib.sha256(b"test").hexdigest()):
            apk = Path(temp) / "local.apk"
            for entries in ({}, {"assets/game.nds": b"bad"},
                            {"assets/game.nds": b"test", "extra.NDS": b"test"},
                            {"assets/game.nds": b"test"}):
                with ZipFile(apk, "w") as z:
                    for name, content in entries.items():
                        z.writestr(name, content)
                if entries == {"assets/game.nds": b"test"}:
                    builder.verify_apk_rom(apk)
                else:
                    with self.assertRaises(ValueError):
                        builder.verify_apk_rom(apk)

    def test_offline_clean_setup_then_cached_rebuild(self):
        # Synthetic archives and terms only. Exercise the real extraction
        # layout and a second workspace sharing just the download cache.
        archives = {}
        lock = {}
        for name in ("ndk", "platform", "tools", "pwsh", "deps/demo.jar"):
            data = io.BytesIO()
            with ZipFile(data, "w") as archive:
                archive.writestr("tool" if name == "pwsh" else "package/tool", name)
            url = "https://example.invalid/" + name
            archives[url] = data.getvalue()
            lock[name] = [url, hashlib.sha256(archives[url]).hexdigest()]
        with TemporaryDirectory() as tmp, patch("builtins.print") as show, \
                patch("builtins.input", return_value="YES") as answer, \
                patch("urllib.request.urlopen", side_effect=lambda url, timeout: io.BytesIO(archives[url])) as get:
            cache = Path(tmp) / "cache"
            for attempt in ("first run", "cached"):
                root = Path(tmp) / attempt
                config = root / "recomp/windows/downloads.json"
                config.parent.mkdir(parents=True)
                config.write_text(json.dumps(lock))
                (root / "android-sdk-license.txt").write_text("Test fixture")
                builder.prepare(root, cache)
                for folder, name in (("sdk/ndk/29.0.14206865", "ndk"),
                                     ("sdk/platforms/android-35", "platform"),
                                     ("sdk/build-tools/35.0.0", "tools"), ("pwsh", "pwsh")):
                    self.assertEqual((root / folder / "tool").read_text(), name)
                self.assertEqual(builder.digest(cache / "deps/demo.jar"), lock["deps/demo.jar"][1])
                self.assertEqual(get.call_count, len(lock))
            answer.assert_called_once()
            show.assert_any_call("Test fixture", flush=True)

    def test_sdk_preflight_before_downloads(self):
        pins = {name: ["https://example.invalid", hashlib.sha256(b"valid").hexdigest()]
                for name in ("ndk", "platform", "tools")}
        with TemporaryDirectory() as tmp, patch("builtins.print") as show, \
                patch("builtins.input") as answer, patch.object(builder, "download") as fetch:
            root = Path(tmp)
            cache = root / "cache"
            config = root / "recomp/windows/downloads.json"
            config.parent.mkdir(parents=True)
            config.write_text(json.dumps(pins))
            (root / "android-sdk-license.txt").write_text("Test SDK terms")
            answer.return_value = "NO"
            with self.assertRaisesRegex(SystemExit, "Cancelled"):
                builder.prepare(root, cache)
            show.assert_any_call("Test SDK terms", flush=True)
            fetch.assert_not_called()
            cache.mkdir()
            for name in pins:
                (cache / (name+".zip")).write_bytes(b"valid")
            show.reset_mock()
            self.assertEqual(set(builder.sdk_preflight(root, cache, pins)), set(pins))
            show.assert_not_called()
            (cache / "platform.zip").write_bytes(b"stale")
            answer.side_effect = EOFError
            with self.assertRaisesRegex(SystemExit, "Cancelled"):
                builder.prepare(root, cache)
            fetch.assert_not_called()
            answer.side_effect = None
            answer.return_value = "YES"
            self.assertEqual(set(builder.sdk_preflight(root, cache, pins)), {"ndk", "tools"})

    def test_windows_skips_android_tools(self):
        with TemporaryDirectory() as tmp, patch.object(builder, "sdk_preflight") as terms, \
                patch.object(builder, "download") as download:
            root = Path(tmp)
            pins = root / "recomp/windows/downloads.json"
            pins.parent.mkdir(parents=True)
            pins.write_text(json.dumps(dict.fromkeys(("platform", "tools", "ndk", "pwsh", "jdk"), [])))
            builder.prepare(root, root / "cache", "windows")
            terms.assert_not_called()
            download.assert_not_called()

    def test_pc_zip_includes_runtime_only(self):
        with TemporaryDirectory() as tmp:
            play = Path(tmp)
            for name in (*builder.WINDOWS_FILES, "KEEP FOR UPDATES.jks", "game.sav", "build.log"):
                (play / name).write_bytes(b"test")
            package = play / "game.zip"
            builder.windows_zip(play, package)
            with ZipFile(package) as archive:
                self.assertEqual(archive.namelist(), ["Sonic Rush Rescreened/" + name
                                                      for name in builder.WINDOWS_FILES])
                self.assertEqual(archive.read("Sonic Rush Rescreened/game.nds"), b"test")
            (play / "SDL3.dll").unlink()
            with self.assertRaises(FileNotFoundError):
                builder.windows_zip(play, package)

    def test_invalid_target_before_setup(self):
        with self.assertRaisesRegex(ValueError, "android, android-armv7, windows or both"):
            builder.build(None, None, None, "unknown")

    def test_portable_zip(self):
        out = Path("build/recomp/portable")
        package = out / "Sonic-Rush-Rescreened-Windows.zip"
        if not package.exists():
            self.skipTest("Run pack.py first")
        with ZipFile(package) as archive:
            self.assertEqual(archive.read("Sonic Rush Rescreened/RushBuilder.exe"),
                             (out / "RushBuilder.exe").read_bytes())
            self.assertEqual(archive.read("Sonic Rush Rescreened/PUT YOUR NDS ROM HERE.txt"), b"")
            self.assertEqual(len(archive.namelist()), 2)
        self.assertIn(builder.ROM_SHA, Path("recomp/windows/Launcher.cs").read_text())
        self.assertIn(builder.digest(package), (out / "SHA256SUMS.txt").read_text())

    def test_gui_sdk_prompt(self):
        pins = {name: ["unused", "unused"] for name in ("ndk", "platform", "tools")}
        with TemporaryDirectory() as tmp, patch("os.startfile", create=True) as show, \
                patch("sys.argv", ["builder.py", "home", "input.nds", "both", "--gui"]), \
                patch("builtins.input", side_effect=["NO", EOFError, "YES"]), \
                patch("builtins.print") as output:
            for _ in range(2):
                with self.assertRaisesRegex(SystemExit, "Cancelled"):
                    builder.sdk_preflight(Path(tmp), Path(tmp), pins)
            self.assertEqual(builder.sdk_preflight(Path(tmp), Path(tmp), pins), {})
            output.assert_called_with("@sdk-license", flush=True)
            self.assertEqual(output.call_count, 3)
            show.assert_not_called()

    def test_rejects_bad_input_before_setup(self):
        with TemporaryDirectory() as tmp, patch.object(builder, "prepare") as setup:
            root = Path(tmp)
            rom = root / "wrong.nds"
            rom.write_bytes(b"wrong region")
            with self.assertRaisesRegex(ValueError, "USA"):
                builder.build(root, root, rom)
            setup.assert_not_called()

    def test_no_external_readers_or_title_configs(self):
        lock = json.loads(Path("recomp/windows/downloads.json").read_text())
        for name, (url, _) in lock.items():
            self.assertFalse(name.startswith("tools/"))
            self.assertFalse(url.lower().endswith((".py", ".toml")))
            self.assertNotIn("/rushrecomp/", url.lower())
            self.assertNotIn("/sonic-rush-decomp/", url.lower())

    def test_pins_and_paths(self):
        lock = json.loads(Path("recomp/windows/downloads.json").read_text())
        self.assertEqual({k for k in lock if not k.startswith(("deps/", "tools/"))},
                         set("python upstream jdk mingw tools platform ndk git pwsh".split()))
        for name, (url, sha) in lock.items():
            self.assertNotIn("..", name)
            self.assertFalse(Path(name).is_absolute())
            self.assertTrue(url.startswith("https://"))
            self.assertRegex(sha, r"^[0-9a-f]{64}$")

    def test_download_checks_cache_and_fails_closed(self):
        with TemporaryDirectory() as tmp, patch("urllib.request.urlopen") as get:
            cache = Path(tmp)
            args = cache, "tool", "https://example.invalid", hashlib.sha256(b"ok").hexdigest()
            get.return_value = io.BytesIO(b"ok")
            path = builder.download(*args)
            self.assertEqual(builder.download(*args), path)
            get.assert_called_once()
            path.write_bytes(b"stale")
            get.return_value = io.BytesIO(b"wrong")
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                builder.download(*args)
            self.assertEqual(path.read_bytes(), b"stale")

    def test_apk_architecture_matches_selected_target(self):
        for abi, elf_class, machine in (("armeabi-v7a", 1, 40), ("arm64-v8a", 2, 183)):
            image = io.BytesIO()
            elf = b"\x7fELF" + bytes((elf_class, 1, 1)) + bytes(9)
            elf += bytes((3, 0, machine, 0))
            with ZipFile(image, "w") as archive:
                archive.writestr(f"lib/{abi}/libnds_runner.so", elf)
            with ZipFile(image) as archive:
                builder.verify_apk_abi(archive, abi)
                other = "arm64-v8a" if abi == "armeabi-v7a" else "armeabi-v7a"
                with self.assertRaises(ValueError):
                    builder.verify_apk_abi(archive, other)

    def test_bank_identity_includes_names_and_contents(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "a").write_bytes(b"data")
            initial = builder.bank_digest(folder)
            (folder / "a").rename(folder / "b")
            renamed = builder.bank_digest(folder)
            self.assertNotEqual(initial, renamed)
            (folder / "b").write_bytes(b"other")
            self.assertNotEqual(renamed, builder.bank_digest(folder))

    def test_staged_launcher_excludes_private_outputs(self):
        payload = Path("build/recomp/portable/payload.zip")
        if not payload.exists():
            self.skipTest("No staged Windows release")
        with ZipFile(payload) as archive:
            names = archive.namelist()
            self.assertEqual(len(names), len(set(names)))
            for name in names:
                self.assertNotIn("title-banks", name.lower())
                self.assertFalse(name.startswith("tools/"))
                self.assertNotIn(Path(name).suffix.lower(), {
                    ".nds", ".sav", ".jks", ".apk", ".bin", ".so", ".dex", ".png", ".p12"})
                if name.startswith(("recomp/", "tools/")):
                    self.assertEqual(archive.read(name), Path(name).read_bytes(), name)
            for required in ("python/python.exe", "python/LICENSE.txt", "LICENSE",
                             "recomp/windows/builder.py", "recomp/windows/downloads.json",
                             "build/recomp/shaders/android_shaders.inc", "android-sdk-license.txt"):
                self.assertIn(required, names)
