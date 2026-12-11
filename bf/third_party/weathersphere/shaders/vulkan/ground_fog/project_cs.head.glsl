// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/project_cs.head.glsl: BF1943 NativeXRenderer ground_fog.cpp's kProjectCS (with lib/ground_fog/project.glsl, vulkan/ground_fog/project_cs.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D g_p;
layout(set = 0, binding = 2) uniform sampler2D g_solid;
layout(set = 0, binding = 3, rgba16f) uniform image2D g_motion;
