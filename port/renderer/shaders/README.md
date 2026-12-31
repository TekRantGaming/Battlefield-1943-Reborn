# port/renderer/shaders: the game's shaders

The game's shaders are programs for the Xbox 360's graphics chip. This folder makes SPIR-V of them for Vulkan inside our
program, keeps on disk which shaders and pipelines a player's game met, and hands the renderer what it asks for. No part of
ReXGlue, DiligentCore or glslang is in it. The design, the rules and the proof are in `docs/renderer-shaders.md`.

`sources.txt` lists the files a program needs, for the build scripts, besides every `.cpp` of `translate/`. They are C++20
with the standard library and the header of xxHash.

## What a program uses

| File | What |
|---|---|
| `translate/` | Our translator: microcode in, analysis and SPIR-V out. `NOTICE.md` names whose design it follows |
| `translator_config.h` | What the SPIR-V depends on besides the shader: the facts of the graphics card, the render scale, the switches. As text, with its hash |
| `shader_maker.h` | `ShaderMaker` keeps the microcode and the analysis of every shader and translates any form of it, on any thread |
| `prepared_set.h` | `PreparedSet`, where the renderer looks a translation up. It asks the maker for one it lacks. Also a file of finished translations, for tests |
| `analysis.h`, `modification.h` | What a draw must know of its shaders, and the forms of both that it draws with, from the raw GPU registers |
| `keys.h` | The microcode a draw loads, from the game's own shader objects |
| `variants.h`, `spirv_module.h` | The motion, snow and tint shaders, made from a finished translation |
| `storage_reader.h` | Reads the file with the shaders, translations and pipelines of a player's game |
| `shader_store.h` | Keeps that file: opens it, puts a damaged one right, adds what is new on a thread of its own |
| `shader_list.h` | The translations a start makes: those of the file in this run's forms |
| `stored_pipeline.h` | The file's pipelines in our renderer's values and back, and which of them a start makes |
| `driver_cache.h` | The graphics driver's own results between runs, and the pipelines it refused, for one card and driver |
| `whole_file.h` | Reads a file, adds to one, and puts a new one in place in one step. Waits up to 2 s for another program that holds it |

## Tools and tests

| File | What |
|---|---|
| `test/run.py` | Builds and runs every test. What needs the private copy of Reborn 0.4.8.12 says so and is left out without it |
| `test/test_*.cpp` | Tests with made up data. They need nothing |
| `test/compare_translator.cpp` | Our translator against a set made with the SDK's, word for word |
| `test/compare_variants.cpp` | Our variants against NativeXRenderer's `spirv_patch.cpp` |
| `test/compare_stored_pipeline.cc` | Our conversion of the pipelines against DiligentCore's `VulkanTypeConversions.cpp` |
| `test/time_shader_maker.cpp` | How long a shader takes, and a whole list on some or all threads |
| `setup/both_translators.cpp` | Both translators in one program: each shader in the listed forms and in forms drawn at random |
| `setup/make_set.cpp` (`bf_make_set`) | Makes a set file with our translator |
| `setup/shader_setup.cpp` (`bf_shader_setup`) | Makes the same file with the SDK's translator, as the reference |
| `setup/our_build.py`, `setup/build_setup.py` | Build ours with any compiler, and those beside the private copy with its own |
| `reference.py` | Records what the reference gives its driver, makes and merges the inputs, runs the comparisons |

```
python -I port/renderer/shaders/test/run.py
python -I port/renderer/shaders/reference.py --help
```

The programs beside the private copy have code of ReXGlue or DiligentCore in them. They are tests and no part of the game.

## Gone since 23 December 2026

`nxr/`, `prepared.cmake`, `apply.py` and `run.py` put a prepared set on NativeXRenderer's shader cache in a private copy of
Reborn 0.4.8.7, to draw the four maps with no translation in the game's process. They proved the set before our own renderer
drew the game. `docs/renderer-shaders.md`, section 9, has the results.
