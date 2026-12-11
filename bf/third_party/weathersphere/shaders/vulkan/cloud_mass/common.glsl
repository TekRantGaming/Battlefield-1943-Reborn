// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/cloud_mass/common.glsl: BF1943 NativeXRenderer cloud_mass.cpp's kCommon:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Before it in the constant: vulkan/version.glsl and the block, vulkan/blocks/cloud_mass_constants.glsl (generated from
// spec/blocks/cloud_mass_constants.toml by tools/ws_spec.py).

layout(std430, set = 0, binding = 1) buffer CloudMassTracers { vec4 g_tr[]; };  // x, z, age (under 0: none), life
layout(std430, set = 0, binding = 2) buffer CloudMassCount { uint g_cnt[]; };
