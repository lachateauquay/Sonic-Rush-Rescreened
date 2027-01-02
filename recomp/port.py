from pathlib import Path
runner=Path('build/recomp/host/nds/runner')
cmake=runner/'CMakeLists.txt'
s=cmake.read_text().replace('add_executable(nds_runner\n','add_library(nds_runner SHARED\n').replace('    src/runtime_exports.def','')
from host_network import configure as configure_network
cmake.write_text(configure_network(runner,s))
(runner/'Rush05Runner.cmake').write_text('target_link_libraries(nds_runner PRIVATE log android aaudio)\n')
with (runner/'Rush05Runner.cmake').open('a') as f:
    sources = ("menu_composer.cpp", "bridge.cpp", "android_profile.cpp")
    files = " ".join(f'"{Path("recomp", name).resolve().as_posix()}"' for name in sources)
    f.write(f'target_sources(nds_runner PRIVATE src/sonic_diag_log.cpp {files})\n')
main=runner/'src/main.cpp'
s=main.read_text()
s=s.replace('debug_pump_start(port);','').replace('debug_pump_stop();','')
s=s.replace('interactive SDL mode','interactive Android mode').replace(
    'const int rc = nds_run_interactive_frontend(frontend_options);',
    'extern int android_frontend();\n        const int rc = android_frontend();')
assert 'android_frontend();' in s
main.write_text(s)
# Bind calls between generated banks and the runtime within the library.
with (runner/'Rush05Runner.cmake').open('a') as f:
    f.write('target_link_options(nds_runner PRIVATE "-Wl,--version-script='+Path("recomp/android.map").absolute().as_posix()+'")\n')
from effects import patch_effects
from renderer_patch import apply_renderer_patch
patch_effects(runner)
apply_renderer_patch(runner, "io-timing")
with (runner/'Rush05Runner.cmake').open('a') as f:
    f.write("""
target_compile_options(nds_runner PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-flto=thin;-g0>")
target_link_options(nds_runner PRIVATE "-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/thin-cache")
""")
    f.write(f'include("{Path("recomp/android_pgo.cmake").resolve().as_posix()}")\n')
from compute import patch_compute
patch_compute(runner)
# The launcher compares the translated banks before the hooks below go in.
from windows.builder import bank_digest
Path('build/recomp/host/bank-digest.txt').write_text(bank_digest(Path('build/recomp/host/title-banks')))
from substep import patch_motion, patch_substeps, patch_task_park
patch_substeps(runner)
patch_task_park(Path('build/recomp/host/title-banks'))
patch_motion(Path('build/recomp/host/title-banks'))
# Last, because it reads the finished banks.
from fast_runtime import patch_fast_runtime
patch_fast_runtime(runner)
import subprocess, sys
rom = next(path for path in ('build/recomp/assets/game.nds', 'input.nds') if Path(path).exists())
subprocess.run([sys.executable, 'recomp/fastbank.py', rom, 'build/recomp/host/title-banks',
                'build/recomp/host/images/arm9.bin', 'build/recomp/host/title-fast'], check=True)

# Use the pinned USA task detector and LCD routing without SDL. Keep all
# camera and object-loader hooks untouched so game simulation stays native.
src = runner / "src"
video = (src / "sonic_pc_video.inc").read_text(encoding="utf8")
settings = (src / "sonic_pc_settings.cpp").read_text(encoding="utf8")
focus = settings.index("int sonic_pc_focus_screen(")
(src/"android_scene.inc").write_text(
    video[:video.index("class SonicContinuousCamera")]
    + video[video.index("struct SonicFrameView"):video.index("struct SonicLcdPrediction")]
    + video[video.index("SonicFrameView sonic_frame_view("):video.index("#if defined(NDS_HAVE_SDL3)")]
    + settings[focus:settings.index("\n}",focus)+2], encoding="utf8")
