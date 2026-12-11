// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sun_rays/constants.glsl: BF1943 NativeXRenderer sun_rays.cpp's kConstants:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Before it in the constant: vulkan/version.glsl and the block, vulkan/blocks/sun_rays_constants.glsl (generated from
// spec/blocks/sun_rays_constants.toml by tools/ws_spec.py).

// The nearer of the two depths (0.1 / metres, 0 the sky) at a place in the view (0 to 1).
float DepthAt(sampler2D depthTex, sampler2D worldTex, vec2 v) {
  float d = textureLod(depthTex, v * depth_uv.xy, 0.0).r;
  if (color_uv.z > 0.5) d = max(d, textureLod(worldTex, v * depth_uv.zw, 0.0).r);
  return d;
}
