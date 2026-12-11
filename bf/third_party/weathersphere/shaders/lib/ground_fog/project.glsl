// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/ground_fog/project.glsl: BF1943 NativeXRenderer ground_fog.cpp's kProjectCS (with vulkan/ground_fog/project_cs.head.glsl, vulkan/ground_fog/project_cs.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

bool solid(ivec2 p, ivec2 dims) {
  return !off_field(p, dims) && texelFetch(g_solid, clamp(p, ivec2(0), textureSize(g_solid, 0) - 1), 0).r > 0.5;
}
float pressure(ivec2 p, ivec2 dims, float pc) {
  if (off_field(p, dims)) return 0.0;
  if (solid(p, dims)) return pc;
  return texelFetch(g_p, p, 0).r;
}
