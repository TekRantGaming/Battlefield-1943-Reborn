// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/head.glsl: BF1943 NativeXRenderer ground_fog.cpp's kHead:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(std140, set = 0, binding = 0) uniform GroundFogConstants {
  vec4 g_now, g_last, g_wind, g_counts;
  vec4 g_noise0, g_noise1, g_noise2, g_tune;
  vec4 g_flow;
  vec4 g_push[96];
  vec4 g_rooms[32];
  vec4 g_tscale, g_toffset, g_tuv, g_terrain;
};
bool edge_out(vec2 uv) { return any(lessThan(uv, vec2(0.002))) || any(greaterThan(uv, vec2(0.998))); }
vec4 safe(vec4 s, vec4 rest) { return any(isnan(s)) || any(isinf(s)) ? rest : s; }
bool off_field(ivec2 p, ivec2 dims) { return any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, dims)); }
// Beyond the field (D267, third step): the air is the wind; the billows' layers carried by it alone since each began;
// all of the fog, still, in no room.
vec4 rest_motion() { return vec4(g_wind.xy, 0.0, 0.0); }
vec4 rest_offsets() { return vec4(-g_wind.xy * g_flow.z, -g_wind.xy * g_flow.w); }
const vec4 kRestAmount = vec4(1.0, 0.0, 0.0, 0.0);
// How far inside the nearest room's footprint a place is (metres; under 0 outside it).
float room_inside(vec2 x) {
  float best = -1e9;
  int n = int(g_noise2.y + 0.5);
  for (int i = 0; i < n; ++i) {
    vec4 a = g_rooms[2 * i], b = g_rooms[2 * i + 1];
    vec2 r = x - a.xy;
    vec2 l = vec2(dot(r, a.zw), dot(r, vec2(-a.w, a.z)));
    best = max(best, -max(abs(l.x) - b.z, abs(l.y) - b.w));
  }
  return best;
}
