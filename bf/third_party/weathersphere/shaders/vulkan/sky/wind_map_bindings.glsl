// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/wind_map_bindings.glsl: BF1943 NativeXRenderer sky.cpp's kWindMapBindings:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 3) uniform sampler2DArray heightTex;  // the terrain's heightmap (as the fog pass reads it)
layout(set = 0, binding = 4, rgba32f) uniform writeonly image2D windOut;  // xy the wind (world x, z), z how stirred, w the ground's height
