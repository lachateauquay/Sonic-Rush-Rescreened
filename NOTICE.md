# Credits and distribution boundaries

Sonic Rush Rescreened is an independent, AI-developed adaptation for single-screen Windows and Android play. The Rescreened contributors offer their original contributions, to the extent they hold rights in them, under the GNU General Public License version 3 or any later version. See [LICENSE](LICENSE). No warranty is offered.

## Changes in v0.9.0

On 22 December 2026 the Rescreened contributors updated the shared renderer for swing prompts, mine previews and object lifetime tracing. The Windows host also gained isolated replay controls. These changes are independent of the upstream maintainers.

## Foundations

- [Fantasy003 / rush05-recomp](https://github.com/Fantasy003/rush05-recomp/tree/df46bddedb02a839d5c297a77f16d82166306598) supplies the pinned local translation workflow, game patches, scene detection and renderer foundation. Rescreened modifications (December 2026) change the host targets, camera, sprite presentation, menus, audio, input, GPU integration, tests and packaging. See [upstream’s notice](licenses/rush05-NOTICE.md) and the [runner](licenses/ndsrecomp-MIT.txt) and [UI](licenses/recomp-ui-MIT.txt) notices.
- [RetroPortingToolKit / ndsrecomp](https://github.com/RetroPortingToolKit/ndsrecomp/tree/f6f136774f43093cd9f60cf3794f82495fb3da2b) supplies the translator and runtime. The separately acquired translator has PolyForm Noncommercial terms. See its [license](https://github.com/RetroPortingToolKit/ndsrecomp/blob/f6f136774f43093cd9f60cf3794f82495fb3da2b/LICENSE). Also credited are [recomp-ui](https://github.com/RetroPortingToolKit/recomp-ui), [arm-recomp-core](https://github.com/mstan/arm-recomp-core), [FreeBIOS](https://github.com/mstan/freebios) and [toml++](https://github.com/marzer/tomlplusplus).
- [melonDS](https://github.com/melonDS-emu/melonDS) supplies the GPL graphics implementation through the runner. Rescreened modifies the renderer’s compute shaders for GLES and single-screen projection (December 2026). The builder includes modified GLES shaders and corresponding patched shader inputs. [Shader conversion](recomp/shaders.py) and [preparation](recomp/windows/prepare.py) document the changes.
- [Wangblows2000 / Sonic-Rush-Decomp](https://github.com/Wangblows2000/Sonic-Rush-Decomp/tree/6d32489e4030a0be8b9849e1f8a86f9cfa517b59) provided game behavior research and earlier development builds used the Dreamcast branch’s ROM, NARC and BAC readers. [Tekkra-Pi / rushrecomp](https://github.com/Tekkra-Pi/rushrecomp/tree/3068839d2291b019d7728100f6305765de1972f8) provided the ARM analysis configurations used in earlier development builds. The current builder uses independent readers and generates its configurations locally from the supplied ROM.
- [SanicSlopball / SonicRushTrilogy](https://github.com/SanicSlopball/SonicRushTrilogy/tree/4554ffbf8042af80d80c3fe50ac8605401ca2753/wide) informed camera, sprite, backdrop and HUD design. The [Libretro shader collection](https://github.com/libretro/glsl-shaders) was a visual reference. Neither project is distributed here.

## Distribution terms

The GPL applies to Rescreened and the incorporated GPL code. Retain third-party copyright notices and their applicable licenses. The builder embeds the Python embeddable distribution with its LICENSE.txt and the Android SDK agreement for review. The separately downloaded translator is subject to [PolyForm Noncommercial 1.0.0](https://polyformproject.org/licenses/noncommercial/1.0.0). Review the tool terms before use. This does not add a noncommercial restriction to the GPL-covered source.

## Packaging

The builder embeds the [Python embeddable runtime](https://docs.python.org/3/license.html) as a separate tool, retaining python/LICENSE.txt. Its search path is configured for the builder. The Android SDK agreement is included for review before download. Google’s [Android SDK terms](https://developer.android.com/studio/terms) apply separately. Windows builds use [SDL3](https://github.com/libsdl-org/SDL) and [DirectX Shader Compiler](https://github.com/microsoft/DirectXShaderCompiler). See the [download manifest](recomp/windows/downloads.json) and [GPU dependencies](recomp/desktop/gpu_sdk.py) for exact sources and hashes.

Publish the builder ZIP alongside its matching public source revision. Keep the complete corresponding source available with the binary. The embedded builder payload contains the launcher and patch sources, build instructions and shader inputs. Its locally built game outputs include the user's ROM and stay private.

The separate ROM picker packages link the precompiled USA game code into the runner. ROM validation, artwork extraction and saves run locally. Windows uses the Python embeddable runtime listed above. Android packages an isolated artwork extractor against [CPython 3.14.2](https://www.python.org/downloads/release/python-3142/) and retains its license in the artwork worker archive. Preserve all applicable license notices and review the distribution rights for translated game code before uploading a binary. Keep ROMs, extracted graphics, saves, signing keys and test captures out of releases.

Sonic Rush, its characters, artwork, music and trademarks belong to their respective owners. No endorsement, game rights or commercial rights to separately licensed dependencies are implied.
