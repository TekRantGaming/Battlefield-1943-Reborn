// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/cloud_mass/move_cs.head.glsl: BF1943 NativeXRenderer cloud_mass.cpp's kMoveCS (with lib/cloud_mass/move.glsl, vulkan/cloud_mass/move_cs.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
layout(set = 0, binding = 3) uniform sampler2D g_weather;
