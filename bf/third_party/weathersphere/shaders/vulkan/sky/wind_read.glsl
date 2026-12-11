// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/wind_read.glsl: BF1943 NativeXRenderer sky.cpp's kWindRead (with lib/sky/wind_read.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 27) uniform sampler2D windMapTex;  // D299: the wind map round the eye (Sky::DrawWindMap)
