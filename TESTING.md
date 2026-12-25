# Build, run and test a fork

## Precompiled ROM picker packages

The precompiled Windows and Android candidates use the public source and a local maintainer build. Players select their own USA revision 0 cartridge dump on first launch. Both apps render with locally extracted artwork. Players can set up and play offline without a compiler. The launcher icon uses the joined-screen mark from the public README banner.

After generating the public host from your verified USA ROM and running `recomp/port.py`, use the normal Windows SDK and Android NDK paths. These commands assume the pinned upstream checkout sits beside this repository.

```powershell
$env:RUSH_PLAY_DIR = Join-Path $PWD 'build/recomp/desktop/picker-runtime'
python recomp/desktop/build.py --runtime-only
python recomp/package_picker.py windows $env:RUSH_PLAY_DIR

./recomp/configure.ps1 -Abi arm64-v8a
ninja -C build/recomp/arm64-v8a -j 8 nds_runner
python recomp/package_picker.py android arm64-v8a --keystore path/to/maintained-key.jks
```

For Windows GCC PGO, use `--pgo generate` and `--pgo use` with the same compiler, source, generated banks and `--output` directory. Use `--runtime-only` for the final ROM-picker payload. Record the generated bank digest, training route, held-out comparison, and the SHA-256 of both the tested EXE and the `RushRuntime.exe` entry in the packaged payload. ARM64 uses the NDK compiler profile built with `-TrainPgo` and consumed with `-PgoProfile`.

Outputs are under `build/recomp/rom-picker`. Use `x86_64` for a native x86 Android emulator. Add `--test-install` for a separate Android application and storage directory. The normal package ID is the same as the v0.9.1 public builder output. Updating a builder-generated APK in place requires its original signing key. The separate test package leaves that installation available.

For experimental ARMv7, run the CPython cross-build in Ubuntu or WSL with the Linux Android NDK r29. Pass a dedicated output directory. Use the same release signing key for both APKs.

```bash
bash recomp/build_armv7_python.sh /path/to/android-ndk-r29 /path/to/work
```

```powershell
./recomp/configure.ps1 -Abi armeabi-v7a
ninja -C build/recomp/armeabi-v7a -j 8 nds_runner
python recomp/package_picker.py android armeabi-v7a --keystore path/to/maintained-key.jks --armv7-python path/to/work/python-3.14.2-armv7a-linux-android.tar.gz
python recomp/audit_picker.py windows arm64-v8a armeabi-v7a
python -m unittest recomp.desktop.test_mouse
```

The package audit checks the exact Windows payload and Android entry lists, native APK ABIs and the files inside the artwork extractor archives. Use `apksigner verify --print-certs` to check that the APKs are signed with the same maintained certificate.

On Windows put the EXE in a writable folder. Try a wrong ROM and cancel the picker, then select the correct ROM. Verify that a cold relaunch reuses the imported copy and that replacing the EXE preserves `rush.sav`. Android explains the required ROM before its **Choose file** button opens the system Files picker. Test invalid input, first-run artwork extraction, cold launch with no picker and upgrade recovery when the artwork cache is missing. Inspect the APK entries and the Windows payload for a ROM, ROM-derived artwork, save or signing key before uploading binaries.

To export an Android cartridge save, open **Files**, select **Sonic Rush Rescreened** in the side menu, then long-press **rush.sav** and choose **Copy to…**. Pick **Downloads** or another folder. The test APK has its own **Sonic Rush ROM Test** entry. Copying reads the latest completed save and leaves the active game save in place.

Players can follow the [quick start](README.md). Developers build the same launcher from a clean checkout. Keep a separate folder for testing with a real ROM.

## Build the launcher without a ROM

Use Windows 10 or 11 x64, Git, Python 3.11 or newer, Windows PowerShell, .NET Framework 4.8 and WSL with Ubuntu. For the native registry test, put a C++17-capable MinGW g++ on the Windows PATH. In Ubuntu install the shader tools once.

```bash
sudo apt update
sudo apt install python3 g++ glslang-tools spirv-cross
```

From the repository root in PowerShell, run each command and stop on errors.

```powershell
python recomp/windows/prepare.py
wsl -e python3 recomp/shaders.py
python recomp/windows/pack.py
python recomp/windows/audit.py
python -m unittest discover -s recomp -p "test_*.py"
python -m unittest recomp.windows.test_builder
python recomp/check_object_registry.py
```

Preparation reads the SDK terms from Google’s repository metadata. Shader generation uses the maintained sources under `recomp/shader_src`. The packer embeds Python, the shaders, their source and notices. Packaging needs no game data. Review hashes when changing any upstream revision. Only the portable ZIP in `build/recomp/portable` is a player download.

## Test with a cartridge dump

Extract the portable ZIP to a fresh writable folder outside this checkout. Copy a verified USA revision 0 dump there. The GUI should find it automatically. Test cancellation at the SDK agreement before testing a full build. The optional smoke test below opens Windows Forms and uses a disposable folder. Run it from the checkout and substitute your ROM path.

```powershell
powershell.exe -NoProfile -STA -File recomp/windows/check-gui.ps1 -Rom "D:\Games\Sonic Rush.nds"
```

Run the launcher from the extracted folder. To use its command line instead, pass the path to the ROM and one of `windows`, `android` or `both`. Keep the cache and signing key there.

```powershell
Start-Process -FilePath .\RushBuilder.exe -ArgumentList '"input.nds" both' -Wait -PassThru
```

Expect exit code 0, a PC ZIP and an ARM64 APK. Use the [player instructions](README.md#start-playing). Keep saves backed up. Test an Android update with the same key. A different application ID installs separately.

For the experimental Android build, pass `android-armv7` as the second argument to RushBuilder.exe. Expect `Rush-ARMv7.apk`. Check that the APK declares API 29 and contains only the `armeabi-v7a` native library. On an ARMv7-capable Android emulator with OpenGL ES 3.0, check boot, fresh save creation, an earned progress write and restoration after stopping and relaunching the app. The Android 11 Google APIs x86 image supports translated ARMv7. Use SwiftShader if its host renderer only exposes ES 2.0.

## Regression checklist

- Reject a renamed non-ROM and a wrong revision. Check the signed APK contains exactly one verified assets/game.nds. Install it on a device without a ROM and confirm the first launch skips the file picker. Rebuild with KEEP FOR UPDATES.jks and verify a save-preserving update. The Windows game ZIP must contain game.nds. Neither game output belongs in a release.
- Start on a fresh save and a returning save. Test title, character selection, map dialogue, both edges of portrait entry, the X prompt, stage selection and return to the map.
- Compare 4:3, 16:10 and 16:9. At minimum and maximum zoom reverse near springs, collectibles and moving platforms. Look for gaps, duplicate sprites and destroyed objects returning. Compare positions, ring counts and event ticks to the previous build.
- Pause and resume on a moving platform. Die in a boss encounter and check that the counter stays hidden during the retry fade. Verify checkpoint restart, app switching and save reload.
- Test Windows window modes and graphics backends. On Android test a real ARM64 device. Measure frame times and audio starvation in a separate run without screenshot capture.

The public snapshot includes the ROM-free object registry fixture. To reproduce the catalogue counts, run the following from the project root after a successful build. Substitute the path to your own ROM.

```powershell
python recomp/stage_inventory.py --rom "D:\Games\Sonic Rush.nds"
```

The synthetic reader and discovery tests run without a cartridge. For a local integration check, generate both CPU configurations twice in different directories and compare their SHA-256 hashes to the pins in `recomp/generate.py`. Compare the generated assets against these USA revision 0 SHA-256 digests.

| File | SHA-256 |
| --- | --- |
| viewport-art.bin | 594fc34580021db86eb7c4ecf5b8b8fd1df5a6acf21b7b50dd73f19b0925166d |
| lcd-font.bin | 8dc02bf014eeb6fa727d7418ae449578a080664b5c3bca4d81efa24355d35d1d |
| desktop-bars.bin | 528a9ed3d18d2cc6801f4e21f183ef643b6cb868f4bec523c24bb480d02bfe3c |

Expect 13,953 placement records, 972 combinations of act, list and type, and 328 list/type IDs. These counts include logic and triggers. They measure inventory, not visual accuracy.

The margin diagnostic requires a retained local build tree with the patched renderer and generated headers. The portable launcher cleans its temporary tree on exit. In a development copy, run this after port.py and before packaging.

```powershell
python recomp/check_margins.py
```

## v0.9.0 visual checks

Check Night Carnival Act 1 at maximum zoom-out as the swing carries the direction prompt across a screen boundary. The bubble should keep its outline and disappear on release. In Water Palace Act 1 trigger a hanging mine, wait for the explosion and reverse briefly. Check that the resting mine stays hidden. Leave the area completely for at least 45 gameplay ticks and return. Check the leading edge for a continuous handoff, then grab the new mine. Repeat at 4:3 and 16:9.

## Release review

Review `git status --short`, `git ls-files` and the commit author before pushing. Check all source changes and any new dependencies. Run the audit again from a clean checkout. Make the matching, complete source available at the release tag. For the builder release attach only `Sonic-Rush-Rescreened-Windows.zip`. For precompiled releases attach only the verified ROM-picker packages, with matching source and third-party notices. Check that the download link on the repository home page opens that release. Never upload the local build directory.

## Optional host transport

For development, configure an existing generated runner build directory with CMake using -DRESCREENED_HOST_NETWORK=ON and rebuild the nds_runner target. Use OFF to restore the default. Use the same source, toolchain and ABI as the first configuration. CMake caches this choice. Inspect ninja -C BUILD_DIR -t commands nds_runner for wifi_offline.cpp in the default build and for wifi_net.cpp, Net_Slirp.cpp and libslirp in the opt-in build. Run python -m unittest recomp.test_host_network when changing either path. Recheck both targets after a dependency update.
