// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/fog_terrain.glsl: BF1943 NativeXRenderer sky.cpp's kFogTerrain:
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.


// How much of the clouds' mass is over a place of the world (a half at rest; outside its grid, at rest).
float MassAt(vec2 xz) {
  vec2 muv = (xz - mass_w.xy) * mass_w.z;
  vec2 medge = min(muv, 1.0 - muv);
  return mix(0.5, clamp(textureLod(cloudMassTex, muv, 0.0).r, 0.0, 1.0), smoothstep(0.0, 0.06, min(medge.x, medge.y)));
}
