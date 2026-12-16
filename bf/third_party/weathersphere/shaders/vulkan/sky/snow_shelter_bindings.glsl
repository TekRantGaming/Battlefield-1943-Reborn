// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/snow_shelter_bindings.glsl: BF1943 NativeXRenderer sky.cpp's kSnowShelterBindings:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 3) uniform sampler2DArray heightTex;  // the terrain's heightmap (as the fog pass reads it)
layout(set = 0, binding = 4) uniform sampler2D blockTex;        // D304: the blocker map (as the fog pass reads it)
layout(set = 0, binding = 5) uniform sampler2D shelterLastTex;  // the last shelter map (carried over)
#ifndef OLD_SHELTER_HALF
layout(set = 0, binding = 6, rgba32f) uniform writeonly image2D shelterOut;  // r the cover since last under cover, g that cover's top (m), b how long under it (s)  (D648: whole floats)
#else
layout(set = 0, binding = 6, rgba16f) uniform writeonly image2D shelterOut;  // r the cover since last under cover, g that cover's top (m), b how long under it (s)
#endif
