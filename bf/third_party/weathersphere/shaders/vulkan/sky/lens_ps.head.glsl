// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/lens_ps.head.glsl: BF1943 NativeXRenderer sky.cpp's kLensPS (with lib/sky/lens.glsl, vulkan/sky/lens_ps.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 2) uniform sampler2D sceneTex;
layout(set = 0, binding = 3) uniform sampler2D glassTex;       // D191: the panes' depth (0: no glass)
layout(set = 0, binding = 4) uniform sampler2D worldDepthTex;  // the world's depth before the first person weapon
layout(set = 0, binding = 5) uniform sampler2D viewDepthTex;   // the view's depth at its end
layout(set = 0, binding = 6) uniform sampler2D reflectTex;     // the scene again, filtered
// D451, D452: data/lens (CC0): the drops (rg normal, b coverage, a phase), the runs (r trail, g sideways normal, b head),
// the frost's normal (rg) and its growth noise (r).
layout(set = 0, binding = 7) uniform sampler2D lensDropTex;
layout(set = 0, binding = 8) uniform sampler2D lensDripTex;
layout(set = 0, binding = 9) uniform sampler2D frostNormalTex;
layout(set = 0, binding = 10) uniform sampler2D frostScatterTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
