"""Audit the release EXE and APK payloads before publishing them."""
import argparse
from hashlib import file_digest
from io import BytesIO
import json
from pathlib import Path
import re
from zipfile import ZipFile

from package_picker import BUILD, MODULES, NOTICES, OUT, SCRIPTS, WINDOWS_ZIP, WINDOWS_ZIP_ENTRY
from touch_art import build as build_touch_art
from tempfile import TemporaryDirectory
from windows.builder import download


def require(condition, message):
    if not condition:
        raise ValueError(message)


def members(archive):
    entries = archive.namelist()
    require(len(entries) == len(set(entries)) and archive.testzip() is None,
            "Corrupt or duplicate ZIP members")
    return {entry for entry in entries if not entry.endswith("/")}


def check_scripts(archive, prefix="", windows=False):
    for name, source in SCRIPTS.items():
        if windows or not name.startswith("desktop/"):
            require(archive.read(prefix + name) == Path(source).read_bytes(),
                    f"Unexpected script contents: {name}")


def windows():
    binary = OUT / "SonicRushRescreened.exe"
    executable = binary.read_bytes()
    with ZipFile(WINDOWS_ZIP) as release:
        require(members(release) == {WINDOWS_ZIP_ENTRY}, "Unexpected Windows release archive contents")
        require(release.read(WINDOWS_ZIP_ENTRY) == executable, "Wrong Windows release executable")
    payload = (OUT / "windows-runtime.zip").read_bytes()
    require(executable.count(payload) == 1, "Wrong embedded Windows payload")
    lock = json.loads(Path("recomp/windows/downloads.json").read_text())
    python = download(BUILD / "portable", "python", *lock["python"])
    with ZipFile(BytesIO(payload)) as archive, ZipFile(python) as runtime:
        originals = {name for name in members(runtime) if not name.endswith("._pth")}
        expected = {"RushRuntime.exe", "SDL3.dll", "SDL3-LICENSE.txt", "game.toml",
                    "python/python313._pth", "scripts/desktop/__init__.py"}
        expected.update(notice.as_posix() for notice in NOTICES)
        expected.update("scripts/" + name for name in SCRIPTS)
        expected.update("python/" + name for name in originals)
        require(members(archive) == expected, "Unexpected Windows payload entries")
        for name in originals:
            require(archive.read("python/" + name) == runtime.read(name),
                    f"Unexpected Python runtime contents: {name}")
        require(archive.read("scripts/desktop/__init__.py") == b"", "Unexpected package marker")
        check_scripts(archive, "scripts/", windows=True)
    return WINDOWS_ZIP


def android(abi):
    binary = OUT / f"SonicRushRescreened-{abi}.apk"
    with ZipFile(binary) as archive:
        libraries = {f"lib/{abi}/lib{name}.so" for name in
                     {"artprep", "nds_runner", "python3.14", *("py" + m for m in MODULES)}}
        expected = {"assets/game.toml", "assets/rom-art.zip", "assets/rom-art-version",
                    "res/drawable-nodpi-v4/rescreened.png", "resources.arsc",
                    "AndroidManifest.xml", "classes.dex"}
        expected.update("assets/" + notice.as_posix() for notice in NOTICES)
        with TemporaryDirectory() as temporary:
            vectors = Path(temporary)
            build_touch_art(Path("recomp/touch_controls.svg"), vectors)
            expected.update(f"res/drawable-nodpi-v4/{path.name}" for path in vectors.glob("*.xml"))
        names = members(archive)
        signatures = {name for name in names if re.fullmatch(
            r"META-INF/(MANIFEST\.MF|[A-Z0-9_-]{1,8}\.(SF|RSA|DSA|EC))", name)}
        require(names - signatures == expected | libraries,
                f"Unexpected APK entries: {(names - signatures) ^ (expected | libraries)}")
        elf = {"arm64-v8a": b"\x02\x01", "armeabi-v7a": b"\x01\x01"}[abi]
        machine = {"arm64-v8a": 183, "armeabi-v7a": 40}[abi]
        for name in libraries:
            with archive.open(name) as library:
                header = library.read(20)
            require(header.startswith(b"\x7fELF" + elf) and
                    int.from_bytes(header[18:20], "little") == machine,
                    f"Wrong machine for {name}")
        with ZipFile(BytesIO(archive.read("assets/rom-art.zip"))) as worker:
            files = members(worker)
            require("LICENSE.txt" in files and all(
                name.endswith(".py") or name in {"LICENSE.txt", "object_rules.def"} for name in files),
                "Unexpected data in the Android artwork worker")
            check_scripts(worker)
    return binary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", nargs="+", choices=["windows", "arm64-v8a", "armeabi-v7a"])
    for target in parser.parse_args().target:
        artifact = windows() if target == "windows" else android(target)
        with artifact.open("rb") as stream:
            print(f"{file_digest(stream, 'sha256').hexdigest()}  {artifact.name}")
