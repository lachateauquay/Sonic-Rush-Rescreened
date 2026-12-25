"""Compile the maintained GLES compute sources into the Android shader table."""
from concurrent.futures import ThreadPoolExecutor
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess


SOURCE = Path(__file__).resolve().with_name("shader_src")
PREAMBLE = """#version 430 core
#define ScreenWidth 256
#define ScreenHeight 192
#define RasterWidth 256
#define RasterHeight 192
#define NativeWidth 256
#define MaxWorkTiles 12288
"""


def programs():
    def body(name):
        source = (SOURCE / f"{name}.glsl").read_text(encoding="utf8")
        return source.split("*/\n", 1)[1]

    variants = json.loads((SOURCE / "variants.json").read_text(encoding="utf8"))
    common = body("Common")
    for name, defines in variants:
        yield PREAMBLE + "".join(f"#define {key}\n" for key in defines) + common + body(name)


def compile_program(output, cross, index, program):
    source = output / f"{index}.comp"
    binary = output / f"{index}.spv"
    es = output / f"{index}.es.comp"
    source.write_text(program, encoding="utf8")
    subprocess.run(["glslangValidator", "-G", "--auto-map-locations", source, "-o", binary], check=True)
    code = subprocess.check_output([cross, binary, "--es", "--version", "310"], text=True)
    # ES accepts binding on an image or SSBO. SPIRV-Cross also emits the
    # desktop input location on some qualified image uniforms.
    code = re.sub(r"layout\(location = \d+, binding =", "layout(binding =", code)
    es.write_text(code, encoding="utf8")
    subprocess.run(["glslangValidator", es], check=True)
    return 'R"GLSL(' + code + ')GLSL",\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=Path("build/recomp/shaders"))
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    cross = shutil.which("spirv-cross") or Path("build/recomp/cross/usr/bin/spirv-cross").resolve()
    with ThreadPoolExecutor(6) as pool:
        entries = pool.map(lambda item: compile_program(output, cross, *item), enumerate(programs()))
        (output / "android_shaders.inc").write_text("".join(entries), encoding="utf8")


if __name__ == "__main__":
    main()
