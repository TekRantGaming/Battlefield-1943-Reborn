// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/fog_ps.head.glsl: BF1943 NativeXRenderer sky.cpp's kFogPS (with lib/sky/fog.glsl, vulkan/sky/fog_ps.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 23) uniform samplerCube skyCubeTex;  // D291: the sky-light cube (Sky::ComposeSkyCube)
// D446: the drops' rings where the puddles' splashes were born (the particles' RainRings, vulkan/particles/bindings.glsl):
// 256 x 256 cells of 12.5 cm by world x and z, wrapped; each (x, z, its clock, final diameter in mm + life in s).
layout(std430, set = 0, binding = 35) readonly buffer RainRings { vec4 g_rain_rings[]; };
layout(set = 0, binding = 36) uniform sampler2D beadTex;  // D453: the CC0 drops' texture (data/lens: rg normal, b coverage, a phase)
layout(set = 0, binding = 34) uniform sampler2D surfaceMaskTex;  // D447 to D450: the surface weather's mask (the scene's size: r foliage, g roads, b the white grass; black without it)
layout(set = 0, binding = 43) uniform sampler2D roadMapTex;  // D668: the level's roads seen from above (r 1 a road, with mips; over the heightmap's own square, terr_uv)
layout(set = 0, binding = 28) uniform sampler2D glowTex;  // D301: the fog's glow (Sky::DrawGlow): the scene before the fog spread wider mip by mip
#ifndef OLD_WET_GLOSS
layout(set = 0, binding = 30) uniform sampler2D puddleNoiseTex;   // D433: the puddles' breakup noise (data/puddles, CC0; 500 m a tile)
layout(set = 0, binding = 31) uniform sampler2D puddleRippleTex;  // D433: the puddles' ripples, 8 x 4 frames (rg rain rings, ba wind waves)
layout(set = 0, binding = 32) uniform sampler2D dripTex;          // D436: the walls' run-off (data/particles, CC0: r a streak, a its timing)
layout(set = 0, binding = 37) uniform sampler2D snowNormalTex;    // D494: the lying snow's normals (data/particles, CC0: rg settled, ba trodden, 0.5 flat; 5 m a tile)
layout(set = 0, binding = 38) uniform sampler2D snowSweptTex;     // D494: its wind-swept drifts' normals (data/particles, CC0: rg and ba two layers, 0.5 flat; 5 m a tile)
layout(set = 0, binding = 39) uniform sampler2D snowShelterTex;   // D495: the snow's shelter map (Sky::DrawSnowShelter: r the cover since the place was last under cover, g that cover's top, b how long it has been under it)
layout(set = 0, binding = 40) uniform sampler2D snowTrailTex;     // D501: the snow's trail field (SnowTrail: r its height, resting 0.749, pressed lower and piled at the rims; snow_f its place)
layout(set = 0, binding = 33) uniform sampler2D snowScatterTex;   // D438: the snow's scatter (data/particles, CC0; the cover's edges)
#endif
