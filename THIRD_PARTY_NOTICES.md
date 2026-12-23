# Third party notices

The port's own code is under the GNU General Public License version 3 only ([LICENSE](LICENSE)), with an additional
permission for the game's recompiled code and closed libraries ([LICENSE-EXCEPTION.md](LICENSE-EXCEPTION.md)). Until
25 Nov 2026 it was under the MIT License, whose notice is kept in [LICENSE-MIT-EARLIER.md](LICENSE-MIT-EARLIER.md).
The port's licence covers its own source code only: the game's data and the code recompiled from the game's
executable are not part of this repository and are not covered by it. This repository also holds other people's code and art under their own licences: the ReXGlue SDK
(`sdk/src-bf`), NativeXRenderer (`bf/third_party/native-x-renderer`), DiligentCore and the rest below. Each keeps its
licence text in the place given here.

| Component | Where | Licence | Licence text |
|---|---|---|---|
| [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk), Tom Clay, derived from [Xenia](https://xenia.jp), with King Kong Recompiled's, NativeXRenderer's and this project's changes | `sdk/src-bf` | BSD 3 Clause | `sdk/src-bf/LICENSE` |
| The SDK's third party libraries, built into its runtime and tools: FFmpeg (its decoders only) and libmspack (LGPL 2.1), glslang, SPIRV Tools, SDL3, fmt, spdlog and the others in that folder | `sdk/src-bf/thirdparty` | each its own | each library's folder |
| [NativeXRenderer](https://github.com/ElGuslml/NativeXRenderer), Gustavo Garcia, with this project's changes | `bf/third_party/native-x-renderer` | MIT | `bf/third_party/native-x-renderer/LICENSE`, and its own [notices](bf/third_party/native-x-renderer/THIRD_PARTY_NOTICES.md) (DiligentCore, SPIRV Cross, volk, AMD FidelityFX, NVIDIA Image Scaling, NVIDIA DLSS, XeGTAO, SMAA, King Kong Recompiled) |
| WeatherSphere, Bryan J. Amrein (ZALIAS™): the weather, cloud, atmosphere and lighting work in NativeXRenderer (and the author's own weather parts under `bf/src`) | `bf/third_party/native-x-renderer` (files listed in its licence) and `bf/third_party/weathersphere` (a submodule: WeatherSphere's own repository) | MIT OR Apache-2.0; its `NOTICE` goes with every copy | `bf/third_party/native-x-renderer/LICENSE-WeatherSphere.md`; in the submodule its `LICENSE`, `LICENSE-MIT`, `LICENSE-APACHE` and `NOTICE` (shipped in the packages' `licences` folder) |
| [DiligentCore](https://github.com/DiligentGraphics/DiligentCore), Diligent Graphics: a submodule, patched when the build is configured | `bf/third_party/native-x-renderer/thirdparty/diligent-core` | Apache 2.0 | its `License.txt` |
| [Recast & Detour](https://github.com/recastnavigation/recastnavigation) 1.6.0 (recastnavigation), Mikko Mononen and contributors: the bots' navigation mesh (`bf/src/bot_nav.cpp`), unchanged | `bf/third_party/recastnavigation` | zlib | `bf/third_party/recastnavigation/License.txt` |
| [miniz](https://github.com/richgel999/miniz) 3.0.2, Rich Geldreich, RAD Game Tools and Valve Software | `bf/third_party/miniz` | MIT | `bf/third_party/miniz/LICENSE` |
| Oswald, the menus' font | `bf/fonts` | SIL Open Font License 1.1 | `bf/fonts/OFL.txt` |
| Noto Sans JP (Medium, Bold), the menus' Japanese ([noto-cjk](https://github.com/notofonts/noto-cjk)) | `bf/fonts` | SIL Open Font License 1.1 | `bf/fonts/NotoSansJP-OFL.txt` |
| Button prompts: Xelu's Free Controllers and Keyboard Prompts (Nicolae Berbece) and Input Prompts (Kenney) | `bf/glyphs` | CC0 | `bf/glyphs/LICENSE.txt` |
| The puddles' textures (their breakup noise and ripple flipbook): from AtmosphereKit's `samples/weather_textures`, repacked from a CC0 weather texture set; confirmed CC0 for this use by the owner, 12 Dec 2026 | `bf/third_party/weathersphere/data/puddles` (in the WeatherSphere submodule) | CC0 1.0 | `bf/third_party/weathersphere/data/puddles/NOTICE.md` |
| The weather particles' and surfaces' textures (rain drops, the splash flipbook, wet spots, puddle droplets, snow flakes; the walls' drip noise; the snow's scatter): from AtmosphereKit's `samples/weather_textures`, repacked from a CC0 weather texture set; confirmed CC0 for this use by the owner, 12 Dec 2026 | `bf/third_party/weathersphere/data/particles` (in the WeatherSphere submodule) | CC0 1.0 | `bf/third_party/weathersphere/data/particles/NOTICE.md` |
| The lens's textures (rain drops and runs on the lens, its frost's normal and growth noise; also the beads on wet walls): from AtmosphereKit's `samples/weather_textures`, repacked from a CC0 weather texture set; confirmed CC0 for this use by the owner, 12 Dec 2026 | `bf/third_party/weathersphere/data/lens` (in the WeatherSphere submodule) | CC0 1.0 | `bf/third_party/weathersphere/data/lens/NOTICE.md` |
| The night sky's Moon and stars: the Moon's face from the [CGI Moon Kit](https://svs.gsfc.nasa.gov/4720), NASA's Scientific Visualization Studio (Lunar Reconnaissance Orbiter Camera imagery); the stars from the Yale Bright Star Catalogue, 5th revised edition | `bf/third_party/weathersphere/data/sky` (in the WeatherSphere submodule) | public domain | `bf/third_party/weathersphere/data/sky/NOTICE.md` |
| [vgmstream](https://github.com/vgmstream/vgmstream): the layout of the game's menu music, as `bf/src/game_music.cpp` reads it | | ISC | `bf/licences/vgmstream.txt` |
| [GHMetalRecomp](https://github.com/ElGuslml/GHMetalRecomp), Gustavo Garcia: the NativeXRenderer profile that Battlefield's (`bf/src/native_x_renderer_bf1943.cpp`) started from | | MIT | `bf/licences/GHMetalRecomp.txt` |
| [King Kong Recompiled](https://github.com/TekRantGaming/king-kong-recompiled), TekRantGaming and contributors: the choice of the dedicated graphics card on PCs that have two, ported as it is | `bf/src/gpu_choice.h`, `bf/src/gpu_preference.cpp`, `bf/tests/gpu_choice_tests.cpp` | MIT | `bf/third_party/native-x-renderer/thirdparty/king-kong-recompiled/LICENSE` |

The Christmas event's photo textures in `bf/data/christmas/textures` (and baked into the models beside them) are made
from [ambientCG](https://ambientcg.com)'s texture sets by Lennart Demes, released under CC0 1.0 (no rights reserved;
no credit needed, given here all the same): see `bf/data/christmas/textures/LICENSE.txt` for the sets used.

The Christmas modes' sound effects in `bf/data/christmas/sounds` are cut and mixed (`tools/xmas_sounds.py`) from
recordings on [Freesound](https://freesound.org) released under CC0 1.0 (no rights reserved; no credit needed, given
here all the same), and from ThatZaliaSGuy's earlier weather sounds (the CC0 set this project shipped in `bf/data/sounds/weather` until 14 Dec 2026). With thanks to the recordings' authors:
jcdecha, Selector, Bollenator, cabled_mess, FunWithSound, Faranta, AntumDeluge, plasterbrain, V-ktor, Gniffelbaf,
Breviceps, j1987, GrayJoy, nomiqbomi, Planman, nigelnix, quadraslayer, JoelAudio, Department64, ckvoiceover, unfa,
qubodup, florianreichelt, zbig77, Noted451, Phorgador, spookymodem, BuytheField, abstraktgeneriert, Morgan169,
BOSS MUSIC, metrostock99, PureAudioNinja, elonen, RMSound, Sclolex and Flem0527. Each sound, with its page, is listed in
`bf/data/christmas/sounds/NOTICE.md`.

Wake Island Frozen's ice textures in `bf/data/christmas/ice` are made from [ambientCG](https://ambientcg.com)'s
texture sets Ice004, Ice001 and Snow009A (Lennart Demes), released under CC0 1.0: see
`bf/data/christmas/ice/LICENSE.txt`.

The weather's sounds (D512) are the measured CC0 set of weather recordings from AtmosphereKit's
`samples/weather_audio`, in the public domain under CC0 1.0, kept in the WeatherSphere submodule:
see `bf/third_party/weathersphere/data/sounds/weather/NOTICE.md`.

The storm pattern in `bf/data/weather/storms` is baked from Hurricane Michael's radar (10 Oct 2018): the US National
Weather Service's NEXRAD composite reflectivity as archived by the Iowa Environmental Mesonet (Iowa State University).
NWS data is a work of the US government and in the public domain: see `bf/data/weather/storms/README.md`.

The SDK's prebuilt test tools (GNU binutils for PowerPC and Cygwin, GPL) are left out of `sdk/src-bf/tools`: only the
SDK's own tests use them (`REXGLUE_BUILD_TESTS`), and this project builds without them. They are in the
[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) repository.

Battlefield and Battlefield 1943 are trademarks of Electronic Arts Inc. Nothing of the game is in this repository.
