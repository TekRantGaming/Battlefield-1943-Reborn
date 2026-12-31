# port/renderer/features/ao

Ambient occlusion (XeGTAO) and screen space global illumination on our render layer (task T-0212, rows 13 and 14 of
docs/renderer-parity.md). docs/renderer-feature-ao.md has what is proven and what is left. PC code (host C++20 with the
standard library) on our Vulkan backend; nothing of NativeXRenderer, DiligentCore or ReXGlue at run time.

| File | What |
|---|---|
| `src/compute.h`, `src/compute.cpp` | Programs with NativeXRenderer's bindings and samplers, working images, descriptor sets a frame at a time, the constants written in the command buffer |
| `src/gtao.h`, `src/gtao.cpp` | XeGTAO at the AO point: NativeXRenderer's gtao.cpp written again on the backend |
| `src/ssgi.h`, `src/ssgi.cpp` | The GI at the same point: NativeXRenderer's ssgi.cpp written again |
| `src/opaque_effects.h`, `src/opaque_effects.cpp` | Around them, as NativeXRenderer's renderer: the scene's targets, the projection vote, the radius from the depth curve, the order AO then GI |
| `src/gtao_spirv.inc`, `src/ssgi_spirv.inc` | The SPIR-V of `shaders/`, written by `test/shaders.py --write` |
| `src/gtao_first_spirv.inc`, `src/first_spirv.inc` | Our own faster forms of the occlusion's and the light's programs. The game takes them; `BF_FEATURES_AO_READS=0` takes NativeXRenderer's |
| `shaders/` | NativeXRenderer's GLSL, unchanged (MIT; XeGTAO by Intel, MIT; King Kong Recompiled's GTAO and GI, MIT). `shaders/NOTICE.md` has the notices |
| `game/ao_glue.h`, `game/ao_glue.cpp` | In the game: the effects at the glue's draws, Resolves and Present; the report's `feature ao` lines |
| `test/run.py`, `test/test_constants.cpp`, `test/reference_nxr.h` | The constants against NativeXRenderer's own Apply, taken from local/reborn at test time |
| `test/shaders.py` | The SPIR-V check: ours as written, and the same words as NativeXRenderer's strings compile to |

Tests, from the repository root (clang++, the SDK under the main checkout's `local/reborn`; no GPU):

```
python -I port/renderer/features/ao/test/run.py [--rounds N] [--seed N ...]
```
