"""Pinned Windows development SDKs for the two SDL GPU backends."""
from pathlib import Path
import hashlib
import os
import subprocess
import urllib.request
import zipfile

SDK = "SDL3-3.4.20"
ARCHIVES = [
    ("libsdl-org/SDL", "release-3.4.20", "SDL3-devel-3.4.20-mingw.zip",
     "5d321d3d2d499cfabad3023921e4b56bbec03558060f4e195ce626d200126442"),
    ("microsoft/DirectXShaderCompiler", "v1.10.2611", "dxc_2026_11_26.zip",
     "c3a3a2ae487b80907671eb2b141749a875fe316f50de228d1bf20eb96374f113"),
]


def prepare(out, here):
    gpu = out / "gpu"
    cache = Path(os.environ.get("RUSH_GPU_CACHE", out))
    cache.mkdir(parents=True,exist_ok=True)
    for repo, tag, name, sha in ARCHIVES:
        path = cache / name
        if not path.exists():
            url = f"https://github.com/{repo}/releases/download/{tag}/{name}"
            tmp = path.with_suffix(".part")
            urllib.request.urlretrieve(url, tmp)
            if hashlib.sha256(tmp.read_bytes()).hexdigest() != sha:
                raise ValueError(name)
            tmp.replace(path)
        if hashlib.sha256(path.read_bytes()).hexdigest() != sha:
            raise ValueError(name)
        with zipfile.ZipFile(path) as package:
            for item in package.namelist():
                if ("x86_64-w64-mingw32/" in item or "bin/x64/" in item or "LICENSE" in item):
                    if not (gpu/item).exists():
                        package.extract(item, gpu)
    dxc = gpu / "bin/x64/dxc.exe"
    arrays = []
    for fmt in ("dxil", "spirv"):
        for entry, profile in (("vertex","vs_6_0"),("pixel","ps_6_0")):
            shader = out / (entry+"."+fmt)
            args = ["-spirv"] if fmt=="spirv" else []
            subprocess.run([dxc, "-T",profile, "-E",entry,"-DSDL_GPU=1",*args,
                            "-Fo",shader,here/"display.hlsl"],check=True)
            arrays.append(f"static const unsigned char {entry}_{fmt}[]={{"+
                          ",".join(map(str,shader.read_bytes()))+"};\n")
    target = out / "modern.inc"
    contents = "".join(arrays)
    if not target.exists() or target.read_text() != contents:
        target.write_text(contents)
    return gpu / SDK / "x86_64-w64-mingw32"
