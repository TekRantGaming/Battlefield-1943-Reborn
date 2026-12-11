// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/fog_shared.glsl: BF1943 NativeXRenderer sky.cpp's kFogShared (with lib/sky/fog_shared.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2DArray coverTex;
layout(set = 0, binding = 4) uniform sampler2D sceneTex;  // D190: the scene as drawn before the fog (the sea's reflection)
layout(set = 0, binding = 5) uniform sampler2D seaMaskTex;  // D190: where the sea is drawn (its depth; 0 elsewhere)
layout(set = 0, binding = 6) uniform sampler2D seaAfterTex;  // D190: the picture just after the sea was drawn
layout(set = 0, binding = 7) uniform sampler2D seaFloorTex;  // D190: the world's depth without the sea (0: not known)
layout(set = 0, binding = 29) uniform sampler2D blockTex;  // D304: the blocker map (Sky::BlockerTarget): the top of what stands over each place, 0 to 1 over its height range (0: nothing)
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
