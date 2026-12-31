# Our runtime for the recompiled game code

Task T-0098. The game code that is not rendering stays the recompiled C++. Here is what it runs on in place of
ReXGlue's headers and runtime: the CPU context, the vector helpers, the table of functions, the hooks, the time
base, the device registers and the log. docs/runtime.md lists every need and the file that gives it.

The generated C++ is game code. It stays in `local/` and is never committed. It comes in two forms, and the variable
`BF_GAME_CODE` chooses the one that every build script compiles and links (docs/runtime.md, "The two forms"):

| `BF_GAME_CODE` | Made by | Where |
|---|---|---|
| `locals` (the default) | SDK 0.12's generator, for Reborn 0.4.8.12 | `local/recomp/generated-0.4.8.12` |
| `context` | SDK 0.10's generator, for Reborn 0.4.8 | `local/recomp/generated` |

| Folder | What |
|---|---|
| `include/bf/runtime/` | the runtime's headers |
| `include/rex/` | the include names that the generated code writes, on the headers above. No SDK file is behind them |
| `src/` | the runtime's code |
| `build/` | the build of the game code on this runtime, the check of the frozen copy |
| `tests/` | the proofs that this runtime and the old one agree |

## Build

```
python -I port/runtime/build/frozen.py                         # the form's folder is the frozen copy
python -I port/runtime/build/runtime_build.py compile          # all of the game code on our runtime
python -I port/runtime/build/runtime_build.py link             # as one shared library, with no SDK library
```

Output goes to `build/runtime/`. Nothing here starts a code generator, and nothing starts the game.

On Linux (WSL Ubuntu 24.04, clang 20) the same compile and link commands work. From a worktree set `BF_LOCAL`
to the main checkout's `local` as WSL names it, since git in WSL cannot read a Windows worktree's link. Set
`HOME` and `TMPDIR` to folders under `build/` and a core limit of 1 byte (`prlimit --pid $$ --core=1:1`), so
nothing is written outside the project.

## Tests

```
python -I port/runtime/tests/run_tests.py                      # the runtime, and each helper against the SDK's
python -I port/runtime/build/runtime_build.py compile --side sdk
python -I port/runtime/build/runtime_build.py compile --side compare
python -I port/runtime/tests/compare_code.py                   # the machine code of both, function by function
python -I port/runtime/tests/differential_run.py build
python -I port/runtime/tests/differential_run.py run           # every function on both, random inputs
python -I port/runtime/tests/differential_run.py run --planted # must find differences
python -I port/runtime/tests/differential_run.py build --forms # both forms compiled first, each on our runtime
python -I port/runtime/tests/differential_run.py run --forms   # every function in both forms
python -I scripts/verify/run_all.py --sdk port/runtime/include --list FILE --build DIR --output TSV
```

The last line is the Level 1 harness with our headers in place of the SDK's. Run the same list without `--sdk`
and compare the two result files. Give both an `--output` under `build/`: the default is a tracked file.

The compare and differential tests need the SDK of the private Reborn build as the reference, and Windows.

## Make the generated C++ once

The C++ is frozen. The build compiles the copy in `local/recomp/` and never runs a code generator. A player or
developer makes that copy once, from their own game.

The form `locals`: `python -I port/generator/generate.py --take`, our own generator
([port/generator](../generator/README.md)). It translates your `local/pkg/default.xex`, checks the files with
`frozen.py` and copies them to `local/recomp/generated-0.4.8.12/`. It must print `frozen` for both folders. The first
copy, of 22 December 2026, came from the generator of ReXGlue's SDK 0.12: the same files, byte for byte.

The form `context`:

1. Extract your own Battlefield 1943 package (title ID 5841097E) to `local/pkg/`. Reborn's
   `tools/stfs_extract.py` does it. `local/pkg/default.xex` must have the SHA256 in docs/setup.md.
2. Get Reborn `v0.4.8-testing` and build its SDK once (its BUILDING.md, step 2). That gives
   `rexglue.exe` 0.10.0, the code generator. It is a tool of this one step. The game does not need it.
3. In an ignored work folder, put `bf1943_manifest.toml`, `overrides.toml` and `missing_funcs.toml` from
   Reborn's `bf/` folder. In the manifest set `file_path` to the full path of your `default.xex` and
   `game_root` to its folder, with forward slashes.
4. Run `rexglue.exe codegen bf1943_manifest.toml` in that folder. It takes about 40 seconds.
5. Copy what it wrote in `generated/default/` to `local/recomp/generated/`.
6. Run `python -I port/runtime/build/frozen.py` with `BF_GAME_CODE=context`. It must print `frozen`. Another
   answer means another executable, other lists or another version of the generator: the tests here do not
   cover that copy.

These steps were run here on 22 Nov 2026. The output was the same as the frozen copy in every source and
header. Only the generator's three stamp files differ.
