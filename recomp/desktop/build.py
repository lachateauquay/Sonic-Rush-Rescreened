"""Build the Windows host from the generated, Android-patched USA runner."""
from pathlib import Path
import argparse
import hashlib
import importlib.util
import os
import shutil
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).absolute().parent))
from gpu_sdk import prepare

parser = argparse.ArgumentParser(description=__doc__)
mode = parser.add_mutually_exclusive_group()
parser.add_argument("--runtime-only", action="store_true", help="stage the ROM-picker runtime")
mode.add_argument("--pgo", choices=("generate", "use"),
                  help="instrument or optimize the MinGW runner")
parser.add_argument("--output", type=Path, help="use the same build directory for both PGO phases")
parser.add_argument("--pgo-arm9-hot-bank", action="store_true",
                    help="also profile the sampled ARM9 coverage bank for an explicit GCC trial")
parser.add_argument("--configure-only", action="store_true", help="prepare the build graph without compiling")
args = parser.parse_args()
if args.pgo_arm9_hot_bank and args.pgo not in ("generate", "use"):
    parser.error("--pgo-arm9-hot-bank requires an explicit generate or use phase")
root = Path("build/recomp").absolute()
assets = root / "assets"
if not args.runtime_only:
    with (assets / "game.nds").open("rb") as rom:
        if hashlib.file_digest(rom, "sha256").hexdigest() != "9fb3c797f08fd69d7f52f1266d2f0ab6c37727a3b4e808910d5d5a9599b26986":
            raise ValueError("Desktop requires the USA revision 0 ROM")
host = root / "host"
out = (args.output or root / ("desktop-pgo" if args.pgo else "desktop")).resolve()
if out == host or host in out.parents:
    parser.error("Use a build directory outside the prepared host")
if args.pgo and out == root / "desktop":
    parser.error("Use a separate directory for the PGO build")
if args.pgo == "generate" and any(out.rglob("*.gcda")):
    parser.error("Use a fresh output directory to start a new training set")
if args.pgo == "use" and not any(out.rglob("*.gcda")):
    parser.error("Train the instrumented executable before using its profile")
src = out / "nds/runner"
base = host / "nds/runner"
for folder in ["cmake", "external", "generated", "vendor", "bios", "recompiler", "runner"]:
    shutil.copytree(host / "nds" / folder, out / "nds" / folder, dirs_exist_ok=True)
# Android replaces GL buffer layouts and readback with GLES-specific code.
# Restore the pinned desktop sources while preserving the shared geometry hooks.
sys.path.insert(0, str(Path(__file__).absolute().parent.parent))
from banner_icon import banner_ico, read_banner
from renderer_patch import apply_renderer_patch
if args.runtime_only:
    from public_icon import write_icon
    write_icon(out / "game.ico")
else:
    with (assets / "game.nds").open("rb") as rom:
        (out / "game.ico").write_bytes(banner_ico(*read_banner(rom)))
(out / "game.rc").write_text('1 ICON "game.ico"\n')
subprocess.run(["windres", "game.rc", "-O", "coff", "-o", "game-icon.obj"], cwd=out, check=True)

for name in ("PlatformOGL.h", "GPU3D_Compute.cpp", "GPU3D_TexcacheOpenGL.cpp"):
    path = src / "vendor/melonds" / name
    shutil.copyfile(path.with_suffix(".android-base"), path)
apply_renderer_patch(src, "GPU3D-compute-desktop")
apply_renderer_patch(src, "gpu3d-desktop")
# The desktop source replaces the shared one, so add the rollback to it again.
from substep import patch_substeps
patch_substeps(src)
cmake = (base / "CMakeLists.txt").read_text()
if "add_library(nds_runner SHARED" not in cmake:
    raise ValueError("Generate the Android host and run port.py first")
(src / "CMakeLists.txt").write_text(cmake.replace("add_library(nds_runner SHARED", "add_executable(nds_runner"))
here = Path(__file__).absolute().parent
from metadata import desktop_bars, modes
# The renderer and ROM-derived bar sheet must use the same indices.
(out/"resolutions.inc").write_text("".join(f"{{{w},{h}}},\n" for w,h in modes))
sdl = prepare(out, here)
(src / "Rush05Runner.cmake").write_text(f"""
# Keep the upstream interactive SDL frontend disabled. Only ComputeHost needs SDL.
set_property(SOURCE src/frontend.cpp APPEND PROPERTY COMPILE_OPTIONS "-UNDS_HAVE_SDL3")
set_property(SOURCE vendor/melonds/GPU3D.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "{root.as_posix()}/shaders")
target_sources(nds_runner PRIVATE "{out.as_posix()}/game-icon.obj" src/sonic_diag_log.cpp "{here.parent.as_posix()}/menu_composer.cpp" "{here.as_posix()}/windows.cpp")
target_sources(nds_runner PRIVATE "{here.as_posix()}/pgo.cpp")
set_property(SOURCE "{here.as_posix()}/pgo.cpp" APPEND PROPERTY COMPILE_OPTIONS -fno-profile-generate -fno-profile-use)
# The window loop waits on the emulator. Do not tie its edits to a training run.
set_property(SOURCE "{here.as_posix()}/windows.cpp" APPEND PROPERTY COMPILE_OPTIONS -fno-profile-use -Wno-error=missing-profile -Wno-coverage-mismatch)
target_include_directories(nds_runner PRIVATE "{out.as_posix()}" "{sdl.as_posix()}/include" "{here.parent.as_posix()}")
target_link_libraries(nds_runner PRIVATE winmm gdi32 user32 xinput9_1_0 d3d11 dxgi ole32 uuid "{sdl.as_posix()}/lib/libSDL3.dll.a")
target_compile_definitions(nds_runner PRIVATE NOMINMAX)
if(NDS_PGO_MODE STREQUAL "GENERATE")
    set_property(SOURCE "{here.as_posix()}/pgo.cpp" APPEND PROPERTY COMPILE_DEFINITIONS RUSH_GCC_TRAIN)
elseif(NDS_PGO_MODE STREQUAL "USE")
    target_compile_options(nds_runner PRIVATE -Werror=missing-profile)
endif()
# Straight-line ARM9 code. Its speed comes from the C itself, so it needs no profile.
file(GLOB fast_sources CONFIGURE_DEPENDS "{(host/"title-fast").as_posix()}/rush_fast_arm9_*.c")
add_library(nds_fast STATIC ${{fast_sources}})
set_source_files_properties(${{fast_sources}} PROPERTIES COMPILE_OPTIONS "-w;-O2;-g0" COMPILE_DEFINITIONS "NDS_STATIC_CPU=0")
target_include_directories(nds_fast PRIVATE "{here.parent.as_posix()}" $<TARGET_PROPERTY:nds_banks,INCLUDE_DIRECTORIES>)
target_link_libraries(nds_runner PRIVATE nds_fast)
target_compile_definitions(nds_runner PRIVATE RUSH_FAST_CODE=1)
if(RUSH_PGO_ARM9_HOT_BANK)
    set(hot_bank "${{NDS_TITLE_BANK_DIR}}/sonic_arm9_main_coverage_00.c")
    get_target_property(bank_sources nds_banks SOURCES)
    if(NOT hot_bank IN_LIST bank_sources)
        message(FATAL_ERROR "Expected the pinned ARM9 coverage bank")
    endif()
    if(NDS_PGO_MODE STREQUAL "GENERATE")
        set_property(SOURCE "${{hot_bank}}" APPEND PROPERTY
            COMPILE_OPTIONS -fprofile-generate -fprofile-update=atomic)
    else()
        set_property(SOURCE "${{hot_bank}}" APPEND PROPERTY
            COMPILE_OPTIONS -fprofile-use -fprofile-correction -fprofile-partial-training
                -Werror=missing-profile -Werror=coverage-mismatch)
    endif()
endif()
target_link_options(nds_runner PRIVATE -mwindows -static -Wl,--stack,16777216)
""")
compiler = out / "shaders.exe"
subprocess.run(["g++", here/"shaders.cpp", "-o", compiler, "-ld3dcompiler_47"], check=True)
subprocess.run([compiler, out/"display.inc"], check=True)
flags = dict(CMAKE_BUILD_TYPE="Release", NDS_BOOTSTRAP_FIRMWARE="ON",
             RUSH_PGO_ARM9_HOT_BANK="ON" if args.pgo_arm9_hot_bank else "OFF",
             NDS_PGO_MODE=(args.pgo or "off").upper(),
             NDS_ENABLE_COMPUTE_RENDERER="ON", NDS_SDL_BACKEND="SDL3", SDL3_DIR=sdl/"lib/cmake/SDL3",
             NDSRECOMP_COMPILE_JOBS=16, NDSRECOMP_COMPILER_CACHE="OFF", CMAKE_POLICY_VERSION_MINIMUM="3.5",
             CMAKE_C_FLAGS_RELEASE="-O1 -DNDEBUG", NDSRECOMP_TOMLPP_HEADER=root/"deps/toml.hpp",
             NDS_RECOMP_UI_ROOT=host/"ui", NDS_TITLE_BANK_DIR=host/"title-banks",
             NDS_TITLE_ROM_SHA1="bc617530bb9b6e4179f2e54d7816c38676812dde", NDS_TITLE_VERSION="rush05-recomp")
subprocess.run(["cmake","-G","Ninja","-S",src,"-B",out,*[f"-D{k}={str(v).replace(chr(92),'/')}" for k,v in flags.items()]],check=True)
if args.configure_only:
    sys.exit(0)
subprocess.run(["ninja","-C",out,"-j" + os.environ.get("RUSH_JOBS","16"),"nds_runner"],check=True)
default_play = out / ("training" if args.pgo == "generate" else "play")
play = Path(os.environ.get("RUSH_PLAY_DIR", default_play))
play.mkdir(exist_ok=True)
shutil.copy2(out / "nds_runner.exe", play / "SonicRushRescreened.exe")
shutil.copy2(sdl/"bin/SDL3.dll",play)
shutil.copy2(sdl.parent/"LICENSE.txt",play/"SDL3-LICENSE.txt")
if args.runtime_only:
    config = Path(os.environ.get("RUSH_GAME_CONFIG", "../rush05-review/config/game.toml"))
    shutil.copy2(config, play / "game.toml")
    print("ROM picker runtime:", play)
    sys.exit(0)
for name in ["game.toml", "game.nds", "viewport-art.bin", "lcd-font.bin"]:
    shutil.copy2(root / "assets" / name, play / name)
# The separated backdrops need three libraries the portable launcher does not
# carry. Without the file every stage keeps its single original backdrop.
if all(importlib.util.find_spec(name) for name in ("numpy", "scipy", "PIL")):
    subprocess.run([sys.executable, here.parent / "parallax_art.py", assets / "game.nds", play / "parallax-art.bin"], check=True)
else:
    print("Skipping parallax backdrops. Install numpy, scipy and pillow to build them.")
sys.path.insert(0, str(here.parent))
from viewport_art import Rom
(play / "desktop-bars.bin").write_bytes(desktop_bars(Rom.load(assets / "game.nds")))
print("Local development build:", play)
