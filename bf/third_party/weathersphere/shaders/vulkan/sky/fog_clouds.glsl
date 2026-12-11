// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/fog_clouds.glsl: BF1943 NativeXRenderer sky.cpp's kFogClouds:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 8) uniform sampler3D shapeTex;
layout(set = 0, binding = 9) uniform sampler3D detailTex;
// D221: the clouds as laid over the view this frame (CloudsOver, before the fog): their shadows are kept off them.
layout(set = 0, binding = 10) uniform sampler2D overCloudTex;
layout(set = 0, binding = 11) uniform sampler2D overWhereTex;
layout(set = 0, binding = 12) uniform sampler2D stormCloudTex;  // D229: the storm's flow map from the fluid
layout(set = 0, binding = 13) uniform sampler2D stormConvTex;   // D229: its convection
layout(set = 0, binding = 14) uniform sampler2D groundTex;      // D231: the ground fog pushed about (D267, third step: its billows' two carried layers' offsets, m: rg and ba)
layout(set = 0, binding = 22) uniform sampler3D froxelTex;       // D290: the air's volume (Sky::DrawFroxels): r, g the shade's sums, b the sun let through
layout(set = 0, binding = 24) uniform sampler3D airTex;          // D296: the air's light (rgb) and what shows through it (a), to each cell's far end
layout(set = 0, binding = 25) uniform sampler2D airColTex;       // D296: the air's colour by direction past the volume (rgb), the sun's share of it (a)
layout(set = 0, binding = 20) uniform sampler2D worldDepthTex;   // D267, fourth step: the world's depth before the weapon cleared it (0: not known)
layout(set = 0, binding = 19) uniform sampler2D groundAmountTex; // D267, third step: how much fog (r, 1 at rest), how stirred (g), inside a room (b)
layout(set = 0, binding = 15) uniform sampler2DArray heightTex; // D231: the terrain's heightmap (grass.cpp reads it so)
layout(set = 0, binding = 16) uniform sampler2D cloudMassTex;   // D232: the clouds' mass as particles (cloud_mass.h)
layout(set = 0, binding = 17) uniform sampler2D planarTex;      // D252: the world mirrored in the sea (DrawPlanar)
layout(set = 0, binding = 18) uniform sampler2D planarDepthTex; // D252: its depth (0: nothing there)
layout(set = 0, binding = 26) uniform sampler2D rainMapTex;      // D298: the rain map round the eye (Sky::DrawRainMap): r the rain, g the ground's wetness
