// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/cloud_mass/move.glsl: BF1943 NativeXRenderer cloud_mass.cpp's kMoveCS (with vulkan/cloud_mass/move_cs.head.glsl, vulkan/cloud_mass/move_cs.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

uint mixed(uint s) {
  s = s * 747796405u + 2891336453u;
  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
  return (w >> 22u) ^ w;
}
float rnd(inout uint s) {
  s = mixed(s);
  return float(s) / 4294967296.0;
}
