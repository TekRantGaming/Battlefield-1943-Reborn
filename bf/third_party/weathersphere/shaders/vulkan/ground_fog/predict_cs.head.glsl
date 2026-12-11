// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/predict_cs.head.glsl: BF1943 NativeXRenderer ground_fog.cpp's kPredictCS (with lib/ground_fog/predict.glsl, vulkan/ground_fog/predict_cs.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D g_vel;     // the air, the last step's (its place then)
layout(set = 0, binding = 2) uniform sampler2D g_fog;     // the billows' layers, the last step's
layout(set = 0, binding = 3) uniform sampler2D g_amount;  // the fog, the last step's
layout(set = 0, binding = 4) uniform sampler2D g_solid;   // what stands in the fog (its place now)
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D g_guess_motion;
layout(set = 0, binding = 6, rgba16f) uniform writeonly image2D g_guess_fog;
layout(set = 0, binding = 7, rgba16f) uniform writeonly image2D g_guess_amount;
