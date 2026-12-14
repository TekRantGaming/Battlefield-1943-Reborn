// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/wet_ps.head.glsl: BF1943 NativeXRenderer sky.cpp's kWetPS (with lib/sky/wet.glsl, vulkan/sky/wet_ps.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 2) uniform sampler2D srcTex;
// D470: the mesh baked into its texture's space (the host's, from the model's triangles: meshA the place on the mesh a
// texel shows, metres in the mesh's frame, w 1 covered; meshB its smooth facing), and the CC0 drops' (data/lens: rg
// normal, b coverage, a phase) and drips' (data/particles: r a streak, gb its facing, a its timing) textures, the
// walls' (D453, D436).
layout(set = 0, binding = 3) uniform sampler2D meshA;
layout(set = 0, binding = 4) uniform sampler2D meshB;
layout(set = 0, binding = 5) uniform sampler2D beadTex;
layout(set = 0, binding = 6) uniform sampler2D dripTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
