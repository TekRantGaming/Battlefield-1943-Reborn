// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/common_block.glsl: BF1943 NativeXRenderer sky.cpp's kCommonBlock:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Before it in the constant: vulkan/version.glsl and the block, vulkan/blocks/sky_constants.glsl (generated from
// spec/blocks/sky_constants.toml by tools/ws_spec.py).

layout(set = 0, binding = 1) uniform sampler2D weatherTex;
