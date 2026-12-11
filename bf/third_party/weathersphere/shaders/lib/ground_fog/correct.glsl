// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/ground_fog/correct.glsl: BF1943 NativeXRenderer ground_fog.cpp's kCorrectCS (with vulkan/ground_fog/correct_cs.head.glsl, vulkan/ground_fog/correct_cs.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

float TerrainTexel(ivec2 p) {
  int n = int(g_terrain.x);
  p = clamp(p, ivec2(0), ivec2(n - 1));
  float h = texelFetch(g_height, ivec3(p, 0), 0).r;
  if (g_terrain.y == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (g_terrain.y == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float TerrainHeight(vec2 xz) {
  vec2 g = (xz - g_toffset.xz) / g_tscale.xz;
  vec2 t = (g * g_tuv.xy + g_tuv.zw) * g_terrain.x - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(TerrainTexel(i), TerrainTexel(i + ivec2(1, 0)), f.x);
  float b = mix(TerrainTexel(i + ivec2(0, 1)), TerrainTexel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * g_tscale.y + g_toffset.y;
}
vec4 vel_last(vec2 w) {
  vec2 uv = (w - g_last.xy) / g_now.z;
  return edge_out(uv) ? rest_motion() : safe(textureLod(g_vel, uv, 0.0), rest_motion());
}
vec4 fog_last(vec2 w) {
  vec2 uv = (w - g_last.xy) / g_now.z;
  return edge_out(uv) ? rest_offsets() : safe(textureLod(g_fog, uv, 0.0), rest_offsets());
}
vec4 amount_last(vec2 w) {
  vec2 uv = (w - g_last.xy) / g_now.z;
  return edge_out(uv) ? kRestAmount : safe(textureLod(g_amount, uv, 0.0), kRestAmount);
}
float curl_last(vec2 w) {
  vec2 uv = (w - g_last.xy) / g_now.z;
  return edge_out(uv) ? 0.0 : safe(textureLod(g_aux, uv, 0.0), vec4(0.0)).y;
}
