# WeatherSphere in Bevy (planned)

Planned by the author (16 December 2026: "I do plan for Bevy support"). Nothing is built yet. This is what is known now.

## What carries over

- `crates/weathersphere-core` is Rust with std and serde only: weather state, storm, wind, sky tables, lightning, noise,
  sync and the sound mix can be used from a Bevy program as they are, as ordinary systems and resources.
- The constant blocks' Rust structs are generated already (`src/blocks.rs`, `#[repr(C)]`, std140 offsets tested). The
  largest, the sky's, is about 8 KB.
- `shaders/lib` is functions only, with no bindings, so the shader maths can be shared; only entries are per engine.

## What has to be made

- `backends/bevy`: a plugin crate in the place `backends/diligent` has: the passes (sky tables, sky, clouds and their
  shadow and history, fog, rain and snow, sun rays) as render graph nodes or compute passes, with the camera's depth.
- The host's side (`include/weathersphere/host.h`: clocks, camera, sea height, depth and scene textures, settings) from
  Bevy's resources and extracted camera data.
- The shaders. Bevy draws through wgpu, whose own language is WGSL; ours is Vulkan GLSL 4.50 compiled by glslang. Ways,
  to be tried in this order:
  1. glslang to SPIR-V at build time, given to wgpu as SPIR-V (a Bevy feature). One source; native only, not the web.
  2. SPIR-V to WGSL with naga at build time, the result committed and checked as the constant blocks are. Web too.
  3. WGSL by hand. A second copy of every formula: avoid.
  The likely trouble: combined texture samplers and derivatives outside fragment shaders. Try the sky's program first.
- The generated blocks may need Bevy's or wgpu's plain-data traits, behind a cargo feature, so the core keeps its few
  dependencies.

## A small example to read

[bevy-volumetric-clouds](https://github.com/evroon/bevy-volumetric-clouds) (evroon, MIT, read at version 0.2.0, Bevy 0.20).
One layer of clouds in a compute shader, drawn on a sky box.

- Useful: how a plugin embeds and loads its shaders, makes its noise textures in a compute pass once, gives its settings
  as a resource, passes the camera's matrices each frame, and keeps a debug panel and fly camera behind features.
- Not useful: the clouds themselves. Ours have several scattering orders, three layers by the weather, and history that
  holds while the camera moves; theirs, by its README, ignores depth and cannot be flown into.
- Do not copy its noise functions: two of them name Shadertoy as their source, whatever the repository's licence.

## To decide first

- **Licence.** WeatherSphere is all rights reserved, with a grant to Battlefield 1943 Reborn only. A crate others can use
  needs a licence for them, and Bevy's own plugins are usually MIT or Apache 2.0.
- **Bevy version.** Bevy changes its renderer's interface with each release: choose one and stay with it until it works.
- **Extent.** Sky and clouds first, as they need only the camera and its depth; rain, snow and wet ground after, as they
  need the scene's materials.
