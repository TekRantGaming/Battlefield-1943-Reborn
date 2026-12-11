// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/froxel_cs.head.glsl: BF1943 NativeXRenderer sky.cpp's kFroxelCS (with lib/sky/froxel.glsl, vulkan/sky/froxel_cs.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 22) uniform sampler3D froxelLastTex;
layout(set = 0, binding = 23, rgba16f) uniform writeonly image3D froxelOut;
layout(set = 0, binding = 24, rgba16f) uniform writeonly image3D airOut;     // D296
layout(set = 0, binding = 25, rgba16f) uniform writeonly image2D airColOut;  // D296
layout(set = 0, binding = 26) uniform sampler2D skyTableTex;   // D296: the sky pass's table (kSkyPS)
layout(set = 0, binding = 27) uniform sampler2D airThroughTex; // D296: D288's tables
layout(set = 0, binding = 28) uniform sampler2D airManyTex;
