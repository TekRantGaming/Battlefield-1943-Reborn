# Third party notices

The port's own code is under the GNU General Public License version 3 only ([LICENSE](LICENSE)), with an additional
permission for the game's recompiled code and closed libraries ([LICENSE-EXCEPTION.md](LICENSE-EXCEPTION.md)). Until
25 Nov 2026 it was under the MIT License, whose notice is kept in [LICENSE-MIT-EARLIER.md](LICENSE-MIT-EARLIER.md).
The port's licence covers its own source code only: the game's data and the code recompiled from the game's
executable are not part of this repository and are not covered by it. This repository also holds other people's code and art under
their own licences. Each keeps its licence text in the place given here. What is built into the players' program, and what lies
beside it, is listed in [port/app/notices/third_party.md](port/app/notices/third_party.md); every download has those texts in its
folder `licences`.

| Component | Where | Licence | Licence text |
|---|---|---|---|
| WeatherSphere, Bryan J. Amrein (ZALIAS™): the weather, sky, clouds and lights' core in Rust, its shaders, textures and sounds (and the author's own weather parts under `bf/src`) | `bf/third_party/weathersphere` | MIT or Apache 2.0, at your option | `bf/third_party/weathersphere/LICENSE`, with its `NOTICE`, which goes unchanged with every copy |
| Button prompts: Xelu's Free Controllers and Keyboard Prompts (Nicolae Berbece), and drawings of controllers after Input Prompts (Kenney) | `port/reborn/data/glyphs`, `bf/glyphs` | CC0 | `port/reborn/data/glyphs/LICENSE.txt`, `bf/glyphs/kenney-LICENSE.txt` |
| [Recast & Detour](https://github.com/recastnavigation/recastnavigation) 1.6.0 (recastnavigation), Mikko Mononen and contributors: the bots' navigation mesh (`bf/src/bot_nav.cpp`), unchanged | `bf/third_party/recastnavigation` | zlib | `bf/third_party/recastnavigation/License.txt` |
| [miniz](https://github.com/richgel999/miniz) 3.0.2, Rich Geldreich, RAD Game Tools and Valve Software | `bf/third_party/miniz` | MIT | `bf/third_party/miniz/LICENSE` |
| Oswald, the menus' font | `bf/fonts` | SIL Open Font License 1.1 | `bf/fonts/OFL.txt` |
| Noto Sans JP (Medium, Bold), the menus' Japanese ([noto-cjk](https://github.com/notofonts/noto-cjk)) | `bf/fonts` | SIL Open Font License 1.1 | `bf/fonts/NotoSansJP-OFL.txt` |
| The puddles' textures (their breakup noise and ripple flipbook): from AtmosphereKit's `samples/weather_textures`, repacked from a CC0 weather texture set; confirmed CC0 for this use by the owner, 12 Dec 2026 | `bf/third_party/weathersphere/data/puddles` (in the WeatherSphere submodule) | CC0 1.0 | `bf/third_party/weathersphere/data/puddles/NOTICE.md` |
| The weather particles' and surfaces' textures (rain drops, the splash flipbook, wet spots, puddle droplets, snow flakes; the walls' drip noise; the snow's scatter): from AtmosphereKit's `samples/weather_textures`, repacked from a CC0 weather texture set; confirmed CC0 for this use by the owner, 12 Dec 2026 | `bf/third_party/weathersphere/data/particles` (in the WeatherSphere submodule) | CC0 1.0 | `bf/third_party/weathersphere/data/particles/NOTICE.md` |
| The lens's textures (rain drops and runs on the lens, its frost's normal and growth noise; also the beads on wet walls): from AtmosphereKit's `samples/weather_textures`, repacked from a CC0 weather texture set; confirmed CC0 for this use by the owner, 12 Dec 2026 | `bf/third_party/weathersphere/data/lens` (in the WeatherSphere submodule) | CC0 1.0 | `bf/third_party/weathersphere/data/lens/NOTICE.md` |
| The night sky's Moon and stars: the Moon's face from the [CGI Moon Kit](https://svs.gsfc.nasa.gov/4720), NASA's Scientific Visualization Studio (Lunar Reconnaissance Orbiter Camera imagery); the stars from the Yale Bright Star Catalogue, 5th revised edition | `bf/third_party/weathersphere/data/sky` (in the WeatherSphere submodule) | public domain | `bf/third_party/weathersphere/data/sky/NOTICE.md` |
| [vgmstream](https://github.com/vgmstream/vgmstream): the layout of the game's menu music, as `bf/src/game_music.cpp` reads it | | ISC | `bf/licences/vgmstream.txt` |
| [GHMetalRecomp](https://github.com/ElGuslml/GHMetalRecomp), Gustavo Garcia: the NativeXRenderer profile that Battlefield's (`bf/src/native_x_renderer_bf1943.cpp`) started from | | MIT | `bf/licences/GHMetalRecomp.txt` |
| [King Kong Recompiled](https://github.com/TekRantGaming/king-kong-recompiled), TekRantGaming and contributors: the choice of the dedicated graphics card on PCs that have two, ported as it is | `bf/src/gpu_choice.h`, `bf/src/gpu_preference.cpp`, `bf/tests/gpu_choice_tests.cpp` | MIT | `bf/third_party/native-x-renderer/thirdparty/king-kong-recompiled/LICENSE` |

## In `port`

| Component | Where | Licence | Source |
|---|---|---|---|
| ReXGlue SDK, derived from Xenia: the order of host instructions in the vector helpers | `port/runtime/include/bf/runtime/vector.h` | BSD 3 clause, text in `port/runtime/NOTICE.md` | https://github.com/rexglue/rexglue-sdk |
| FFmpeg, SDL 3, Dear ImGui, glslang, the headers of Vulkan, toml++, xxHash, stb, RenderDoc's header: the files that the build needs, unchanged | `port/third_party/` | each its own, in its folder; the list is its `README.md` | as named there |
| CLI11: the rules by which the command line is read | `port/reborn/src/command_line.cpp` | BSD 3 clause, `port/reborn/LICENSE-CLI11` | https://github.com/CLIUtils/CLI11 |
| NativeXRenderer (Gustavo Garcia): rules, numbers and shaders written again on our Vulkan layer. Five of its shader files (TekRantGaming's lines in the weather) as they are | `port/renderer/`, `port/renderer/features/weather/shaders/reborn/` | MIT, text beside the folders that need it (`LICENSE-NativeXRenderer`) | https://github.com/TekRantGaming/Battlefield-1943-Reborn |
| WeatherSphere (Bryan J. Amrein, ZALIAS): sky, clouds, fog, rain, snow, lightning, wind | `port/renderer/features/sky/`, `port/renderer/features/weather/` | MIT or Apache 2.0, at your choice; `LICENSE-WeatherSphere`, `LICENSE-WeatherSphere-MIT`, `LICENSE-WeatherSphere-APACHE` and `NOTICE` in both folders | https://github.com/TekRantGaming/Battlefield-1943-Reborn |
| three.js particle fluids (Daniel Greenheck, Bryan Amrein) | `port/renderer/features/sky/` | MIT, `NOTICE-threejs-particle-fluids` | as named there |
| SMAA | `port/renderer/features/aa/` | MIT, `LICENSE-SMAA.txt` | https://github.com/iryoku/smaa |
| AMD CAS and FSR 1, NVIDIA Image Scaling | `port/renderer/features/present/third_party/` | MIT, `LICENSE-cas.txt`, `LICENSE-fsr1.txt`, `LICENSE-nis.txt` | AMD FidelityFX, NVIDIA |
| The occlusion and global light shaders, the shader translation, the interface that keeps the SDK's names | `port/renderer/features/ao/shaders/`, `port/renderer/shaders/translate/`, `port/reborn/` | as each folder's `NOTICE.md` says | as named there |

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
`samples/weather_audio`, in the public domain under CC0 1.0, kept in WeatherSphere's folder:
see `bf/third_party/weathersphere/data/sounds/weather/NOTICE.md`.

The storm pattern in `bf/data/weather/storms` is baked from Hurricane Michael's radar (10 Oct 2018): the US National
Weather Service's NEXRAD composite reflectivity as archived by the Iowa Environmental Mesonet (Iowa State University).
NWS data is a work of the US government and in the public domain: see `bf/data/weather/storms/README.md`.

Battlefield and Battlefield 1943 are trademarks of Electronic Arts Inc. Nothing of the game is in this repository.
