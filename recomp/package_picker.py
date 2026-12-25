"""Package precompiled Windows or Android runners that import a USA ROM."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
from zipfile import ZipFile, ZIP_DEFLATED

from public_icon import write_icon
from windows.builder import download

BUILD = Path("build/recomp").resolve()
OUT = BUILD / "rom-picker"
SCRIPTS = {
    "runtime_art.py": "recomp/runtime_art.py",
    "viewport_art.py": "recomp/viewport_art.py",
    "desktop/metadata.py": "recomp/desktop/metadata.py",
    "object_rules.def": "recomp/object_rules.def",
    "animation.py": "recomp/animation.py",
    "cartridge.py": "recomp/cartridge.py",
}
ANDROID_PY = {
    "arm64-v8a": ("aarch64", "d842ed92a662e41f8008ad2ec6b0cb36e5872c64f073f5abfce7f8279a1c761c"),
    "x86_64": ("x86_64", "622415c0e241fc75bf32ee87f3e0b4fd96044a372c156021191a76e651c1bef4"),
}
MODULES = set("_struct _sha1 _sha2 _sha3 _md5 _blake2 math _random _bisect binascii zlib".split())
ANDROID_TARGETS = {"arm64-v8a": "aarch64", "armeabi-v7a": "armv7a", "x86_64": "x86_64"}
NOTICES = [Path("LICENSE"), Path("NOTICE.md"), *sorted(Path("licenses").glob("*.*"))]
WINDOWS_ZIP = OUT / "SonicRushRescreened-Windows-x64.zip"
WINDOWS_ZIP_ENTRY = "Sonic Rush Rescreened/SonicRushRescreened.exe"


def scripts(archive, prefix="", windows=False):
    for name, source in SCRIPTS.items():
        if not windows and name.startswith("desktop/"):
            continue
        archive.write(source,prefix+name)
    if windows:
        archive.writestr(prefix+"desktop/__init__.py", b"")


def run(*args):
    if str(args[0]).lower().endswith(".bat"):
        args = ("cmd.exe", "/d", "/c", *args)
    subprocess.run([os.fspath(arg) for arg in args], check=True)


def windows_zip(binary):
    with ZipFile(WINDOWS_ZIP, "w") as archive:
        archive.write(binary, WINDOWS_ZIP_ENTRY)


def windows(play):
    lock = json.loads(Path("recomp/windows/downloads.json").read_text())
    py = download(BUILD/"portable", "python", *lock["python"])
    payload = OUT/"windows-runtime.zip"
    with ZipFile(payload,"w",ZIP_DEFLATED) as archive, ZipFile(py) as runtime:
        for name in runtime.namelist():
            if not name.endswith("._pth"):
                archive.writestr("python/"+name,runtime.read(name))
        archive.writestr("python/python313._pth","python313.zip\n.\n../scripts\n")
        for name in ("game.toml", "SDL3.dll", "SDL3-LICENSE.txt"):
            archive.write(play/name,name)
        archive.write(play/"SonicRushRescreened.exe","RushRuntime.exe")
        for notice in NOTICES:
            archive.write(notice, notice.as_posix())
        scripts(archive,"scripts/",windows=True)
    fingerprint = OUT/"windows-runtime-id"
    with payload.open("rb") as stream:
        fingerprint.write_text(hashlib.file_digest(stream,"sha256").hexdigest(),encoding="ascii")
    csc = Path(os.environ["SystemRoot"])/"Microsoft.NET/Framework64/v4.0.30319/csc.exe"
    icon = OUT/"rescreened.ico"
    write_icon(icon)
    binary = OUT/"SonicRushRescreened.exe"
    run(csc,"/nologo","/platform:x64","/optimize+","/target:winexe",
        "/r:System.IO.Compression.dll","/r:System.IO.Compression.FileSystem.dll","/r:System.Windows.Forms.dll",
        f"/win32icon:{icon}",
        f"/resource:{payload},payload", f"/resource:{fingerprint},runtime-id",
        f"/out:{binary}",Path("recomp/windows/RomPicker.cs").resolve())
    windows_zip(binary)


def android_python(stage, abi, armv7_python):
    if abi == "armeabi-v7a":
        python = armv7_python
    else:
        arch, expected = ANDROID_PY[abi]
        python = download(BUILD/"python-android", arch,
                          f"https://www.python.org/ftp/python/3.14.2/python-3.14.2-{arch}-linux-android.tar.gz",expected)
    libs = stage/"lib"/abi
    libs.mkdir(parents=True,exist_ok=True)
    stdlib = "encodings collections importlib re pathlib string compression".split()
    with tarfile.open(python) as tar, ZipFile(stage/"assets/rom-art.zip","w") as archive:
        for member in tar:
            if not member.isfile():
                continue
            path = member.name.removeprefix("./prefix/")
            if path.startswith("include/python3.14/") or path=="lib/libpython3.14.so":
                destination = (libs/Path(path).name) if path.startswith("lib/") else stage/path
                destination.parent.mkdir(parents=True,exist_ok=True)
                destination.write_bytes(tar.extractfile(member).read())
                continue
            if not path.startswith("lib/python3.14/"):
                continue
            name = path.removeprefix("lib/python3.14/")
            module = Path(name).name.split(".")[0]
            if name.startswith("lib-dynload/") and module in MODULES:
                (libs/f"libpy{module}.so").write_bytes(tar.extractfile(member).read())
            elif name=="LICENSE.txt" or (name.endswith(".py") and ("/" not in name or
                                                                 name.split("/")[0] in stdlib)):
                archive.writestr(name,tar.extractfile(member).read())
        scripts(archive)
    return libs


def android(abi, config, keystore, test_install=False, armv7_python=None):
    sdk = Path(os.environ["ANDROID_HOME"])
    tools = sdk/"build-tools/35.0.0"
    ndk = sdk/"ndk/29.0.14206865/toolchains/llvm/prebuilt/windows-x86_64/bin"
    android_jar = sdk/"platforms/android-35/android.jar"
    stage = OUT/(abi + ("-test" if test_install else ""))
    assets = stage/"assets"
    classes = stage/"classes"
    assets.mkdir(parents=True,exist_ok=True)
    classes.mkdir(exist_ok=True)
    (assets/"game.toml").write_bytes(config.read_bytes())
    for notice in NOTICES:
        destination = assets/notice
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(notice.read_bytes())
    libs = android_python(stage,abi,armv7_python)
    with (assets/"rom-art.zip").open("rb") as stream:
        (assets/"rom-art-version").write_text(hashlib.file_digest(stream,"sha256").hexdigest(),encoding="ascii")
    arch = ANDROID_TARGETS[abi]
    run(ndk/"clang.exe",f"--target={arch}-linux-android29","-O2","-shared","-fPIC",
        "-I"+str(stage/"include/python3.14"),"recomp/art_worker.c",
        "-L"+str(libs),"-lpython3.14","-ldl","-llog","-Wl,-z,max-page-size=16384",
        "-o",libs/"libartprep.so")
    run(ndk/"llvm-strip.exe","-o",libs/"libnds_runner.so",BUILD/abi/"libnds_runner.so")
    run("javac","-encoding","UTF-8","-source","8","-target","8","-classpath",android_jar,
        "-d",classes,*sorted(Path("recomp").glob("*.java")))
    jar = stage/"game.jar"
    run("jar","cf",jar,"-C",classes,".")
    run(tools/"d8.bat","--lib",android_jar,"--min-api","29","--output",stage,jar)
    manifest = stage/"AndroidManifest.xml"
    xml = Path("recomp/AndroidManifest.xml").read_text().replace(
        "@drawable/ds_icon","@drawable/rescreened").replace(
        "<application ","<application android:extractNativeLibs=\"true\" ")
    if test_install:
        xml = xml.replace('package="org.rescreened.rush"','package="org.rescreened.rush.romtest"').replace(
            'android:name=".Game"','android:name="org.rescreened.rush.Game"').replace(
            'android:label="Sonic Rush Rescreened"','android:label="Sonic Rush ROM Test"').replace(
            'android:authorities="org.rescreened.rush.saves"','android:authorities="org.rescreened.rush.romtest.saves"')
    manifest.write_text(xml,encoding="utf-8")
    drawable=stage/"res/drawable-nodpi"
    drawable.mkdir(parents=True,exist_ok=True)
    (drawable/"rescreened.png").write_bytes(Path("assets/sonic-rush-rescreened-icon.png").read_bytes())
    from touch_art import build as build_touch_art
    build_touch_art(Path("recomp/touch_controls.svg"), drawable)
    resources=stage/"resources.zip"
    run(tools/"aapt2.exe","compile","--dir",stage/"res","-o",resources)
    raw = stage/"raw.apk"
    aligned = stage/"aligned.apk"
    apk = OUT/f"SonicRushRescreened-{stage.name}.apk"
    run(tools/"aapt2.exe","link","--manifest",manifest,"-I",android_jar,
        "--version-code","903","--version-name","0.9.3-beta","-o",raw,resources)
    run("jar","uf",raw,"-C",stage,"classes.dex","-C",stage,"assets","-C",stage,"lib")
    run(tools/"zipalign.exe","-f","-P","16","4",raw,aligned)
    password = ["--ks-pass","env:RESCREENED_KEYSTORE_PASSWORD"] if "RESCREENED_KEYSTORE_PASSWORD" in os.environ else []
    run(tools/"apksigner.bat","sign","--ks",keystore,*password,"--out",apk,aligned)
    run(tools/"apksigner.bat","verify",apk)
    with ZipFile(apk) as archive:
        expected_libs = {f"lib/{abi}/lib{name}.so" for name in
                         {"artprep","nds_runner","python3.14",*("py"+m for m in MODULES)}}
        expected_assets = {"assets/game.toml", "assets/rom-art.zip", "assets/rom-art-version"}
        expected_assets.update(f"assets/{notice.as_posix()}" for notice in NOTICES)
        names = archive.namelist()
        if len(names)!=len(set(names)) or {n for n in names if n.startswith("assets/") and not n.endswith("/")}!=expected_assets:
            raise ValueError("Unexpected APK assets")
        if {n for n in names if n.endswith(".so")}!=expected_libs:
            raise ValueError("Unexpected APK native libraries")
    print(apk)


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    command=parser.add_subparsers(dest="target",required=True)
    win=command.add_parser("windows")
    win.add_argument("runtime",type=Path)
    apk=command.add_parser("android")
    apk.add_argument("abi",choices=ANDROID_TARGETS)
    apk.add_argument("--armv7-python",type=Path,help="Runtime archive from build_armv7_python.sh")
    apk.add_argument("--config",type=Path,default=Path("../rush05-review/config/game.toml"))
    apk.add_argument("--keystore",required=True,type=Path)
    apk.add_argument("--test-install",action="store_true",help="Use a separate app ID and save directory")
    args=parser.parse_args()
    OUT.mkdir(exist_ok=True)
    if args.target=="windows":
        windows(args.runtime)
    else:
        if args.abi == "armeabi-v7a" and not args.armv7_python:
            apk.error("armeabi-v7a needs --armv7-python")
        android(args.abi,args.config,args.keystore,args.test_install,args.armv7_python)
