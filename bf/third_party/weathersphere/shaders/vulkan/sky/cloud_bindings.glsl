// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/cloud_bindings.glsl: BF1943 NativeXRenderer sky.cpp's kCloudBindings:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).


layout(set = 0, binding = 2) uniform sampler3D shapeTex;
layout(set = 0, binding = 3) uniform sampler3D detailTex;
//@ext sky.cloud_bindings.1
layout(set = 0, binding = 8) uniform sampler2D stormCloudTex;  // D229: the storm's flow map from the fluid
layout(set = 0, binding = 10) uniform sampler2D cloudMassTex;  // D232: the clouds' mass as particles (cloud_mass.h)
layout(set = 0, binding = 9) uniform sampler2D stormConvTex;   // D229: its convection
layout(set = 0, binding = 11) uniform sampler2D cloudShadowTex; // D275: the clouds' shadow map (Sky::DrawCloudShadow)
layout(set = 0, binding = 12) uniform sampler3D cloudLightTex;     // D292: the clouds' light cache (Sky::DrawCloudLight),
layout(set = 0, binding = 13) uniform sampler3D cloudLightFarTex;  // its near and far volumes
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec4 out_where;
