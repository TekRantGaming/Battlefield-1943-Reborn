// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/wind_read.glsl: BF1943 NativeXRenderer sky.cpp's kWindRead (with vulkan/sky/wind_read.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

#ifndef GUST
#define GUST 0.5
#endif
// A value noise whose lattice repeats every 256 cells, so the gusts carried along it (wind_c, wrapped at 256) never jump.
float WindNoise(vec2 p) {
  vec2 i = floor(p);
  vec2 f = p - i;
  f = f * f * (3.0 - 2.0 * f);
  vec2 a = mod(i, 256.0), b = mod(i + 1.0, 256.0);
  return mix(mix(h21(a), h21(vec2(b.x, a.y)), f.x), mix(h21(vec2(a.x, b.y)), h21(b), f.x), f.y);
}
// The wind at a place of the world for the match's of 1: xy its way and how fast (world x and z; on open, level ground
// between gusts, the match's way, wind_b.xy, at 1), z how stirred the air is there (0 to 1: in a rise's lee). From the
// map (the ground's shelter, its rises, its slopes: kWindMapCS; past the map, open ground), the ground's part fading
// out from 30 to 150 m over the ground (the reference's terrain following fades likewise), and the gusts: two
// sizes of a noise carried down the wind at its speed (cells 120 and 45 m along it, 70 and 30 m across: gusts are
// longer than wide), stronger where the air is stirred, and there a smaller eddy turning the way about. wind_b.w 0: the
// match's wind alike everywhere, as before.
vec3 WindLocal(vec3 p) {
  vec2 xz = p.xz;
  vec2 way = wind_b.xy;
  vec3 m = vec3(way, 0.0);
  if (mod(wind_map.w, 2.0) > 0.5) {
    vec2 n = vec2(textureSize(windMapTex, 0));
    vec2 uv = (xz / max(wind_map.z, 1.0) - wind_map.xy) / max(n, vec2(1.0));
    vec2 e = min(uv, 1.0 - uv);
    float inside = smoothstep(0.0, 0.08, min(e.x, e.y));
    if (inside > 0.0) {
      vec4 t = textureLod(windMapTex, clamp(uv, 0.0, 1.0), 0.0);
      inside *= 1.0 - smoothstep(30.0, 150.0, p.y - t.w);
      if (abs(t.x) < 8.0 && abs(t.y) < 8.0 && abs(t.z) < 8.0 && abs(t.w) < 1e6) m = mix(m, t.xyz, inside);  // (and nothing not a number)
    }
  }
  vec2 q = vec2(dot(xz, way), dot(xz, vec2(-way.y, way.x)));  // along the wind and across it (m)
  float g = (WindNoise(vec2(q.x / 120.0 - wind_c.x, q.y / 70.0)) - 0.5) * 1.3 +
            (WindNoise(vec2(q.x / 45.0 - wind_c.y, q.y / 30.0 + 17.0)) - 0.5) * 0.7;
  float stir = clamp(m.z, 0.0, 1.0);
  float gust = max(1.0 + GUST * (1.0 + stir) * g, 0.15);
  float turn = stir * 2.8 * (WindNoise(vec2(q.x / 25.0 - wind_c.z, q.y / 25.0 + 41.0)) - 0.5);
  float c = cos(turn), s = sin(turn);
  vec2 v = vec2(c * m.x - s * m.y, s * m.x + c * m.y) * gust;
  return vec3(mix(way, v, clamp(wind_b.w, 0.0, 4.0)), stir);
}
