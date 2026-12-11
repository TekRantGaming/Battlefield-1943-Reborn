// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/fluid/cloud.glsl: BF1943 NativeXRenderer fluid.cpp's kCloudBody (with vulkan/fluid/cloud_body.head.glsl, vulkan/fluid/cloud_body.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

vec2 grid_velocity(vec2 x) {
  uvec2 dims = f_cloud_dims.zw;
  vec2 g = (x - f_domain_min.xz) / (f_domain_max.xz - f_domain_min.xz) * vec2(dims) - 0.5;
  g = clamp(g, vec2(0.0), vec2(dims) - 1.001);
  ivec2 b = ivec2(floor(g));
  vec2 f = g - vec2(b);
  uint i = uint(b.x) + uint(b.y) * dims.x;
  return mix(mix(g_gvel[i], g_gvel[i + 1u], f.x), mix(g_gvel[i + dims.x], g_gvel[i + dims.x + 1u], f.x), f.y);
}
