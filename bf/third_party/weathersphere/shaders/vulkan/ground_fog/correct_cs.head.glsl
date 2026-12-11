// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/correct_cs.head.glsl: BF1943 NativeXRenderer ground_fog.cpp's kCorrectCS (with lib/ground_fog/correct.glsl, vulkan/ground_fog/correct_cs.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D g_vel;
layout(set = 0, binding = 2) uniform sampler2D g_fog;
layout(set = 0, binding = 3) uniform sampler2D g_amount;
layout(set = 0, binding = 4) uniform sampler2D g_guess_motion;  // the prediction (its place now)
layout(set = 0, binding = 5) uniform sampler2D g_guess_fog;
layout(set = 0, binding = 6) uniform sampler2D g_guess_amount;
layout(set = 0, binding = 7) uniform sampler2D g_aux;           // the last step's divergence and curl (its place then)
layout(set = 0, binding = 8) uniform sampler2D g_solid;
layout(set = 0, binding = 9) uniform sampler2DArray g_height;   // the terrain's heightmap (as grass.cpp reads it)
layout(set = 0, binding = 10, rgba16f) uniform writeonly image2D g_motion_out;
layout(set = 0, binding = 11, rgba16f) uniform writeonly image2D g_fog_out;
layout(set = 0, binding = 12, rgba16f) uniform writeonly image2D g_amount_out;
layout(set = 0, binding = 13, r16f) uniform writeonly image2D g_picture;  // a developer's view (NXR_GROUND_FOG_PICTURE)
