// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/terrain_read.glsl: BF1943 NativeXRenderer sky.cpp's kTerrainRead:
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.


float TerrainTexel(ivec2 p) {
  float n = terr.x;
  vec2 uv = (vec2(clamp(p, ivec2(0), ivec2(int(n) - 1))) + 0.5) / n;
  float h = textureLod(heightTex, vec3(uv, 0.0), 0.0).r;
  if (terr.y == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (terr.y == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float TerrainHeight(vec2 xz) {
  vec2 g = (xz - terr_offset.xz) / terr_scale.xz;
  vec2 t = (g * terr_uv.xy + terr_uv.zw) * terr.x - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(TerrainTexel(i), TerrainTexel(i + ivec2(1, 0)), f.x);
  float b = mix(TerrainTexel(i + ivec2(0, 1)), TerrainTexel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * terr_scale.y + terr_offset.y;
}
// D267: the same, from one gather of the four texels (the ground fog's march reads it at each of its steps).
float TerrainDecode(float h) {
  if (terr.y == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (terr.y == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float TerrainHeightGather(vec2 xz) {
  vec2 g = (xz - terr_offset.xz) / terr_scale.xz;
  vec2 t = (g * terr_uv.xy + terr_uv.zw) * terr.x - 0.5;
  vec2 i = floor(t);
  vec2 f = t - i;
  // (At the corner the four texels share: gather's x (0, 1), y (1, 1), z (1, 0), w (0, 0).)
  vec4 h = textureGather(heightTex, vec3((clamp(i, vec2(0.0), vec2(terr.x - 2.0)) + 1.0) / terr.x, 0.0), 0);
  float a = mix(TerrainDecode(h.w), TerrainDecode(h.z), f.x);
  float b = mix(TerrainDecode(h.x), TerrainDecode(h.y), f.x);
  return mix(a, b, f.y) * terr_scale.y + terr_offset.y;
}
