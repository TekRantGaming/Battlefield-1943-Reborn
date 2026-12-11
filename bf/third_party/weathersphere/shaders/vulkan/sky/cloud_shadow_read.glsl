// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/cloud_shadow_read.glsl: BF1943 NativeXRenderer sky.cpp's kCloudShadowRead (with lib/sky/cloud_shadow_read.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 21) uniform sampler2D cloudShadowTex;  // D278: the clouds' shadow map (D275), for the ground and the air
