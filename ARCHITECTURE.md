# Architecture

[Running and testing](TESTING.md) · [Credits](NOTICE.md)

## One ROM, two targets

1. [Launcher.cs](recomp/windows/Launcher.cs) locates the USA revision 0 input, chooses a target and extracts the embedded build environment to a temporary directory. A short drive alias handles paths with spaces.
2. [builder.py](recomp/windows/builder.py) checks the ROM and pinned downloads, keeps a cache beside the launcher and starts the translator. [generate.py](recomp/generate.py) prepares the pinned rush05 sources, applies the [rebased runner changes](recomp/rush05.patch) and generates ARM7 banks and ARM9 functions. The builder checks both output digests.
3. [port.py](recomp/port.py) adapts that generated tree. [effects.py](recomp/effects.py) and [compute.py](recomp/compute.py) patch the renderer. Change these templates and regenerate. Local edits to generated runner files will be lost.
4. [viewport_art.py](recomp/viewport_art.py) reads the player’s ROM and produces animation cells, placement data and menu glyphs. [banner_icon.py](recomp/banner_icon.py) reads the cartridge icon locally.
5. [desktop/build.py](recomp/desktop/build.py) restores the desktop GPU sources and builds the Windows host. [configure.ps1](recomp/configure.ps1) and [package.ps1](recomp/package.ps1) build Android and sign locally. Both locally generated games include the verified ROM. On Android, RomImport checks and atomically installs the bundled asset into private storage. Updates reuse a valid copy. Keep the signing key beside the builder as KEEP FOR UPDATES.jks. The two targets share gameplay code. The Android package ID is `org.rescreened.rush`.

## Cartridge analysis

[cartridge.py](recomp/cartridge.py) reads the file name, allocation and overlay tables and decodes Nitro archives and LZ10 streams. [animation.py](recomp/animation.py) interprets the sprite commands and composites DS objects. Sequential layouts consume tile data in order. Indexed layouts refer to a shared bank in 64-byte units. For example, eight index steps span a 32 by 32 pixel sprite at four bits per pixel.

[arm_config.py](recomp/arm_config.py) starts with the two CPU images identified by the ROM header. It checks the trailing autoload records against the payload length and scans the mapped regions for direct calls, references, stack frames and dispatch veneers. The resulting entry points seed the translator's control flow analysis. ARM7 retains the upstream coverage banks. ARM9 uses the engine's function-native executor, with the main image, relocated code, both complete overlays and FreeBIOS. The two overlays share an address range.

[bank_hooks.py](recomp/bank_hooks.py) reads guards from the verified images. [rush_hooks.cpp](recomp/rush_hooks.cpp) registers each presentation site with the executor and checks the active instruction. Functions containing an interior callback use interpreter fallback so a compiled block cannot skip the callback. Keep the generated C untouched. Verify site guards, both output digests and behavior on both targets after a translator change.

## Presentation boundaries

[SingleScreen](recomp/single_screen.hpp) selects the scene, LCD and composition strategy. [WorldFrame](recomp/world.inc) composites terrain, sprites, polygons and HUD in logical pixels. [framing.hpp](recomp/framing.hpp) and [viewport.hpp](recomp/viewport.hpp) handle camera and dimensions. Derive positions from actual bounds. Keep controller hit regions aligned when moving UI.

The original game decides activation, collision, movement and destruction. [object_registry.hpp](recomp/object_registry.hpp) tracks render ownership. [sprite_pass.hpp](recomp/sprite_pass.hpp) reconciles authored placements with live submissions. Prefer the live pose whenever part of an active assembly is visible. Let one source own a pixel at handoff. Keep consumed items absent on reversal. Invisible triggers are intentional. See the [event classification](recomp/event_rendering.csv).

The map has its own camera. [map_landscape.inc](recomp/map_landscape.inc) decodes extra scenery and moving portraits. Corner controls stay in screen space. Keep foreground layers and camera samples in the same submitted frame.

## Platform boundaries

Windows owns its event loop, controller, audio and graphics backends under [desktop](recomp/desktop). Android starts in [Game.java](recomp/Game.java), crosses JNI in [bridge.cpp](recomp/bridge.cpp), and presents through [Display.java](recomp/Display.java). Keep [audio.hpp](recomp/audio.hpp) callbacks independent of GPU readback. Test suspend, resume and loading separately from steady gameplay.

Keep game data local. If a new file is required by the builder, review it and update the explicit source list in [pack.py](recomp/windows/pack.py) and the release audit.

## Offline build

The default build leaves host network transports out of the runner. It retains the guest Wi-Fi peripheral, firmware, device scheduling, GPU renderers and state serialization. Cartridge saves continue to use the normal save path. The pinned upstream archive and its notices are unchanged.

The generator creates wifi_offline.cpp next to the original wifi_net.cpp. A hash guard requires review if the pinned device implementation changes. RESCREENED_HOST_NETWORK selects the original transport and replay sources at CMake configuration time. This switch only restores build support. Both frontends still request offline mode.
