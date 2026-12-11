// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/storm.glsl: BF1943 NativeXRenderer storm.h's kGlsl:
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.


float storm_at(vec2 p, vec4 a, vec4 b) {
  if (b.z < 0.5) return 0.0;
  vec2 d = p - a.xy;
  float r = length(d);
  if (r >= a.w) return 0.0;
  if (b.z < 1.5) {  // D224: a thunderstorm (storm.h kStorm)
    float core = 1.0 - smoothstep(0.55 * a.w, a.w, r);
    float cells = 0.5 + 0.5 * cos(3.0 * atan(d.y, d.x) + 5.0 * r / a.w - b.y);
    return b.x * core * (0.8 + 0.2 * cells);
  }
  float wall = 1.25 * a.z;  // D226: as At()
  if (r < wall) return b.x * smoothstep(0.85 * a.z, wall, r);
  float shield = 1.0 - smoothstep(0.6 * a.w, a.w, r);
  float core = 1.0 - smoothstep(0.4 * a.w, 0.55 * a.w, r);
  float band = 0.5 + 0.5 * cos(2.0 * atan(d.y, d.x) - 5.5 * log(r / wall) - b.y);
  return b.x * shield * max(core, 0.75 + 0.25 * smoothstep(0.35, 0.8, band));
}
// D226: how much of the storm's cloud there is at p, for the clouds (0 to 1). A hurricane's own: no cloud in the eye
// but for its rim, the eyewall rising steeply (0.85 to 1.05 of the eye), the central dense overcast whole out to 0.38
// of the rain shield, then the two spiral bands with clearer gaps between them (a quarter of the cloud). Any other
// type: its strength.
float storm_look(vec2 p, vec4 a, vec4 b) {
  if (b.z < 1.5 || b.z > 2.5) return storm_at(p, a, b);
  vec2 d = p - a.xy;
  float r = length(d);
  if (r >= a.w) return 0.0;
  float wall = 1.25 * a.z;
  float rise = smoothstep(0.85 * a.z, 1.05 * a.z, r);
  float shield = 1.0 - smoothstep(0.55 * a.w, a.w, r);
  float core = 1.0 - smoothstep(0.38 * a.w, 0.52 * a.w, r);
  float band = 0.5 + 0.5 * cos(2.0 * atan(d.y, d.x + 1e-4) - 5.5 * log(max(r, wall) / wall) - b.y);
  float bands = mix(0.25, 1.0, smoothstep(0.45, 0.85, band));
  return b.x * rise * shield * max(core, bands);
}
// D226: 1 in a hurricane's eye, where the sky is clear (the cloud's cover taken away there); 0 elsewhere.
float storm_eye(vec2 p, vec4 a, vec4 b) {
  if (b.z < 1.5 || b.z > 2.5) return 0.0;
  return b.x * (1.0 - smoothstep(0.7 * a.z, 0.95 * a.z, length(p - a.xy)));
}
