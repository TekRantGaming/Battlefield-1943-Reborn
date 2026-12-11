// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/ground_fog/predict.glsl: BF1943 NativeXRenderer ground_fog.cpp's kPredictCS (with vulkan/ground_fog/predict_cs.head.glsl, vulkan/ground_fog/predict_cs.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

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
float solid_at(vec2 w) { return textureLod(g_solid, (w - g_now.xy) / g_now.z, 0.0).r; }
// The curl noise (Bridson et al. 2007): a stream function of two octaves, 38 m and 13.7 m, drifting with the wind and
// changing with time, brought to nothing where something stands (the eddies go along it, not through).
float stream(vec2 w) {
  float r = 1.0 - clamp(solid_at(w) * 1.5, 0.0, 1.0);
  return r * (g_noise0.w * gnoise(vec3(w / 38.0 + g_noise0.xy, g_noise0.z)) +
              g_noise1.w * gnoise(vec3(w / 13.7 + g_noise1.xy, g_noise1.z)));
}
vec2 curl_noise(vec2 w) {
  const float e = 0.6;
  float dz = stream(w + vec2(0.0, e)) - stream(w - vec2(0.0, e));
  float dx = stream(w + vec2(e, 0.0)) - stream(w - vec2(e, 0.0));
  return vec2(dz, -dx) / (2.0 * e);
}
