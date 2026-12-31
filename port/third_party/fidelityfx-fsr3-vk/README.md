# AMD FSR 3.1's upscaler for Vulkan, as source

What our program for Linux upscales with, because AMD ships its libraries for Windows alone. On Windows the program uses
AMD's own signed libraries and nothing of this folder.

- From: https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK, tag `v1.1.4`, commit
  `c6efa6bf7f2027b3ec94f28578bb5965eabb9e55` (8 May 2025), the last one with the Vulkan backend and the shaders in source.
  It is FSR 3.1.4. Licence: MIT, `LICENSE.txt`.
- It came here on 28 December 2026 from the tree of NativeXRenderer in Battlefield 1943 Reborn 0.4.8.14, which had taken the
  files that the upscaler needs and no others. It was not compared with AMD's page.
- `shaders.py` makes the SPIR-V in the way of AMD's tool, `bf_compat.h` is read before each source. Both are ours, after
  NativeXRenderer's. `port/app/build/fsr3_build.py` builds the whole.

What is not AMD's in AMD's files, 1 to 4 by NativeXRenderer (MIT, Copyright (c) 2026 Gustavo Garcia), 5 by us:

1. `sdk/include/FidelityFX/host/ffx_types.h`: the room for a context may be given from outside. Names in it take twice as
   much on Linux.
2. `sdk/src/backends/vk/ffx_vk.cpp`: its arrays lie at 16 bytes in their memory (`NXR_SCRATCH_ALIGN`). At 4 Clang's code
   faulted.
3. `sdk/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp`: the table of the bindings names `rw_output_autocomposition`,
   which a pass that we do not run writes. Without the name no context could be made.
4. `sdk/include/FidelityFX/gpu/fsr3upscaler/ffx_fsr3upscaler_prepare_inputs.h` and the pass of the same name: the last
   frame's depth is gathered in the group's own memory first, with one atomic write to the picture for each texel. On the
   ROG Ally AMD's four for each pixel were most of the upscaler's time (its D1103).
5. `sdk/include/FidelityFX/gpu/fsr3upscaler/ffx_fsr3upscaler_callbacks_glsl.h`: `rw_luma_history` is `rgba16f`, as its
   picture is. AMD wrote `rgba8`, and Khronos' checker says that what is stored then is not defined.
