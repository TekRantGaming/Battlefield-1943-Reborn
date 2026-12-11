// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/wet_ps.head.glsl: BF1943 NativeXRenderer sky.cpp's kWetPS (with lib/sky/wet.glsl, vulkan/sky/wet_ps.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 2) uniform sampler2D srcTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
