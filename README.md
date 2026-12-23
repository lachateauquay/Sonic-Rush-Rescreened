![Sonic Rush Rescreened banner](assets/sonic-rush-rescreened-banner.svg)

# Sonic Rush Rescreened v0.9.1 — Windows PC and Android Public Beta

**[Download the Windows builder from Releases](../../releases/tag/v0.9.1-beta)** · [Developer guide](TESTING.md) · [How it works](ARCHITECTURE.md)

1. On a PC running Windows 10 or 11 x64, download **Sonic-Rush-Rescreened-Windows.zip** under **Assets**. Choose the builder ZIP, skip GitHub’s source archives.
2. Right-click the ZIP and choose **Extract All**. Open the **Sonic Rush Rescreened** folder.
3. Put your own uncompressed **Sonic Rush (USA) revision 0** `.nds` file beside **RushBuilder.exe**. It should be 64 MiB with CRC32 `3D630830`.
4. Open **RushBuilder.exe**. It selects the matching ROM automatically. Choose **Windows (x64)**, **Android (ARM64)**, **Both**, or **Android (ARMv7, experimental)** under **Build for**, then click the build button.

Allow 15 GiB of free space. The first build downloads about 400 MiB for Windows, 1.6 GiB for Android or 1.7 GiB for both. It will keep its tool cache in the extracted folder. Android builds ask you to review the Android SDK agreement.

**Built on** [Fantasy003’s rush05-recomp](https://github.com/Fantasy003/rush05-recomp), [ndsrecomp](https://github.com/RetroPortingToolKit/ndsrecomp) and [melonDS](https://github.com/melonDS-emu/melonDS). The [Sonic Rush decompilation and Dreamcast work](https://github.com/Wangblows2000/Sonic-Rush-Decomp/tree/dreamcast-port), [rushrecomp](https://github.com/Tekkra-Pi/rushrecomp) and [SonicRushTrilogy](https://github.com/SanicSlopball/SonicRushTrilogy) made this possible. [Full credits and terms](NOTICE.md).

## Start playing

- **Windows PC (x64)** — Extract the new `Sonic-Rush-Rescreened-PC.zip` into its own folder. Run `SonicRushRescreened.exe` and keep the other files with it.
- **Android 10 or later, ARM64** — Copy just `Rush-ARM64.apk` to your device and install it. The game prepares its data automatically on first launch.

- **Android 10 or later, ARMv7 (experimental)**. Choose the ARMv7 option, then install `Rush-ARMv7.apk`. OpenGL ES 3.0 is required. The development build passed boot and save/reload on an Android 11 emulator with ARM translation. Physical ARMv7 performance and Android 10 runtime are unverified.

**Keep `KEEP FOR UPDATES.jks` safe.** Back it up privately and put it beside `RushBuilder.exe` whenever you build an Android update. Without the same signing key, Android will reject an in-place update. Uninstalling can erase your save.

Keep both game outputs private. Both contain the entire ROM and locally generated game code. Only share the builder release. The release ZIP contains the builder and its source resources. It excludes the ROM and player-generated builds.

If the ROM isn't selected, extract it first and check the region and revision. It must be a plain .nds file. Renaming a different version won’t work. If a build fails, check free space and `build.log` beside the builder. Remove personal information before sharing log excerpts.

## Why I made this

I wanted to play Sonic Rush on modern hardware with one screen. The original makes great use of two small, low resolution screens, but it can be hard to see where you’re going. Playing it on modern handhelds and devices can be difficult unless you have a very tall aspect ratio or 2 screens, and even then the viewport of Sonic Rush originally feels a bit cramped. Rescreened gives you a wider view, adjustable zoom and camera framing, and menus that use the extra space. I hope seeing farther ahead makes a few of those bottomless pits less frustrating. Try **Options** or press **R3** while paused in a regular act to cycle zoom.

**My work on Rescreened was entirely vibe-coded with AI.** Expanding the camera meant cataloguing close to a thousand distinct object cases and fixing hundreds of bugs. Across 14 acts, I counted 972 combinations of act, object list and type. That includes 328 distinct type IDs across the decoration and event lists. For example, a collapsible platform can stay on screen after it collapses and the original game has stopped drawing it. Making it stay visible without changing when you can land on it is the kind of problem that made AI useful here. The upstream projects deserve credit for their own work.

If you disagree with using AI, feel free to skip this project entirely. I made it for my own enjoyment. I’m sharing it for free so other people can save the time and money I’ve already spent on it.

This is an unofficial fan project, independent of SEGA, Sonic Team, Dimps and Nintendo. The game and its marks belong to their respective owners. Rescreened’s original source is offered under [GPL-3.0-or-later](LICENSE). Separate tools have their own terms.
