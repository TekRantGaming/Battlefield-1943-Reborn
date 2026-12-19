// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/common_block.glsl: BF1943 NativeXRenderer sky.cpp's kCommonBlock:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Before it in the constant: vulkan/version.glsl and the block, vulkan/blocks/sky_constants.glsl (generated from
// spec/blocks/sky_constants.toml by tools/ws_spec.py).

layout(set = 0, binding = 1) uniform sampler2D weatherTex;
// D662: the stars and the moon's face (data/sky; read by sky_color alone).
layout(set = 0, binding = 60) uniform sampler2D starTex;
layout(set = 0, binding = 62) uniform sampler2D moonTex;
