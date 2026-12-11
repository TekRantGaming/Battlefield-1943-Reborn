// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/fog_ps.head.glsl: BF1943 NativeXRenderer sky.cpp's kFogPS (with lib/sky/fog.glsl, vulkan/sky/fog_ps.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 23) uniform samplerCube skyCubeTex;  // D291: the sky-light cube (Sky::ComposeSkyCube)
layout(set = 0, binding = 28) uniform sampler2D glowTex;  // D301: the fog's glow (Sky::DrawGlow): the scene before the fog spread wider mip by mip
