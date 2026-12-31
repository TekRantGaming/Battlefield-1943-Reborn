# port/renderer/draw

The native draw of our render layer (task T-0041): draws, clears and resolves from the native state, on
our Vulkan backend. docs/renderer-draw.md has the design, what is proven and what is left. PC code (host C++20
with the standard library), not decompiled game code: `scripts/ci/check_cpp.py` does not build it.

In the program `port/app/src/bind_library.cpp`, `bind_record.cpp`, `bind_play.cpp` and `bind_render_draw.cpp` tell the
session what the game draws (docs/app-render.md).

| File | What |
|---|---|
| `src/primitives.h`, `src/primitives.cpp` | Primitive types and index data on the host: conversions, built in indices, restart |
| `src/draw_call.h`, `src/draw_call.cpp` | A draw call split into the parts the library sends, with their registers |
| `src/pipeline_state.h`, `src/pipeline_state.cpp` | The fixed function state, scissor and host viewport of a draw, in Vulkan's values |
| `src/geometry.h`, `src/geometry.cpp` | Guest memory on the GPU, the built in and converted index buffers, their copies, barriers and index binding |
| `src/targets.h`, `src/targets.cpp` | Host render targets keyed as NativeXRenderer's, their layouts and barriers, render passes and framebuffers |
| `src/clear.h`, `src/clear.cpp` | What a ClearF clears: targets, rectangles, values, tile bits |
| `src/resolve.h`, `src/resolve.cpp` | What a Resolve copies and clears: source, sample, rectangles, destination, copy format |
| `src/host_clear.h`, `src/host_clear.cpp` | ClearF's plan recorded as Vulkan clears of the host targets |
| `src/shader_info.h`, `src/shader_info.cpp` | What a translated shader binds, read from its SPIR-V: stage, buffers, textures, samplers, locations |
| `src/pipelines.h`, `src/pipelines.cpp` | The descriptor set and pipeline layouts, shader modules and Vulkan pipelines of the draws, with worker threads |
| `src/constants.h`, `src/constants.cpp` | What the five constant buffers of a draw hold: the system constants as NativeXRenderer fills them, the packed float constants, the bool, loop and fetch words |
| `src/constant_buffers.h`, `src/constant_buffers.cpp` | The constant ring on the backend: a draw's five buffers bound with one set of dynamic uniform buffers and five offsets |
| `src/samplers.h`, `src/samplers.cpp` | The samplers of a draw: the VkSamplerCreateInfo NativeXRenderer's FindSampler gets from DiligentCore, made and kept on the backend |
| `src/texture_formats.h`, `src/texture_formats.cpp` | The host format, load, swizzle and signed format of each guest texture format, and the swizzles and signs the shaders get |
| `src/texture_image.h`, `src/texture_image.cpp` | The image of a texture key and its views, as NativeXRenderer's CreateTexture makes them through DiligentCore |
| `src/host_textures.h`, `src/host_textures.cpp` | The host textures on the backend: images by key, loads by T-0042's CPU load when announcements overlap their bytes, placeholders, eviction |
| `src/texture_bindings.h`, `src/texture_bindings.cpp` | What each fetch constant binds: the SDK's bindings (key, signs, host swizzle, changed mask) and the guest or placeholder view of a binding |
| `src/texture_sets.h`, `src/texture_sets.cpp` | Sets 2 and 3 of a draw: the used fetch constants, the texture updates, the views and samplers of each stage, and their descriptor sets from pools reset once the GPU passed them |
| `src/draw_changes.h` | What changed since the draw before, given with each draw, and its rules |
| `src/find_changes.h` | What a call changed against the one before, found by comparing: for the check of the promises, the tests and the bench |
| `src/kept_table.h` | A table of what is kept from draw to draw, by a hash of its words |
| `src/draw_textures.h`, `src/draw_textures.cpp` | The textures, samplers and sets of the draws, kept from draw to draw and frame to frame: looked up again only after something that can change them |
| `src/vertex_ranges.h`, `src/vertex_ranges.cpp` | The guest ranges of a draw's vertices from its vertex fetch constants, and when the draw is dropped |
| `src/resolved_textures.h`, `src/resolved_textures.cpp` | The resolve registry: the host textures resolves write, keyed by address, format, size, slices, cube and shadow, the newest of an address, invalidation by the changes reported, freeing, the vertex source |
| `src/blit.h`, `src/blit.cpp`, `src/blit_spirv.inc` | The resolve copies: a host target into a host texture with the guest's swap, exponent bias and ranges, scaled or not, and the packed depth words; one triangle in a render pass of its own |
| `shaders/` | The GLSL of the resolve copies, compiled by test/run.py with our glslang (`../shaders/glslang_build.py`) into `src/blit_spirv.inc` |
| `src/host_resolve.h`, `src/host_resolve.cpp` | Resolve on the host: the copy into the registry's texture, the packed words, the touch, the layout of D155, the clears after it |
| `src/texture_views.h`, `src/texture_views.cpp` | What a texture binding samples with the resolved textures: the newest resolve at the fetch's address, the packed depth words of D64, else the guest texture or a placeholder; the swizzles and signs, IsResolved, Resolved and ReadsPacked, and the system constants' part of them |
| `src/host_draw.h`, `src/host_draw.cpp` | The recording of a draw: one part of a draw call from the native state, in the order of NativeXRenderer's DrawInternal, with every piece above, the work outside the render pass only when needed, and the render pass kept from draw to draw |
| `src/calls.h`, `src/calls.cpp` | The calls of ClearF and Resolve read from the registers and guest memory where the original reads them, and the resolve registry's notes from T-0042's announcements |
| `src/programs.h` | The shader registers of a draw (SQ_PROGRAM_CNTL, SQ_CONTEXT_MISC, SQ_INTERPOLATOR_CNTL) and the programs loaded, from the shader objects bound, by the library's rules (T-0206) |
| `src/session.h`, `src/session.cpp` | The draws of a whole process: our own device, every piece above made once, the draws, clears and resolves in call order, D155's write at a texture's first read as vertices, a submit at each frame's end, and the read back of a resolved texture |
| `test/run.py` | Builds and runs the tests below |
| `test/test_primitives.cpp`, `test/sdk_primitives.cpp`, `test/reference.h` | Our primitives against the SDK's PrimitiveProcessor on random draws |
| `test/test_draw_call.cpp` | The split, on cases worked out by hand from the decompiled library |
| `test/test_pipeline_state.cpp`, `test/sdk_pipeline_state.cpp`, `test/reference_pipeline.h`, `test/diligent_view.h` | Our fixed function state against the SDK's functions and NativeXRenderer's rules on random registers |
| `test/test_clear.cpp` | Our clear against the decompiled ClearF (src/d3d/c1094) built for the PC |
| `test/test_resolve.cpp`, `test/test_resolve_c1089.cpp` | Our resolve against the decompiled Resolve (src/d3d/c1086, c1089), a 32 bit program |
| `test/test_geometry.cpp` | The geometry buffers on the GPU: a per byte model of the guest buffer, and draws that mark the indices they run for |
| `test/test_targets.cpp` | The targets: keys, formats, scale, freeing, and clears in our render passes read back on the GPU |
| `test/test_shader_info.cpp`, `test/reference_reflect.h`, `test/spirv_cross_reference.cc` | Our reading of every translation of T-0043's set against SPIRV-Cross's reflection. The .cc file includes SPIRV-Cross from local/, which the compile check cannot reach, so it is not a .cpp; run.py builds it |
| `test/test_host_clear.cpp` | The host clears into random targets at two render scales, read back against a model |
| `test/test_pipelines.cpp` | A pipeline for every shader of the set, and the fixed state drawn on the GPU against a model of Vulkan's rules |
| `test/test_constants.cpp`, `test/reference_constants.h`, `test/nxr_system_constants.cc` | Our constants against NativeXRenderer's own FillSystemConstants (taken from local/ by run.py, so the .cc file is not a .cpp), the register groups, and every translation's constant blocks and float counts |
| `test/test_constant_buffers.cpp` | The constant ring on the GPU: what shaders read from the bound buffers against what each draw wrote |
| `test/test_samplers.cpp`, `test/reference_samplers.h`, `test/nxr_samplers.cc` | Our samplers against NativeXRenderer's own FindSampler and DiligentCore's own SamplerVkImpl (taken from local/ by run.py, so the .cc file is not a .cpp), alone and with the map kept, and made on the GPU |
| `test/test_texture_formats.cpp`, `test/reference_texture_formats.h`, `test/nxr_texture_formats.cc` | Our host formats against NativeXRenderer's own table and GetHostFormat through DiligentCore's own TexFormatToVkFormat, our swizzles against the SDK's, and our images against NativeXRenderer's CreateTexture through DiligentCore's image create info (taken from local/ by run.py) |
| `test/test_textures.cpp` | The host textures on the GPU: every level read back against T-0042's load, loads again exactly on overlapping announcements; the bindings against a model of the SDK's rules |
| `test/test_texture_sets.cpp` | Sets 2 and 3 on the GPU: shaders assembled in the test read every binding's texels and samples through the sets, against the rules and a model of Vulkan's addressing and filtering |
| `test/test_vertex_ranges.cpp`, `test/reference_vertex_ranges.h`, `test/nxr_vertex_ranges.cc` | Our vertex ranges against NativeXRenderer's rules on the SDK's own RegisterFile and vertex fetch fields (the .cc file includes the SDK's headers from local/, so it is not a .cpp) |
| `test/test_resolved_textures.cpp`, `test/reference_resolved_textures.h`, `test/nxr_resolved_textures.cc`, `test/nxr_resolve_formats.cc` | Our registry against NativeXRenderer's own ResolvedTextures, HostTextureFormat (through DiligentCore's TexFormatToVkFormat), ResolvableFormat and ResolveGuestBytes on random calls (taken from local/ by run.py, so the .cc files are not .cpp), and its images on the GPU |
| `test/test_blit.cpp` | Our resolve copies against NativeXRenderer's own Blitter shaders (taken from local/ and compiled by run.py) on the GPU, byte for byte |
| `test/test_host_resolve.cpp`, `test/reference_host_resolve.h`, `test/nxr_host_resolve.cc` | Our Resolve on the host against NativeXRenderer's own ExecuteResolve and ResolveClears (taken from local/ by run.py, so the .cc file is not a .cpp) on random calls, then end to end on the GPU |
| `test/test_texture_views.cpp`, `test/reference_texture_views.h`, `test/nxr_texture_views.cc` | Our texture views against NativeXRenderer's own Textures look ups over its own ResolvedTextures (taken from local/ by run.py, so the .cc file is not a .cpp), on the GPU with our bindings as the guest textures of both |
| `test/test_draw_textures.cpp` | The kept textures and sets against the same look ups done anew at every draw, with everything that can change them between the draws: words, announcements, resolves, writes, load hooks, reloads, evictions, drops |
| `test/test_host_draw.cpp`, `test/shaders/draw_test.vert`, `test/shaders/draw_test.frag` | The recording of a draw on the GPU: frames of random draws of the native state through the test's shaders (in the translator's layout), read back against a model at render scales 1 and 2 |
| `test/test_calls.cpp` | The reading of the calls against the places of the decompiled views of c1094 and c1086 (a 32 bit program with the layout checks), on random guest memory |
| `test/test_programs.cpp` | Our shader registers (src/programs.h) against the decompiled update before a draw, fn_82179DE8 (src/d3d/c1093), a 32 bit program with stand ins for its callees |
| `test/test_session.cpp` | The session on the GPU: frames of clears and resolves read back with read_resolved, draws counted, every frame submitted |
| `test/host_includes.txt` | The repository's include and src folders for the syntax check of those tests |
| `host_includes.txt` | The Vulkan headers for the host syntax check |

Test, from the repository root (needs clang++ with its 32 bit x86 libraries and llvm-objcopy, the SDK under the main
checkout's `local/reborn`, the main checkout's `local/image.bin`, a prepared shader set of version 2 (T-0169: the main
checkout's `local/T-0169/setB.bfps`, or `--set`), and a Vulkan device unless `--no-gpu`):

```
python -I port/renderer/draw/test/run.py [--rounds N] [--seed N ...] [--caps nxr|all|none ...] [--no-gpu] [--set FILE]
       [--only constants|constant_buffers|samplers|texture_formats|textures|texture_sets|vertex_ranges|resolved_textures|
              blit|host_resolve|texture_views|host_draw|calls|session|vertex_resolves|programs|rules] [--write-shaders]
```

When the main checkout's `local/reborn` is already 0.4.8.7, whose SDK 0.12 moved the files the references build, the
references are read from `local/reborn-048` (0.4.8): its `sdk` and its `bf/third_party/native-x-renderer`
(NativeXRenderer and DiligentCore with its patches). Both must be kept. When the NativeXRenderer folder is missing
the tests stop at once (FileNotFoundError on draw.cpp). Make it again from Reborn's git history (task T-0269,
docs/coverage.md):

```
python -I scripts/coverage/setup.py --commit 96ff0b1f --dest local/reborn-048 --renderer-only
```

The draw tests also read the installed SDK 0.10 headers at
`local/reborn-048/sdk/src-bf/out/install/win-amd64/include`, so that folder must be kept too. If it is lost, make
it again from `local/reborn-048/sdk/src-bf` (extract `sdk/src-bf` from commit `96ff0b1f` of `local/reborn-src`
first if needed), either by building and installing the SDK (`cmake --preset win-amd64` and `cmake --build
out/build/win-amd64 --config Release --target install`, removing any entry added under
`HKCU:\Software\Kitware\CMake\Packages\rexglue`) or by copying the headers as `cmake/rexglue_install.cmake` installs
them (`include/rex` with `rex/version.h` at version `0.10.0`, the vendored headers it lists, plus `fmt` and `spdlog`
from `thirdparty/`).

## NativeXRenderer 0.4.8.7 (task T-0245)

- `src/ground_shaders.h`: the ground's pixel shaders (`src/ground_shaders.inc`, written by `tools/ground_list.py`
  from NativeXRenderer's `bf_ground.inc`; `--check` compares), GroundKind, QuadPredication (D264), PartitionOverlap
  (D263, 0.005), TerrainHeightBinding and terrain_overlap. `host_draw.cpp` moves the depth range of a terrain overlap
  draw by PartitionOverlap.
- `src/host_draw.cpp`: bit 38 of a vertex shader's modification (`kVertexNanClip`, N16) when `DrawOptions::nan_clip`
  (the session sets it only for a set of configuration format 2 with clip distances); a pipeline already bound in the
  command buffer is not bound again (N20); the guest memory binding is 1, 2 or 4 storage buffers
  (`Geometry::memory_parts`, N07).
- `src/pipelines.cpp`: `stop` cancels the queued compiles at the quit (N14); `compile_threads` counts the workers by
  D135, D257 and D262. `SessionConfig::compile_workers` turns the workers on.
- `src/pipeline_state.cpp`: `alpha_to_coverage_setting` and the default "blend" (N08).
- `src/samplers.h`, `src/texture_sets.cpp`: a sampler that failed is replaced by the device's fallback sampler (N06).
- `src/session.cpp`: `lost()`, and `BF_TEST_DEVICE_LOST=<seconds>` marks the device lost (N01).
- Tests: `test/test_rules.cpp` (the rules, no GPU), the stop in `test_pipelines.cpp`, the lost device in
  `test_session.cpp`, the kept pipelines in `test_host_draw.cpp`.
