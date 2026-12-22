"""Prepare the two patched melonDS shader inputs without a ROM or generated banks."""
import json
import os
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory
import urllib.request
from zipfile import ZipFile

from builder import download, digest

OUT = Path("build/recomp")
VENDOR = Path("runner/vendor/melonds")
FILES = {
    "GPU3D_Compute.cpp": "9db39a2f4e74c908ce29bdbcfcf3ac877550f4a747fc9700e7681327f4638b02",
    "GPU3D_Compute_shaders.h": "6002bb48726c43b3b220986321ec46eea8d806f8763c449c8a388305e9074b36",
}
PATCHES = ["ndsrecomp-runner", "sonic-compact-2160p-wide-tiles", "sonic-fast-perspective-factor"]


def read_member(archive, relative):
    name, = [n for n in archive.namelist() if n.partition("/")[2] == str(relative)]
    return archive.read(name)


def main():
    lock = json.loads(Path("recomp/windows/downloads.json").read_text())
    cache = OUT / "portable"
    nds = next(key for key in lock if key.startswith("deps/ndsrecomp-"))
    destination = OUT / "host/nds" / VENDOR
    if (destination / "GPU3D_Compute.android-base").exists():
        raise SystemExit("Use a clean builder checkout, separate from generated game code.")
    destination.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=OUT) as tmp:
        base = Path(tmp)
        (base / VENDOR).mkdir(parents=True)
        with ZipFile(download(cache, nds, *lock[nds])) as archive:
            for name in FILES:
                (base / VENDOR / name).write_bytes(read_member(archive, (VENDOR/name).as_posix()))
        with ZipFile(download(cache, "upstream", *lock["upstream"])) as archive:
            for patch in PATCHES:
                data = read_member(archive, "patches/" + patch + ".patch")
                subprocess.run(["git", "apply", "--whitespace=nowarn",
                                *["--include=" + (VENDOR/name).as_posix() for name in FILES], "-"],
                               input=data, cwd=base, check=True,
                               env=dict(os.environ, GIT_CEILING_DIRECTORIES=str(base.resolve().parent)))
        for name in FILES:
            if digest(base / VENDOR / name) != FILES[name]:
                raise ValueError("Unexpected patched renderer source " + name)
            shutil.copyfile(base / VENDOR / name, destination / name)
    terms = OUT / "repository.xml"
    if not terms.exists():
        with urllib.request.urlopen("https://dl.google.com/android/repository/repository2-3.xml",
                                    timeout=60) as response:
            terms.write_bytes(response.read())


if __name__ == "__main__":
    main()
