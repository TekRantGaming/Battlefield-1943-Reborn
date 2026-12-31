# port/renderer/resources

Task T-0042: textures, vertex and index data and readbacks with no guest page watching. Host C++20 with the
standard library. Nothing here is game code or SDK code, and nothing here needs a graphics API: what comes out
is host bytes and ranges, for whichever backend uploads them (no Vulkan backend exists yet, see
docs/renderer-resources.md).

| File | What |
|---|---|
| `src/formats.h`, `.cpp` | The 64 Xenos texture formats: block size, bits, and the load kind NativeXRenderer picks for each |
| `src/fetch.h`, `.cpp` | A texture fetch constant read into its fields, and the texture cache's key with the mip range cleaned up |
| `src/layout.h`, `.cpp` | The guest layout: tiled addresses (2D and 3D), packed mips, row pitches, slice strides, extents |
| `src/load.h`, `.cpp` | The CPU load (point 1): untiling, the endian swap and the copy of each host level, and the hash the comparison uses |
| `src/ranges.h`, `.cpp` | The announced dirty ranges (point 2), the uploads by range (point 3), the readback list (point 4), the debug mode for changes no call announced (point 5) |
| `test/run.py` | Builds and runs the differential test |
| `test/test_resources.cpp` | The test: ours against the reference, and the range classes against a model with a number per byte |
| `test/reference.h`, `test/sdk_reference.cpp` | The reference: the SDK's texture_util, and a model of NativeXRenderer's LoadFromMemory, built from `local/` (never committed) |

## How it is run

```
python -I port/renderer/resources/test/run.py [--rounds N] [--seed N ...]
```

It needs clang++ and the SDK at `local/reborn/sdk/src-bf` of the main checkout. Output goes to `build/T-0042/`.

## In the game

The program announces the changed ranges (`port/app/src/bind_library.cpp`, `bind_render_draw.cpp`, `bind_play.cpp`), and the
host textures (`port/renderer/draw/src/host_textures.h`) load with `load.h`. The check that found and proved the
announcements ran in a private test build of Reborn beside NativeXRenderer. That build's files are gone since 23 December
2026. docs/renderer-resources.md has its results.

## What the test proves, and what it does not

Proven on random inputs (VERIFIED, seeds 1 to 3 at 20,000 rounds, 0 failures; the counts are in
swarm/reports/T-0042.md):

- the format table equals the SDK's FormatInfo for all 64 formats;
- the fetch constant's fields, the size and page cleanup and the cache key equal the SDK's for random words;
- the tiled offsets, their upper bounds and the packed mip offsets equal the SDK's;
- the guest layout equals GetGuestTextureLayout, for every level the SDK fills;
- the CPU load equals the model of NativeXRenderer's load, level by level and byte by byte, for every copy format,
  every dimension, tiled and linear, packed or not, all four endian modes;
- the dirty ranges and the uploads by range equal a model that keeps a number per byte.

Not proven by this test:

- **That the model is NativeXRenderer's load.** The model's endian rule is read in the SDK's load shaders
  (docs/renderer-resources.md). The comparison in the game proves the loads: every load of the final round equals
  NativeXRenderer's (VERIFIED, run r5).
- The conversion formats other than k_5_6_5 (`LoadKind::kConvert`) are not loaded. `load_texture` fails on them with
  a reason. None ran on the routes.
