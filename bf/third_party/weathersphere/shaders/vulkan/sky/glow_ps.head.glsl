// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/glow_ps.head.glsl: BF1943 NativeXRenderer sky.cpp's kGlowPS (with lib/sky/glow.glsl, vulkan/sky/glow_ps.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 2) uniform sampler2D glowSrcTex;
layout(set = 0, binding = 3) uniform sampler2D glowLowerTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
