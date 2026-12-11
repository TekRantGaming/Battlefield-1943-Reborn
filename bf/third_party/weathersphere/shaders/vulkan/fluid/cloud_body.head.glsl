// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/cloud_body.head.glsl: BF1943 NativeXRenderer fluid.cpp's kCloudBody (with lib/fluid/cloud.glsl, vulkan/fluid/cloud_body.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
layout(set = 0, binding = 23) uniform sampler2D g_cloud_in;
layout(set = 0, binding = 24, rgba32f) uniform writeonly image2D g_cloud_out;
layout(set = 0, binding = 25) uniform sampler2D g_conv_in;
layout(set = 0, binding = 26, rgba16f) uniform writeonly image2D g_conv_out;
layout(set = 0, binding = 27) uniform sampler2D g_weather;
layout(set = 0, binding = 28) uniform sampler3D g_shape;  // D234: the clouds' shape volume (r: their columns)
