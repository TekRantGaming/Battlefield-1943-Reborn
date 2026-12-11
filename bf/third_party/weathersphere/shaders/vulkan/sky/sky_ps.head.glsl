// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/sky_ps.head.glsl: BF1943 NativeXRenderer sky.cpp's kSkyPS (with lib/sky/sky.glsl, vulkan/sky/sky_ps.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


#ifndef SKY_DITHER
#define SKY_DITHER 1.0
#endif
#ifndef AIR_SKY_SCALE
#define AIR_SKY_SCALE 21.4
#endif
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2D cloudTex;
layout(set = 0, binding = 4) uniform sampler3D shapeDebugTex;
layout(set = 0, binding = 5) uniform sampler3D detailDebugTex;
layout(set = 0, binding = 6) uniform sampler2D skyTableTex;  // D277: the physical sky by direction (Sky::DrawSkyTable)
layout(set = 0, binding = 7) uniform sampler2D airThroughTex;  // D288: what the air lets through to its top, by height and direction
layout(set = 0, binding = 8) uniform sampler2D airManyTex;     // D288: the light scattered more than once, by the sun's height and the place's
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
