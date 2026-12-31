"""Build an Android APK or Windows game ZIP from the user cartridge."""
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import threading
import time
import urllib.request
import zipfile

ROM_SHA = "9fb3c797f08fd69d7f52f1266d2f0ab6c37727a3b4e808910d5d5a9599b26986"


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def bank_digest(path):
    result = hashlib.sha256()
    for item in sorted(path.iterdir(), key=lambda f: f.name):
        if item.is_file():
            result.update(item.name.encode() + b"\0")
            result.update(bytes.fromhex(digest(item)))
    return result.hexdigest()


def cached_archive(cache, name, expected):
    path = cache / (name if name.startswith("deps/") else name + ".zip")
    return path, path.is_file() and digest(path) == expected


_progress_lock = threading.Lock()


def report_dependency(action, name):
    # The launcher reads one status per line from four concurrent workers.
    with _progress_lock:
        sys.stdout.write(f"{action} {name}\n")
        sys.stdout.flush()


def download(cache, name, url, expected):
    path, valid = cached_archive(cache, name, expected)
    if valid:
        return path
    path.parent.mkdir(exist_ok=True, parents=True)
    report_dependency("Downloading", name)
    tmp = path.with_suffix(".part")
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=120) as response, tmp.open("wb") as out:
                shutil.copyfileobj(response, out, 1024 * 1024)
            if digest(tmp) != expected:
                raise ValueError("Unexpected SHA-256 for " + name)
            tmp.replace(path)
            return path
        except OSError:
            if attempt == 2:
                raise
            time.sleep(2 ** attempt)


def sdk_preflight(root, cache, lock):
    # Decide before any download workers start. A stale ZIP also causes a
    # download, even if all three filenames are already present.
    verified = {}
    for name in ("ndk", "platform", "tools"):
        path, valid = cached_archive(cache, name, lock[name][1])
        if valid:
            verified[name] = path
    if len(verified) != 3:
        gui = "--gui" in sys.argv[3:]
        if gui:
            print("@sdk-license", flush=True)
        else:
            print("Requires a 1.6 GiB download and 15 GiB of free space.")
            # An external editor can keep the temporary workspace locked.
            print((root / "android-sdk-license.txt").read_text(encoding="utf8"), flush=True)
        try:
            answer = input() if gui else input("Do you accept the Android SDK agreement? Type YES to continue: ")
        except EOFError:
            answer = ""
        if answer.strip() != "YES":
            raise SystemExit("Cancelled before downloading tools.")
    return verified


def prepare(root, cache, target="android"):
    lock = json.loads((root / "recomp/windows/downloads.json").read_text())
    if target == "windows":
        lock = {k:v for k,v in lock.items() if k not in ("platform","tools","ndk","jdk","pwsh")}
        verified = {}
    else:
        verified = sdk_preflight(root, cache, lock)
    destinations = {"ndk": "sdk/ndk/29.0.14206865", "platform": "sdk/platforms/android-35",
                    "tools": "sdk/build-tools/35.0.0", "jdk": "jdk", "mingw": "mingw",
                    "upstream": "rush05-review", "git": "git", "pwsh": "pwsh"}
    def install(name):
        url, sha = lock[name]
        path = verified.get(name) or download(cache, name, url, sha)
        if name.startswith("deps/"):
            return
        target = root / destinations[name]
        report_dependency("Unpacking", name)
        with zipfile.ZipFile(path) as archive:
            if name in ("git", "pwsh"):
                archive.extractall(target)
            else:
                tmp = root / ("extract-" + name)
                archive.extractall(tmp)
                child, = tmp.iterdir()
                target.parent.mkdir(exist_ok=True, parents=True)
                child.rename(target)
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        list(pool.map(install, [name for name in lock if name != "python"]))


WINDOWS_FILES = ("SonicRushRescreened.exe", "game.nds", "game.toml", "lcd-font.bin",
                 "viewport-art.bin", "desktop-bars.bin", "SDL3.dll", "SDL3-LICENSE.txt")


def verify_apk_abi(archive, abi):
    library = f"lib/{abi}/libnds_runner.so"
    libraries = [name for name in archive.namelist() if name.startswith("lib/") and name.endswith(".so")]
    if libraries != [library]:
        raise ValueError(f"Expected one {abi} runner in the local APK")
    with archive.open(library) as stream:
        header = stream.read(20)
    elf_class, machine = (1, 40) if abi == "armeabi-v7a" else (2, 183)
    if (header[:7] != b"\x7fELF" + bytes((elf_class, 1, 1)) or
            int.from_bytes(header[16:18], "little") != 3 or
            int.from_bytes(header[18:20], "little") != machine):
        raise ValueError(f"Incorrect ELF architecture for {abi}")


def verify_apk_rom(apk, abi=None):
    with zipfile.ZipFile(apk) as archive:
        if abi:
            verify_apk_abi(archive, abi)
        if [n for n in archive.namelist() if n.lower().endswith(".nds")] != ["assets/game.nds"]:
            raise ValueError("Expected one ROM in the local APK")
        with archive.open("assets/game.nds") as stream:
            if hashlib.file_digest(stream, "sha256").hexdigest() != ROM_SHA:
                raise ValueError("Incorrect ROM in the local APK")


def windows_zip(play, destination):
    # Never archive the directory wholesale. Saves, keys and logs are private.
    with zipfile.ZipFile(destination, "w", zipfile.ZIP_DEFLATED, compresslevel=1) as archive:
        for name in WINDOWS_FILES:
            archive.write(play / name, "Sonic Rush Rescreened/" + name)
    with zipfile.ZipFile(destination) as archive:
        if archive.testzip() is not None:
            raise ValueError("The Windows ZIP could not be verified.")


def build(root, home, rom, target="android"):
    if target not in ("android", "android-armv7", "windows", "both"):
        raise ValueError("Choose android, android-armv7, windows or both.")
    abi, arch = ("armeabi-v7a", "ARMv7") if target == "android-armv7" else ("arm64-v8a", "ARM64")
    apk_name = f"Rush-{arch}.apk"
    build_windows = target in ("windows", "both")
    if rom.stat().st_size != 67108864 or digest(rom) != ROM_SHA:
        raise ValueError("Select an unmodified USA rev 0 .nds (64 MiB).")
    if shutil.disk_usage(root).free < 15 * 1024**3:
        raise ValueError("Free at least 15 GiB on the builder drive.")
    cache = home / "cache"
    prepare(root, cache, target)
    # GCC's if-exists spec splits the optional default manifest path on
    # spaces even through a drive alias. Only the disposable host translator
    # uses MinGW. The Android manifest is packaged separately.
    manifest = root / "mingw/x86_64-w64-mingw32/lib/default-manifest.o"
    manifest.rename(manifest.with_suffix(".unused"))
    paths = [root / name for name in ("python", "pwsh", "mingw/bin", "git/cmd", "jdk/bin")]
    system = Path(os.environ["SystemRoot"])
    paths.extend([system / "System32", system, system / "System32/Wbem"])
    os.environ.update(PATH=os.pathsep.join(map(str, paths)), ANDROID_HOME=str(root / "sdk"),
                      RUSH_PORTABLE="1", JAVA_HOME=str(root / "jdk"), PYTHONUTF8="1", GIT_CONFIG_NOSYSTEM="1",
                      GIT_CONFIG_GLOBAL="NUL", RUSH_JOBS=str(min(8, os.cpu_count() or 2)))
    work = root / "build/recomp"
    (work / "deps").mkdir()
    for name in json.loads((root / "recomp/windows/downloads.json").read_text()):
        if name.startswith("deps/"):
            shutil.copyfile(cache / name, work / name)
    # Use a fixed local name so the user's filename never enters PowerShell.
    shutil.copyfile(rom, root / "input.nds")
    key = home / "KEEP FOR UPDATES.jks"
    if target != "windows" and key.exists():
        shutil.copyfile(key, work / key.name)
    with (home / "build.log").open("w", encoding="utf8") as log:
        def run(label, *cmd):
            print(label, flush=True)
            subprocess.run(cmd, cwd=root, stdout=log, stderr=subprocess.STDOUT, check=True)
        run("Translating the ROM...", "python", "recomp/generate.py", "rush05-review",
            "input.nds", "build/recomp/host")
        run("Preparing the game engine...", "python", "recomp/port.py")
        expected = "0374c813af16fd8b422c4d51e755f3567fe9457012b7db01fc098c617e0c045b"
        actual = bank_digest(work / "host/title-banks")
        if actual != expected:
            raise ValueError(f"Generated game code differs from the tested build ({actual}).")
        functions = bank_digest(work / "host/functions")
        if functions != "b047963e81ccd14730a8d2da03eebee86b24d0fd99e7d6aca760c7a7acc4a3d2":
            raise ValueError(f"Generated ARM9 functions differ from the tested build ({functions}).")
        if target != "windows":
            print("Building Android Apk", flush=True)
            run(f"Configuring {arch}...", "pwsh", "-NoProfile", "-File", "recomp/configure.ps1",
                "-Abi", abi)
            run(f"Compiling {arch}. This can take several minutes...", "ninja", "-C",
                f"build/recomp/{abi}", "-j", os.environ["RUSH_JOBS"], "nds_runner")
            run("Packaging and signing...", "pwsh", "-NoProfile", "-File", "recomp/package.ps1",
                "-Project", str(root / "rush05-review"), "-Rom", "input.nds", "-Abi", abi)
            run("Checking signature...", str(root / "jdk/bin/java.exe"), "-jar",
                str(root / "sdk/build-tools/35.0.0/lib/apksigner.jar"), "verify", str(work / "test.apk"))
            verify_apk_rom(work / "test.apk", abi)
        if build_windows:
            print("Building Windows ZIP", flush=True)
            assets = work / "assets"
            if target == "windows":
                assets.mkdir(exist_ok=True)
                shutil.copyfile(root / "input.nds", assets / "game.nds")
                shutil.copyfile(root / "rush05-review/config/game.toml", assets / "game.toml")
                run("Preparing artwork...", "python", "recomp/viewport_art.py", "input.nds",
                    str(assets / "viewport-art.bin"), "--lcd-font", str(assets / "lcd-font.bin"))
            os.environ["RUSH_GPU_CACHE"] = str(cache / "gpu")
            run("Compiling Windows x64...", "python", "recomp/desktop/build.py")
            print("Packaging Windows files...", flush=True)
            windows_zip(work / "desktop/play", work / "windows.zip")
    if target != "windows":
        if not key.exists():
            shutil.copyfile(work / key.name, key)
        (work / "test.apk").replace(home / apk_name)
        print("APK ready:", home / apk_name, flush=True)
    if build_windows:
        (work / "windows.zip").replace(home / "Sonic-Rush-Rescreened-PC.zip")
        print("Windows ZIP ready:", home / "Sonic-Rush-Rescreened-PC.zip", flush=True)


if __name__ == "__main__":
    try:
        target = next((a for a in sys.argv[3:] if a != "--gui"), "android")
        build(Path.cwd(), Path(sys.argv[1]), Path(sys.argv[2]), target)
    except (ValueError, OSError, subprocess.CalledProcessError, zipfile.BadZipFile) as exc:
        raise SystemExit(str(exc)) from None
