"""GLES renderer build wiring for the pinned runner."""
from pathlib import Path

from renderer_patch import apply_renderer_patch


def patch_compute(runner):
    here = Path("recomp").resolve()
    shaders = Path("build/recomp/shaders").resolve()
    if not (shaders / "android_shaders.inc").exists():
        raise SystemExit("Run wsl python3 recomp/shaders.py first")
    with (runner / "Rush05Runner.cmake").open("a") as f:
        f.write(f"""
target_sources(nds_runner PRIVATE
    vendor/melonds/GPU3D_Compute.cpp vendor/melonds/GPU3D_Texcache.cpp
    vendor/melonds/GPU3D_TexcacheOpenGL.cpp vendor/melonds/xxhash/xxhash.c
    src/melonds_compute/GPU_OpenGL.cpp "{here.as_posix()}/compute.cpp")
target_compile_options(nds_runner PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:-DNDS_HAVE_COMPUTE_RENDERER=1;-I${{CMAKE_CURRENT_SOURCE_DIR}}/src/melonds_compute;-I{here.as_posix()};-I{shaders.as_posix()}>")
target_link_libraries(nds_runner PRIVATE EGL GLESv3)
""")

    for name in ("vram", "GPU3D", "GPU3D-h", "GPU3D_Soft", "GPU3D-soft-frame", "PlatformOGL",
                 "GPU3D_TexcacheOpenGL", "GPU3D_Compute", "gpu3d-gles"):
        apply_renderer_patch(runner, name)
