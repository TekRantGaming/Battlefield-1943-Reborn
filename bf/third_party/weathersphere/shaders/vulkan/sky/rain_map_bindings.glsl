// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/rain_map_bindings.glsl: BF1943 NativeXRenderer sky.cpp's kRainMapBindings:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 2) uniform sampler3D shapeTex;
layout(set = 0, binding = 3) uniform sampler3D detailTex;
layout(set = 0, binding = 8) uniform sampler2D stormCloudTex;
layout(set = 0, binding = 9) uniform sampler2D stormConvTex;
layout(set = 0, binding = 10) uniform sampler2D cloudMassTex;
layout(set = 0, binding = 11) uniform sampler2D rainLastTex;   // the last map (its wetness carried over)
layout(set = 0, binding = 12, rgba32f) uniform writeonly image2D rainOut;  // r the rain, g the wetness, b the columns' own rain, a the snow cover (D302)
