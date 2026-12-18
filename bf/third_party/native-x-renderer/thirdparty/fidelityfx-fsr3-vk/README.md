# AMD FSR 3.1 upscaler, Vulkan, from source (Linux build)

The part of AMD's FidelityFX SDK that NativeXRenderer's Linux build compiles into the game (D184), because AMD ships
its FSR libraries for Windows only.

- Source: https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK, tag `v1.1.4`, commit
  `c6efa6bf7f2027b3ec94f28578bb5965eabb9e55` (8 May 2025). The SDK's last release with the FSR 3.1 upscaler's Vulkan
  backend and GLSL shaders in source (FSR 3.1.4). Later SDKs (2.x) ship FSR as signed Windows libraries.
- Licence: MIT, `LICENSE.txt` (shipped with the Linux package).
- What is here: the upscaler (`sdk/src/components/fsr3upscaler`), the Vulkan backend (`sdk/src/backends/vk/ffx_vk.cpp`
  and its GLSL shaders for the upscaler, `sdk/src/backends/vk/shaders/fsr3upscaler`), the shared code it needs
  (`sdk/src/shared`, `sdk/src/backends/shared` for the upscaler only), the host headers it uses and the GPU headers its
  shaders include (common, `fsr3upscaler`, `spd`, `fsr1`). Nothing else of the SDK.
- Built by `cmake/fidelityfx_fsr3_vk.cmake`. The shaders' SPIR-V is made at build time by
  `cmake/ffx_glsl_permutations.py` with a glslangValidator built from DiligentCore's glslang (AMD's own tool for this,
  FidelityFX_SC.exe, is a Windows program).

## Changes to AMD's files

1. `sdk/include/FidelityFX/host/ffx_types.h`: `FFX_SDK_DEFAULT_CONTEXT_SIZE` is defined only when not defined
   already. On Linux `wchar_t` is 4 bytes (2 on Windows) and the upscaler's private context, which holds resource
   names, outgrows AMD's default size; the build defines it as 262144 (twice AMD's).

2. `sdk/src/backends/vk/ffx_vk.cpp`: the Vulkan backend lays its arrays out in its scratch memory at 16 byte boundaries
   (`NXR_SCRATCH_ALIGN`; AMD packs them at 4 bytes), and the scratch size has room for that. Built with Clang, the
   first effect context's initialization stored with an aligned SSE move to a 4 byte aligned address and faulted
   (found on the ROG Ally, RADV; reproduced on lavapipe).

3. `sdk/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp`: the UAV binding table names `rw_output_autocomposition`
   (AMD's deprecated auto composition output). The reactive mask pass's shader writes it, so without the name the
   pipeline's bindings were refused and the context failed (FFX_ERROR_INVALID_ARGUMENT). The pass runs only through
   `ffxFsr3UpscalerContextGenerateReactiveMask`, which NativeXRenderer does not call.

Everything else is unchanged. `ffx_linux_compat.h` (ours) is force included into these sources only: the few
Microsoft C library names they use (`wcscpy_s`, `strcpy_s`, `sprintf_s`, `_countof`), the standard headers MSVC
includes implicitly, and volk (DiligentCore's Vulkan loader), whose pointers the backend's direct Vulkan calls use.
