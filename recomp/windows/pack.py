"""Package the Windows launcher from an explicit source allowlist. Run at repo root."""
from pathlib import Path
import json
import os
import subprocess
import xml.etree.ElementTree as ET
from zipfile import ZipFile, ZIP_DEFLATED

from builder import digest, download

OUT = Path("build/recomp/portable")
SOURCE = """
LICENSE NOTICE.md README.md TESTING.md ARCHITECTURE.md .gitattributes .gitignore
licenses/rush05-NOTICE.md licenses/ndsrecomp-MIT.txt licenses/recomp-ui-MIT.txt
recomp/windows/prepare.py recomp/windows/audit.py recomp/windows/test_builder.py
recomp/stage_inventory.py recomp/event_rendering.csv recomp/check_object_registry.py
recomp/check_margins.py recomp/test_cartridge.py recomp/test_animation.py recomp/test_arm_config.py
recomp/desktop/build.py recomp/desktop/gpu_sdk.py recomp/desktop/metadata.py recomp/desktop/windows.cpp
recomp/desktop/KEYMAP.md recomp/desktop/display.hlsl recomp/desktop/display.hpp recomp/desktop/layout.hpp
recomp/desktop/mouse.hpp recomp/desktop/test_mouse.py
recomp/desktop/modern.hpp recomp/desktop/options.hpp recomp/desktop/shaders.cpp
recomp/desktop/sound.hpp recomp/desktop/controller.hpp
recomp/AndroidManifest.xml recomp/android.map recomp/compute.cpp recomp/bridge.cpp
recomp/package.ps1 recomp/configure.ps1
recomp/windows/builder.py recomp/windows/downloads.json recomp/windows/Launcher.cs
recomp/windows/pack.py recomp/windows/check-gui.ps1 recomp/shaders.py
recomp/TouchOverlay.java
recomp/TouchPad.java
recomp/android_pgo.cmake
recomp/android_profile.cpp
recomp/boss_projection.inc
recomp/boss_story_probe.hpp
recomp/desktop/keyboard.hpp
recomp/desktop/pacing.hpp
recomp/desktop/stage.hlsl
recomp/stage_planes.hpp
recomp/desktop/pgo.cpp
recomp/desktop/pgo.hpp
recomp/margin_setup.inc
recomp/menu_composer.cpp
recomp/menu_composer.hpp
recomp/oam_rows.hpp
recomp/object_rules.def
recomp/object_rules.hpp
recomp/portal_probe.hpp
recomp/renderer_patch.py
recomp/rom_symbols.hpp
recomp/scene_probe.hpp
recomp/special_stage_input.hpp
recomp/special_stage_prompt.hpp
recomp/special_stage_targets.hpp
recomp/texture_handoff.hpp
recomp/touch_art.py
recomp/touch_controls.svg
recomp/rush_fast.h
recomp/stage_line.inc
recomp/world_hud.inc
recomp/world_margin_objects.inc
recomp/world_output.inc
recomp/world_scanout.inc
recomp/world_trace.inc
recomp/world_water.inc
""".split()
for suffix, stems in {
    "py": "generate port host_network test_host_network effects compute bank_hooks viewport_art banner_icon cartridge animation arm_config substep fastbank fast_runtime parallax_art",
    "java": "ControllerState Display DisplayOptions Effects FramePacing Game RomImport SaveDocuments VideoLayout",
    "hpp": "android_gl audio framing margins object_registry pause runner_view scenario scenery single_screen sprite_pass story_audit stretch viewport",
    "inc": "cells effects map_landscape margins parallax world",
}.items():
    SOURCE.extend("recomp/" + stem + "." + suffix for stem in stems.split())


for directory in ("recomp/renderer_patches", "recomp/shader_src"):
    SOURCE.extend(path.as_posix() for path in sorted(Path(directory).iterdir()) if path.is_file())


def pack():
    OUT.mkdir(parents=True, exist_ok=True)
    lock = json.loads(Path("recomp/windows/downloads.json").read_text())
    python = download(OUT, "python", *lock["python"])
    sdk = ET.parse("build/recomp/repository.xml")
    terms = sdk.find("license[@id='android-sdk-license']").text
    source = OUT / "RushBuilder-source.zip"
    with ZipFile(source, "w", ZIP_DEFLATED) as archive:
        for path in SOURCE:
            archive.write(path)
    payload = OUT / "payload.zip"
    with ZipFile(payload, "w", ZIP_DEFLATED) as archive, ZipFile(source) as src, ZipFile(python) as py:
        for name in src.namelist():
            archive.writestr(name, src.read(name))
        if not any(name.lower() == "license.txt" for name in py.namelist()):
            raise ValueError("Missing Python redistribution notice")
        for name in py.namelist():
            if not name.endswith("._pth"):
                archive.writestr("python/" + name, py.read(name))
        archive.writestr("python/python313._pth", "python313.zip\n.\n../recomp\n")
        archive.writestr("android-sdk-license.txt", terms)
        archive.write("build/recomp/shaders/android_shaders.inc")
    exe = OUT / "RushBuilder.exe"
    compiler = Path(os.environ["SystemRoot"]) / "Microsoft.NET/Framework64/v4.0.30319/csc.exe"
    subprocess.run([compiler, "/nologo", "/platform:x64", "/optimize+", "/target:winexe",
                    "/r:System.IO.Compression.dll", "/r:System.IO.Compression.FileSystem.dll",
                    "/r:System.Windows.Forms.dll", "/r:System.Drawing.dll", "/resource:" + str(payload) + ",payload",
                    "/out:" + str(exe), str(Path("recomp/windows/Launcher.cs"))], check=True)
    portable = OUT / "Sonic-Rush-Rescreened-Windows.zip"
    with ZipFile(portable, "w", ZIP_DEFLATED) as archive:
        archive.write(exe, "Sonic Rush Rescreened/RushBuilder.exe")
        archive.writestr("Sonic Rush Rescreened/PUT YOUR NDS ROM HERE.txt", b"")
    (OUT / "SHA256SUMS.txt").write_text("".join(digest(p) + "  " + p.name + "\n" for p in [portable, source]))


if __name__ == "__main__":
    pack()
