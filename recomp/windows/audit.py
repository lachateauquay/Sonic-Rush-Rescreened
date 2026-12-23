"""Check the release allowlist, corresponding source, and nested launcher resources."""
from io import BytesIO
from pathlib import Path
import re
import subprocess
from zipfile import ZipFile

from pack import OUT, SOURCE


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def members(z):
    names = z.namelist()
    require(len(names) == len(set(names)) and z.testzip() is None, "Bad or duplicate ZIP members")
    return set(names)


def audit():
    expected = set(SOURCE)
    repo_only = {"assets/sonic-rush-rescreened-banner.svg", "recomp/art_worker.c",
                 "recomp/package_picker.py", "recomp/runtime_art.py",
                 "recomp/test_runtime_art.py", "recomp/windows/RomPicker.cs",
                 "recomp/public_icon.py", "recomp/audit_picker.py", "recomp/build_armv7_python.sh",
                 "assets/sonic-rush-rescreened-icon.svg",
                 "assets/sonic-rush-rescreened-icon.png"}
    if Path(".git").exists():
        files = set(subprocess.check_output(["git", "ls-files"], text=True).splitlines())
        require(files == expected | repo_only, f"Unexpected tracked file set {files ^ (expected | repo_only)}")
    for name in expected | (repo_only-{"assets/sonic-rush-rescreened-icon.png"}):
        text = Path(name).read_text(encoding="utf-8")
        require(not re.search(r"(?i)(?:[A-Z]:[\\/](?:users|documents and settings)[\\/]|/home/[a-z0-9._-]+/|-----BEGIN [A-Z ]*PRIVATE KEY-----)", text),
                f"Private data in {name}")
    vendor = "build/recomp/host/nds/runner/vendor/melonds/"
    sources = expected | {vendor + f for f in ("GPU3D_Compute.cpp", "GPU3D_Compute_shaders.h")}
    with ZipFile(OUT / "RushBuilder-source.zip") as src:
        require(members(src) == sources, "Unexpected source payload")
        for name in sources:
            require(src.read(name) == Path(name).read_bytes(), "Source mismatch " + name)
    folder = "Sonic Rush Rescreened/"
    marker = folder + "PUT YOUR NDS ROM HERE.txt"
    exe = folder + "RushBuilder.exe"
    with ZipFile(OUT / "Sonic-Rush-Rescreened-Windows.zip") as release:
        require(members(release) == {exe, marker} and not release.read(marker), "Unexpected public ZIP contents")
        binary = release.read(exe)
        require(binary == (OUT / "RushBuilder.exe").read_bytes(), "Wrong launcher")
    payload = (OUT / "payload.zip").read_bytes()
    require(binary.count(payload) == 1, "Embedded resources mismatch")
    with ZipFile(BytesIO(payload)) as data, ZipFile(OUT / "python.zip") as runtime:
        python = {"python/" + n for n in runtime.namelist() if not n.endswith("._pth")}
        extras = {"python/python313._pth", "android-sdk-license.txt", "build/recomp/shaders/android_shaders.inc"}
        embedded = {("source/" if n.startswith("build/") else "") + n for n in sources}
        require(members(data) == python | extras | embedded, "Unexpected launcher payload")
        for name in python:
            require(data.read(name) == runtime.read(name[7:]), "Python payload mismatch")
        for name in sources:
            entry = ("source/" if name.startswith("build/") else "") + name
            require(data.read(entry) == Path(name).read_bytes(), "Embedded source mismatch " + name)
        require(data.read("build/recomp/shaders/android_shaders.inc") ==
                Path("build/recomp/shaders/android_shaders.inc").read_bytes(), "Shader mismatch")
    print(f"Verified {len(expected)} tracked sources, embedded resources and two-entry player ZIP")


if __name__ == "__main__":
    audit()
