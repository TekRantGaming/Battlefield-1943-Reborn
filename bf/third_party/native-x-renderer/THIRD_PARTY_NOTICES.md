# Third-party notices

NativeXRenderer's own code is under the MIT License (see [`LICENSE`](LICENSE)). Its weather, cloud, atmosphere and lighting work, WeatherSphere by Bryan J. Amrein (ZALIAS™), is
under its own licence, all rights reserved with the author's permission for Battlefield 1943 Reborn (see [`LICENSE-WeatherSphere.md`](LICENSE-WeatherSphere.md), which lists what it covers). A game built with it also
contains the following components, which keep their own licenses.

| Component | License | License file |
|---|---|---|
| [DiligentCore](https://github.com/DiligentGraphics/DiligentCore), Diligent Graphics LLC: the Vulkan backend, the graphics accessories and the SuperResolution module. NativeXRenderer's changes are in [`diligent_patches/`](diligent_patches/). | Apache 2.0 | `thirdparty/diligent-core/License.txt` |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross), part of DiligentCore's Vulkan backend | Apache 2.0 | `thirdparty/diligent-core/ThirdParty/SPIRV-Cross/LICENSE` |
| [volk](https://github.com/zeux/volk), part of DiligentCore's Vulkan backend | MIT | `thirdparty/diligent-core/ThirdParty/volk/LICENSE.md` |
| [NVIDIA DLSS SDK](https://github.com/NVIDIA/DLSS) 310.9.16, NVIDIA Corporation: the NGX library linked into the game, and NVIDIA's DLSS runtime next to it (`nvngx_dlss.dll` on Windows, `libnvidia-ngx-dlss.so.310.9.16` on Linux). Fetched from NVIDIA's repository when configuring and checked by hash (`cmake/nvidia_dlss.cmake`, D805, D810). | NVIDIA RTX SDKs License | `LICENSE.txt` of the SDK (in the build's `_deps/nvidia-dlss-310.9.16/`) |
| [AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) and [CAS](https://github.com/GPUOpen-Effects/FidelityFX-CAS), Advanced Micro Devices: the scaling and sharpening shaders (D115) | MIT | [`thirdparty/fsr1/LICENSE.txt`](thirdparty/fsr1/LICENSE.txt), [`thirdparty/cas/LICENSE.txt`](thirdparty/cas/LICENSE.txt) |
| [AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) 1.1.4, Advanced Micro Devices: the FidelityFX API's headers and `amd_fidelityfx_vk.dll` next to the game (FSR 3.1, D116; frame generation, D123), fetched when configuring | MIT | [`thirdparty/ffx_api/LICENSE.txt`](thirdparty/ffx_api/LICENSE.txt) |
| [AMD FSR SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) 2.4.0, Advanced Micro Devices: its API's headers (`thirdparty/ffx_api2`) and AMD's signed `amd_fidelityfx_loader_vk.dll` and `amd_fidelityfx_upscaler_vk.dll` next to the game (FSR 4.1 and FSR 3.1; the 1.1.4 headers above stay for frame generation's code, its library is no longer shipped) | MIT (headers); AMD's binary redistribution terms (libraries) | [`thirdparty/ffx_api2/LICENSE.txt`](thirdparty/ffx_api2/LICENSE.txt) |
| [CMAA2](https://github.com/GameTechDev/CMAA2) 2.3, Intel Corporation (Filip Strugar): the antialiasing's compute passes, ported to GLSL in `src/cmaa_shaders.h` | Apache-2.0 | <https://www.apache.org/licenses/LICENSE-2.0> |
| [AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) 1.1.4 source, Advanced Micro Devices: the FSR 3.1 upscaler, its Vulkan backend and shaders, built into the Linux game (`thirdparty/fidelityfx-fsr3-vk`, D809) | MIT | [`thirdparty/fidelityfx-fsr3-vk/LICENSE.txt`](thirdparty/fidelityfx-fsr3-vk/LICENSE.txt) |
| [Intel XeSS SDK](https://github.com/intel/xess) 3.0.2, Intel Corporation: its headers (`thirdparty/xess`) and Intel's `libxess.dll` next to the game (the XeSS upscaler, `src/xess.cpp`) | Intel Simplified Software License (October 2022) | [`thirdparty/xess/LICENSE.txt`](thirdparty/xess/LICENSE.txt) |
| [NVIDIA Image Scaling](https://github.com/NVIDIAGameWorks/NVIDIAImageScaling) 1.0.3, NVIDIA: the scaling and sharpening shaders (D115) | MIT | [`thirdparty/nis/LICENSE.txt`](thirdparty/nis/LICENSE.txt) |
| [King Kong Recompiled](https://github.com/TekRantGaming/king-kong-recompiled), TekRantGaming and contributors: the camera vote and its perspective test (`src/camera_vote.cpp`, D118), the ambient occlusion's passes and settings (`src/gtao.cpp`, D132), and the global illumination's (`src/ssgi.cpp`, D133), adapted | MIT | [`thirdparty/king-kong-recompiled/LICENSE`](thirdparty/king-kong-recompiled/LICENSE) |
| [XeGTAO](https://github.com/GameTechDev/XeGTAO), Intel Corporation: the ambient occlusion's math, ported to GLSL in `src/gtao_shaders.h` (D132), and its depth passes in `src/ssgi_shaders.h` (D133) | MIT | the notice in [`src/gtao_shaders.h`](src/gtao_shaders.h) |
| [SMAA](https://www.iryoku.com/smaa/), Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez: the antialiasing shaders and their lookup textures | MIT-style | [`thirdparty/smaa/LICENSE.txt`](thirdparty/smaa/LICENSE.txt) |
| [threejs-particle-fluids](https://github.com/ThatZaliaSGuy/threejs-particle-fluids), Daniel Greenheck and Bryan Amrein: its air (position based fluids as XPBD density constraints, the hash grid with its counting sort and neighbour lists, vorticity confinement, XSPH viscosity) and its smoke tracers, ported from Three.js TSL to GLSL compute passes in `src/fluid.cpp` (D227) | MIT | [`thirdparty/threejs-particle-fluids/LICENSE`](thirdparty/threejs-particle-fluids/LICENSE) |
| [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk), Tom Clay, derived from [Xenia](https://xenia.jp): its shader translator, texture loaders and primitive processor are compiled into the library from the game's SDK checkout. NativeXRenderer's changes to it are commits of the SDK's [`recomp`](https://github.com/ElGuslml/rexglue-sdk/tree/recomp) branch (D89). | BSD 3-Clause | the SDK's `LICENSE` |

## NVIDIA DLSS

DLAA and the DLSS modes use NVIDIA DLSS. NVIDIA and DLSS are trademarks or registered trademarks of NVIDIA
Corporation in the U.S. and other countries. DLSS works only on NVIDIA RTX GPUs; elsewhere, NativeXRenderer
uses SMAA instead.
