![Sonic Rush Rescreened banner](assets/sonic-rush-rescreened-banner.svg)

# Sonic Rush Rescreened

Sonic Rush Rescreened is an unofficial widescreen port of the Nintendo DS game Sonic Rush for Windows PC, Android and Steam Deck, built with static recompilation. It adapts the original dual-screen gameplay to a single screen with a wider view, adjustable zoom and camera framing.

**[Download the v0.9.3 beta](https://github.com/lachateauquay/Sonic-Rush-Rescreened/releases/tag/v0.9.3-beta)** · [All releases](https://github.com/lachateauquay/Sonic-Rush-Rescreened/releases) · [Developer guide](TESTING.md) · [How it works](ARCHITECTURE.md)

**[Project website](https://rushrescreened.com/)** · [Windows setup](https://rushrescreened.com/windows/) · [Android setup](https://rushrescreened.com/android/) · [Steam Deck setup](https://rushrescreened.com/steam-deck/) · [Widescreen and camera guide](https://rushrescreened.com/widescreen/)

## Install the beta

1. Download the file for your device under **Assets**.
   - **Windows 10 or 11 PC (x64)** — Download `SonicRushRescreened-Windows-x64.zip` and choose **Extract All**. Open the **Sonic Rush Rescreened** folder and run `SonicRushRescreened.exe` inside it.
   - **Android 10 or later (ARM64)** — Install `SonicRushRescreened-arm64-v8a.apk` and open **Sonic Rush Rescreened**.
   - **Android 10 or later (32-bit ARM, experimental)** — Install `SonicRushRescreened-armeabi-v7a.apk`. Your device needs OpenGL ES 3.0.
   - **Steam Deck** — Download `SonicRushRescreened-SteamDeck-x64.tar.gz` and follow **Steam Deck setup** on the v0.9.3 release page.
2. Choose your own **Sonic Rush (USA) revision 0** ROM. It must be an uncompressed `.nds` file, 64 MiB, with CRC32 `3D630830`. On Android, tap **Choose file** to open the system file picker.
3. Let the game prepare its artwork on first launch. Later launches reuse your imported ROM. On Windows and Android, the beta works offline once you have the download and your ROM.

Version 0.9.3 improves Special Stage controller steering and target tracking. It also adds a separate HUD Size setting at 2× gameplay zoom and fixes scenery handoffs in Altitude Limit and Dead Line.

The downloads contain the precompiled port. Artwork is extracted from your ROM on your device.

**Built on** [Fantasy003’s rush05-recomp](https://github.com/Fantasy003/rush05-recomp), [ndsrecomp](https://github.com/RetroPortingToolKit/ndsrecomp) and [melonDS](https://github.com/melonDS-emu/melonDS). The [Sonic Rush decompilation and Dreamcast work](https://github.com/Wangblows2000/Sonic-Rush-Decomp/tree/dreamcast-port), [rushrecomp](https://github.com/Tekkra-Pi/rushrecomp) and [SonicRushTrilogy](https://github.com/SanicSlopball/SonicRushTrilogy) made this possible. [Full credits and terms](NOTICE.md).

## Back up your save

- **Windows PC** — Copy `rush.sav` from the folder containing the EXE.
- **Android** — After saving in-game, open **Files** and choose **Sonic Rush Rescreened** in the side menu. Long-press `rush.sav`, open the **⋮** menu, choose **Copy to…**, and select **Downloads** or another folder.

If you installed an older Android build from the builder, copy your save before replacing that installation. Android may require you to uninstall a build signed with a different key. Uninstalling erases the app’s local data.

## Why I made this

I wanted to play Sonic Rush on modern hardware with one screen. The original makes great use of two small, low resolution screens, but it can be hard to see where you’re going. Playing it on modern handhelds and devices can be difficult unless you have a very tall aspect ratio or 2 screens, and even then the viewport of Sonic Rush originally feels a bit cramped. Rescreened gives you a wider view, adjustable zoom and camera framing, and menus that use the extra space. I hope seeing farther ahead makes a few of those bottomless pits less frustrating. Try **Options** or press **R3** while paused in a regular act to cycle zoom.

**My work on Rescreened was entirely vibe-coded with AI.** Expanding the camera meant cataloguing close to a thousand distinct object cases and fixing hundreds of bugs. Across 14 acts, I counted 972 combinations of act, object list and type. That includes 328 distinct type IDs across the decoration and event lists. For example, a collapsible platform can stay on screen after it collapses and the original game has stopped drawing it. Making it stay visible without changing when you can land on it is the kind of problem that made AI useful here. The upstream projects deserve credit for their own work.

This is an unofficial fan project, independent of SEGA, Sonic Team, Dimps and Nintendo. The game and its marks belong to their respective owners. Rescreened’s original source is offered under [GPL-3.0-or-later](LICENSE). Separate tools have their own terms.
