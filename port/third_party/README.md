# The libraries of others

What other people made and our program is built from, as source, with each library's licence. All of it is unchanged but five
files of FFmpeg, see below, and six of `fidelityfx-fsr3-vk`, see its README.md. Of the sources only
the files that our build compiles are here. Headers that describe an interface (SDL's, Vulkan's) are here in full.
ReXGlue, NativeXRenderer and the game have no file here.

| Folder | What it is | Version | Made by | Licence | Who needs it |
|---|---|---|---|---|---|
| `FFmpeg` | The sound decoders | 4.4, with Xenia's decoder of the Xbox 360's sound (`xmaframes`), from https://github.com/wmarti/FFmpeg | The FFmpeg developers | LGPL 2.1 or later | `bf1943_ffmpeg.dll` beside the program: `port/reborn/build/ffmpeg_build.py`. No file of it is compiled into the program |
| `fidelityfx-fsr3-vk` | The upscaler of AMD FSR 3.1 for Vulkan, for our program on Linux alone. Five changes, named in its README.md | 3.1.4, in the FidelityFX SDK 1.1.4, https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK | Advanced Micro Devices | MIT | The program for Linux: `port/app/build/fsr3_build.py` |
| `glslang` | The compiler of our shaders | 11.0.0, https://github.com/KhronosGroup/glslang | LunarG, Google, Advanced Micro Devices and others | BSD 3 clause and others, all in `LICENSE.txt` | A tool of the build: `port/renderer/shaders/glslang_build.py` |
| `imgui` | Dear ImGui, the menus and overlays, with its font ProggyTiny | 1.92.5, https://github.com/ocornut/imgui | Omar Cornut and contributors | MIT | The program |
| `renderdoc` | The header by which a program talks to RenderDoc | Its interface up to 1.0.1, https://renderdoc.org | Baldur Karlsson | MIT, in the file | The developers' build |
| `sdl3` | SDL, for the window, the pads, the keyboard, the mouse and the sound | 3.5.0, a state between two releases, https://github.com/libsdl-org/SDL | Sam Lantinga and contributors | zlib. Parts of it have licences of their own: `port/app/notices/sdl3_parts.txt` | `SDL3.dll` beside the program, on Linux `libSDL3.so.0`: `port/reborn/build/sdl_build.py` |
| `stb` | Pictures read and written | `stb_image` 2.29, `stb_image_write` 1.16, https://github.com/nothings/stb | Sean Barrett and contributors | MIT or public domain, in the files | The program |
| `tomlplusplus` | The file `bf1943.toml` | 3.4.0, https://github.com/marzer/tomlplusplus | Mark Gillard and contributors | MIT | The program |
| `upscaler-libraries` | No source: the licences and the sums of the makers' libraries of the temporal upscalers | See its README.md | AMD, Intel, NVIDIA | One each, there | The program on Windows, when its menu offers them |
| `Vulkan-Headers` | The C headers of Vulkan | 1.4.367, https://github.com/KhronosGroup/Vulkan-Headers | The Khronos Group | Apache 2.0 or MIT | The renderer |
| `xxHash` | The numbers by which shaders and textures are known | 0.8.3, https://github.com/Cyan4973/xxHash | Yann Collet | BSD 2 clause | The renderer, Reborn's code |

What the players get to read about them is `port/app/notices/third_party.md`.

They came here on 23 December 2026 from the tree of Battlefield 1943 Reborn 0.4.8.12, whose SDK has them as submodules
(`stb_image_write.h`: DiligentCore's). They were not compared with their makers' own pages. Since then we changed FFmpeg alone,
on 27 December 2026, and each file says so at its head, as its licence asks: `libavcodec/fft_template.c`, `mdct_template.c`,
`wmaprodec.c` and `libavutil/float_dsp.c` work on four numbers at a time where they took one, and `libavcodec/x86/fft_vector.h`
is new. The results are the same bits ([sound.md](../../docs/r2d/sound.md)).

To take a newer version: put its files in place of these. A file that is missing stops the build with its name, and
`python -I scripts/r2d/inventory.py --unread` names the files here that no build read.
