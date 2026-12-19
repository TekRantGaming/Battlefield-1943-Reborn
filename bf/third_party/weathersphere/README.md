# WeatherSphere

Weather, clouds, atmosphere and lighting for real-time games, by Bryan J. Amrein (ZALIAS™): the sky and its
tables, volumetric clouds, fog and ground fog, rain, snow, lightning and wind, with their sounds and sync.

Engine-agnostic by design:

- `crates/weathersphere-core` - the shared core in Rust (std and serde only): weather state and presets, storm, wind,
  rain and snow maths, sky tables, lightning, noise, sync encoding, the sound mix.
- `crates/weathersphere-ffi` - a C interface over the core, for C and C++ engines.
- `spec/` - the constants, settings and presets, defined once; generated into each language and shader (for now the
  renderer's constant blocks: see "Constant blocks" below).
- `shaders/lib` - the shader maths as GLSL functions; `shaders/vulkan` (and later `shaders/godot`) the per-engine
  entries. See "Shaders" below.
- `backends/` - one per engine (Diligent first; Godot next; Bevy planned, see [docs/bevy.md](docs/bevy.md)). `backends/diligent` holds Battlefield 1943 Reborn's
  GPU passes over DiligentCore that are wholly WeatherSphere's (the sun rays, the ground fog's fluid, the cloud mass),
  compiled into the engine's own target by `weathersphere_diligent_backend(<target> HOST_INCLUDE <dir>)`
  (`cmake/WeatherSphereDiligent.cmake`). For now they still include the engine's GLSL compiler (`glsl.h`) and logging
  (`rex/logging.h`) by name and live in its namespace; the sky's passes, the storm fluid and the clouds' shadow part
  follow once they are free of other people's code.

- `cpp/port` - a thin C++ face over the core for Battlefield 1943 Reborn's port (the sound mix, the weather state's
  sync encoding, the buffeting's stick nudge as C++ types and functions): the work is the core's
  (`crates/weathersphere-core/src/mix.rs`, `codec.rs`, `buffet.rs`); these files only convert and call
  `weathersphere.h`.

First used in Battlefield 1943 Reborn and Project Beachhead. Being set up: see the layout plan for the steps.

## Building

Rust (rustup's stable toolchain) for the core: `cargo test` and `cargo clippy --all-targets` in this folder.

C and C++ programs built with CMake take this folder with `add_subdirectory` and link `weathersphere::ffi` (the core's C
interface: `crates/weathersphere-ffi/include/weathersphere.h`; CMake runs `cargo build --release --locked` for it, its
target folder under the build folder) or `weathersphere::port` (`cpp/port`, included as `"port/<name>.h"`, the C++ face
that brings `weathersphere::ffi` with it).
The build machine needs cargo; nothing else is downloaded but the crates.io dependencies cargo fetches. See
`CMakeLists.txt` for the C runtime (Windows), cross targets and the system libraries; as the top-level project it also
builds and runs small C and C++ programs over the C interface and the C++ face (`ctest`).

The sound mix, the sync encoding and the buffeting were C++ until the layout plan's step 5. The Rust gives the same
results bit for bit (every sample as a float, every wire byte both ways, every stick), checked by an old-against-new
harness over millions of inputs, NaN, infinities and malformed messages included. To keep that so: the floating-point
operations stay in the C++'s order, with no fused multiply-adds (Rust never fuses; the C++ was built with clang's
precise model for x86-64 with SSE4.1 and no FMA); `crates/weathersphere-core/src/cpp.rs` gives the C++ library's
`min`, `max`, `clamp`, `lround` and x86's conversions where Rust's own differ for NaN, -0 or values out of range.

The renderer's CPU maths followed in step 6 (`noise.rs`, `sky.rs`, `storm.rs`, `lightning.rs`, `wind.rs`): the clouds'
noise volumes and weather map byte for byte, the sky's palette and light over the day, the storm and the lightning, the
same way. The sines, cosines, exponentials, powers, `atan2`, `fmod` and the rest are not Rust's own: Rust's standard
library calls the platform's C maths library for them (on Windows the Universal CRT, `sinf`, `expf`, `pow` and so on,
which the C++ calls too: the static library defines none of its own), so both get the same bits. On Linux both call
glibc's libm, again the same functions for both (not yet proven there by a harness). Where two different NaNs meet in
an addition or a multiplication, which one comes out depends on how the compiler happened to order the operands (the
C++ itself gives different NaNs at different call sites); `cpp::add_f32` and `cpp::mul_f32` keep the C++'s choice
where it was followed.

## Shaders

`shaders/` holds the GLSL of Battlefield 1943 Reborn's renderer (Vulkan GLSL 4.50, compiled at run time with
glslang), moved out of its C++ raw strings (layout plan, step 3):

- `shaders/lib/<pass>/` - functions only: no bindings, no inputs or outputs, no `main`, no `gl_` built-ins. They still
  read the renderer's constant blocks (`SkyConstants`, ...) and the textures its entries bind, by name.
- `shaders/vulkan/<pass>/` - the entries: the bindings, inputs and outputs, `main`; `shaders/vulkan/blocks/` the constant
  blocks, generated from `spec/blocks` (below).
- `shaders/manifest.txt` - which files, one after another, make each of the renderer's source strings
  (`<namespace> <constant> <files...>`). The game joins those strings into its shaders as before, with its
  `NXR_SKY_DEFINES` switches (the `#ifndef` blocks stay in the files as they were).

`weathersphere_embed_glsl(<target> ...)` (`cmake/WeatherSphereGlsl.cmake`, with `cmake/embed_glsl.cmake`) writes them
into a header of raw strings at build time. Each file's licence header (its first lines, from
`// SPDX-License-Identifier:` to the first empty line) is dropped there, so it never reaches the program's shaders, and
the strings are byte for byte what the renderer had before. Lines `//@ext <name>` are extension points: a program
passes its own pieces for them (`INSERTS`). Without one, a lone `//@ext <name>` line is left out, and a block
`//@ext <name> begin` ... `//@ext end` keeps its lines, WeatherSphere's own default there (a piece replaces the whole
block). Battlefield 1943 Reborn fills them with lines inside these shaders that are not WeatherSphere's: the Night Ops
speed-ups and other changes of its own to these shaders (always given), and, behind its `NXR_COMMUNITY_EXTENSIONS`
switch, its Community Night show and night rooms (layout plan step 7).

The shaders stand alone: `python tools/ws_glsl.py check` (Python 3.11 or later and glslangValidator, from the Vulkan
SDK) embeds them with no program's pieces, composes every program of `shaders/programs.txt` (the game's sky, sun
rays, fluid, ground fog and cloud mass programs) and compiles each for Vulkan; `--inserts <file>...` checks a program's
pieces with them. CMake's standalone build runs it as the `glsl_alone` test.

## Host and extensions

`include/weathersphere/host.h` (CMake: link `weathersphere::host`) is what WeatherSphere's renderer side asks of the
engine it draws in: its clocks, the camera, the sea's height, its depth and scene textures (opaque handles, which only
the engine's adapter turns back into textures), logging, the player's settings and environment switches, GPU timing
sections. It is a C table of function pointers (`WsHostC`) and a C++ interface (`ws::Host`, with `ws::HostFromC`
over the table), with no graphics API's types; the engine implements it once (Battlefield 1943 Reborn's is
native-x-renderer's `src/weathersphere_host.cpp`, over Diligent).

`include/weathersphere/extension.h` is `ws::Extension`: an engine's own feature drawn inside WeatherSphere's passes,
kept out of WeatherSphere. An extension fills its constant slots (the blocks' `ext` fields), gives its GLSL pieces
(build time, `INSERTS`, and `Glsl(point)` for code composed at run time), fills its part of a block at the fill points
(`Fill`), answers the passes' few questions (`Bolt`, `SeaGrey`, `WantsPass`) and makes any passes of its own through
the host. The engine registers its extensions with `ws::Extensions()`. Extensions are not WeatherSphere's code and
keep their own authors' licences.

## Constant blocks

`spec/blocks/<name>.toml` describes each of the renderer's std140 constant blocks (layout plan, step 4): its fields in
their order, each one or more vec4 or uvec4, with what it holds. `python tools/ws_spec.py` (Python 3.11 or later, no
packages) writes from them:

- `shaders/vulkan/blocks/<name>.glsl` - the GLSL block declaration, which `shaders/manifest.txt` puts in the shaders;
- `include/weathersphere/blocks/<name>.h` - the C (and C++) struct, with static asserts on its size and every offset
  (CMake: link `weathersphere::blocks`);
- `crates/weathersphere-core/src/blocks.rs` - the Rust structs (`#[repr(C)]`), with tests on every size and offset.

The generated files are committed; `tools/ws_spec.py --check` (run by every CMake build when Python is found) fails when
one differs from what the spec makes. A spec describes a block as it is and is never reordered. An extension slot
(`ext = "<name>"`) keeps room in a block for a program's own fields that are not WeatherSphere's: in GLSL the line
`//@ext <name> else <default>` takes the program's piece or the default; in C the program may define the slot's macro
(`WS_<FILE>_<NAME>`) to its own fields of exactly the slot's size; `tools/ws_spec.py` says more.

## Where it is used

- Battlefield 1943 Reborn takes this repository as a git submodule at `bf/third_party/weathersphere`. Until
  WeatherSphere's own GitHub repository exists (the author's say), that submodule's URL is this local folder
  (`E:/Projects/WeatherSphere`): it works on this machine only, and nothing is pushed anywhere.
- Project Beachhead will take `weathersphere-core` as a cargo path dependency (a git one once the repository is public).

## Licence

All rights reserved. The copyright holder grants Battlefield 1943 Reborn, its maintainers and its contributors
permission to use, copy, modify, build and distribute WeatherSphere as part of that project; any other use needs the
copyright holder's written permission. See [LICENSE](LICENSE).

Versions published before 13 December 2026 were released under the MIT License or the Apache License, Version 2.0,
and keep those grants: see [LICENSE-EARLIER.md](LICENSE-EARLIER.md). Third-party assets keep their own licences:
see [NOTICE](NOTICE). Keep the NOTICE file, unchanged, with any copy.

The build checks the NOTICE: CMake's configure (`cmake/WeatherSphereNotice.cmake`), the shaders' embedding
(`cmake/embed_glsl.cmake`) and the Rust core's `build.rs` stop with "WeatherSphere: NOTICE missing or altered; see
LICENSE" when it is missing or its permission line is altered. Its ID (`WS-NOTICE-BF1943-1ca5ce3e`, from the line's
SHA-256) is in the program: `weathersphere_core::NOTICE_ID`, `ws_notice_id()` and `ws_notice()` in the C interface,
`WEATHERSPHERE_NOTICE_ID` in the generated `weathersphere_notice.h`, a mark in each part, and a line at the top of
each embedded shader.
