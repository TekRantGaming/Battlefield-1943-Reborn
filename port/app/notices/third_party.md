# Third party notices

What other people made in this program and beside it, with their licences. The words of each licence are in the file
that the last column names, in the folder `licences` next to `bf1943.exe`. A name with a folder in it lies beside the
files that it is about.

The program is Battlefield 1943 Reborn 0.4.8.14 on a runtime, a platform and a renderer of our own. Reborn's code and
ours are under the GNU General Public License 3 with an additional permission for the game's recompiled code:
`Battlefield 1943 Reborn (GNU GPL 3).txt`, `Battlefield 1943 Reborn (licence and additional permission).md`, and for what
was published before 25 November 2026 `Battlefield 1943 Reborn (MIT, before 25 Nov 2026).md`. Battlefield and Battlefield
1943 are trademarks of Electronic Arts Inc. Nothing of the game is in this folder.

## In the program

| What | Who made it | Licence | Its words |
|---|---|---|---|
| WeatherSphere: sky, clouds, fog, rain, snow, lightning, wind and their sounds | Bryan J. Amrein (ZALIAS™) | MIT or Apache 2.0, as you choose. Its NOTICE goes with every copy | `WeatherSphere NOTICE.txt`, `WeatherSphere.txt`, `WeatherSphere (MIT).txt`, `WeatherSphere (Apache 2.0).txt`, `WeatherSphere in NativeXRenderer.md` |
| NativeXRenderer: the rules, the numbers and the shaders of our renderer's effects, written again on our Vulkan layer or taken as they are, and the renderer's settings | Gustavo Garcia | MIT | `NativeXRenderer.txt` |
| King Kong Recompiled: the vote for the camera, the shaders for shadows in corners and for light from surfaces, the choice of the graphics card | TekRantGaming and contributors | MIT | `King Kong Recompiled.txt` |
| GHMetalRecomp: the table of the game's Direct3D addresses began with its table | Gustavo Garcia | MIT | `GHMetalRecomp.txt` |
| XeGTAO: shadows in corners | Intel Corporation (Filip Strugar, Steve Mccalla) | MIT | `XeGTAO.md` |
| CMAA 2: antialiasing | Intel Corporation (Filip Strugar) | Apache 2.0 | `Apache License 2.0.txt` |
| SMAA: antialiasing | Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro, Diego Gutierrez | MIT | `SMAA.txt` |
| FSR 1 and CAS: scaling and sharpening | Advanced Micro Devices | MIT | `AMD FSR 1.txt`, `AMD CAS.txt` |
| FSR 3.1: the upscaler with a memory. In the program for Linux as AMD's source, changed a little by NativeXRenderer | Advanced Micro Devices | MIT | `AMD FSR 3.1.txt` |
| Image Scaling (NIS): scaling and sharpening | NVIDIA Corporation | MIT | `NVIDIA Image Scaling.txt` |
| three.js particle fluids: the air that moves rain and smoke | Daniel Greenheck, Bryan Amrein | MIT | `three.js particle fluids.txt` |
| ReXGlue SDK, made from Xenia: the names of the interface that Reborn's code calls, the rules behind them and behind the console's system calls, the order of the vector instructions, the translation of the game's shaders, and the form of the C++ that the game's code became | Tom Clay, Ben Vanik and the Xenia project's contributors | BSD 3 clause | `ReXGlue SDK and Xenia, layer.md`, `ReXGlue SDK and Xenia, platform.md`, `ReXGlue SDK and Xenia, runtime.md`, `Shader translation.md` |
| glslang: the order in which a translated shader is written | LunarG, Google, Advanced Micro Devices | BSD 3 clause | `Shader translation.md` |
| Dear ImGui: the menus and overlays are drawn with it | Omar Cornut and contributors | MIT | `Dear ImGui.txt` |
| ProggyClean and ProggyTiny: the fonts of the overlays | Tristan Grimmer | MIT | `Small parts.txt` |
| Recast and Detour: how the bots find their way | Mikko Mononen and contributors | zlib | `Recast and Detour.txt` |
| miniz: compressed files | Rich Geldreich, RAD Game Tools, Valve Software | MIT | `miniz.txt` |
| stb: pictures read and written, and the fonts inside Dear ImGui | Sean Barrett and contributors | MIT or public domain | `Small parts.txt` |
| toml++: the file `bf1943.toml` | Mark Gillard and contributors | MIT | `toml++.txt` |
| CLI11: the rules by which the command line is read. No file of it is in the program | Henry Schreiner, University of Cincinnati | BSD 3 clause | `CLI11.txt` |
| xxHash: the numbers by which shaders and textures are known | Yann Collet | BSD 2 clause | `xxHash.txt` |
| The headers of Vulkan | The Khronos Group | Apache 2.0 or MIT | `Vulkan Headers.md` |
| vgmstream: how the files of the game's menu music are laid out | vgmstream's authors | ISC | `vgmstream.txt` |
| Rust's standard library, in WeatherSphere's core | The Rust Project's contributors | MIT or Apache 2.0 | `Apache License 2.0.txt` |
| The shape of the Isle of Arran: the land of our map was formed after measured heights of the real island, bent and worked over for play. No file of them is in the program | Copernicus WorldDEM-30: DLR e.V., Airbus Defence and Space GmbH, the European Union and ESA. Scotland's laser scan: Scottish Government | Free use with a credit (Copernicus). Open Government Licence 3.0 | `Isle of Arran heights.txt` |
| The sounds of the British and German weapons, planes and cars on the Isle of Arran, made out of free recordings | Lubini, beerbelly38, klankbeeld, Fight2FlyPhoto, the makers of the Free Firearm Sound Library and others, named there one by one | CC BY 4.0, CC BY 3.0, CC0 1.0 | `Isle of Arran sounds.txt` |
| RenderDoc's header, in the developers' build only | Baldur Karlsson | MIT | `Small parts.txt` |

## Beside the program

| What | Who made it | Licence | Its words |
|---|---|---|---|
| `SDL3.dll`: SDL 3, for the window, controllers, keyboard, mouse and sound. Another SDL 3 can take its place | Sam Lantinga and contributors. Parts by Alan Ott, Adrien Descamps, Valve Corporation and others | zlib. The parts: zlib, BSD 3 clause, MIT and one of their own | `SDL 3.txt`, `SDL 3, parts of it.txt` |
| `bf1943_ffmpeg.dll`: FFmpeg 4.4, the decoders of the game's sound, of the menus' music and of the weather's sounds. The program only uses it, so another build of FFmpeg with the same names can take its place. Its sources and how it is built lie with the program's own (`port/reborn/build/ffmpeg_build.py`) | The FFmpeg developers | LGPL 2.1 or later | `FFmpeg.txt` |
| `amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll`: AMD FidelityFX Super Resolution 4 and 3.1. On Windows, as the next ones | Advanced Micro Devices | MIT | `AMD FSR SDK.txt` |
| `libxess.dll`: Intel Xe Super Sampling, only in a build that has it | Intel Corporation | Intel Simplified Software License | `Intel XeSS.txt` |
| `nvngx_dlss.dll`: NVIDIA DLSS | NVIDIA Corporation | NVIDIA RTX SDKs License | `NVIDIA DLSS.txt` |
| `WebView2Loader.dll`: the videos in the news | Microsoft Corporation | BSD 3 clause | `Microsoft WebView2.txt` |
| `fonts`: Oswald | The Oswald Project's authors | SIL Open Font License 1.1 | `Oswald font.txt` |
| `fonts`: Noto Sans JP | Adobe, Google | SIL Open Font License 1.1 | `Noto Sans JP font.txt` |
| `fonts`: Big Shoulders Stencil Display | The Big Shoulders Project's authors | SIL Open Font License 1.1 | `Big Shoulders font.txt` |
| `fonts`: Special Elite | Brian J. Bonislawsky (Astigmatic) | Apache 2.0 | `Special Elite font.txt`, `Apache License 2.0.txt` |
| `glyphs`: the pictures of buttons and keys, from Free Controllers & Keyboard Prompts | Nicolae (Xelu) Berbece, Those Awesome Guys | CC0 1.0 | `Button prompts.txt` |
| `glyphs/devices`: the drawings of whole controllers, after the silhouettes in Input Prompts | Kenney | CC0 1.0 | `Button prompts (Kenney).txt` |
| `data/christmas/textures`, `data/christmas/ice`: photographs of materials, from ambientCG | Lennart Demes | CC0 1.0 | `data/christmas/textures/LICENSE.txt`, `data/christmas/ice/LICENSE.txt` |
| `data/christmas/sounds`: cut from recordings on Freesound | Named there one by one | CC0 1.0 | `data/christmas/sounds/NOTICE.md` |
| `data/christmas/event`: "Kinetic Krampus", the song of the light show | Named there | Copyright free, by TekRantGaming's word | `data/christmas/event/NOTICE.md` |
| `data/sounds/weather`: rain, wind and thunder | Named there | CC0 1.0 | `data/sounds/weather/NOTICE.md` |
| `data/weather/storms`: a storm's shape, from a radar picture of 10 October 2018 | US National Weather Service | Public domain | `data/weather/storms/README.md` |

The pictures of drops, puddles, ripples, frost and snow flakes in the program come with WeatherSphere. They are CC0 1.0.
Its Moon (from the CGI Moon Kit of NASA's Scientific Visualization Studio) and its stars (from the Yale Bright Star
Catalogue) are in the public domain.
