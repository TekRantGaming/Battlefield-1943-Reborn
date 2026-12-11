// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/fluid/pattern.glsl: BF1943 NativeXRenderer fluid.cpp's kPatternGLSL (with vulkan/fluid/pattern.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

float hash11(uint n) {
  n = (n << 13u) ^ n;
  n = n * (n * n * 15731u + 789221u) + 1376312589u;
  return float(n & 0x7fffffffu) / float(0x7fffffff);
}
float hash21(vec2 p) {
  p = fract(p * vec2(123.34, 456.21));
  p += dot(p, p + 45.32);
  return fract(p.x * p.y);
}
float vnoise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(hash21(i), hash21(i + vec2(1, 0)), f.x), mix(hash21(i + vec2(0, 1)), hash21(i + vec2(1, 1)), f.x), f.y);
}
// D229: the chance a new tracer is kept at q (relative to the centre): scattered convective cells blended by the
// organisation into the pattern, turned and zoomed; nothing past the disc's edge.
float emit_chance(vec2 q) {
  float radius = f_pattern1.z;
  vec2 u = q / radius;
  float len = length(u);
  float edge = 1.0 - smoothstep(0.85, 1.0, len);
  float c = cos(f_pattern0.w), sn = sin(f_pattern0.w);
  vec2 up = len > 1e-5 ? u / len * pow(len, f_pattern2.y) : vec2(0.0);  // (D229: the radius to the pattern's power)
  vec2 ur = vec2(c * up.x - sn * up.y, sn * up.x + c * up.y);
  vec2 tuv = vec2(0.5 + ur.x * 0.5 * f_pattern1.x, 0.5 - ur.y * 0.5 * f_pattern1.x);  // (row 0 the north, +z)
  float pat = mix(texture(g_pattern, vec3(tuv, f_pattern0.x)).r, texture(g_pattern, vec3(tuv, f_pattern0.y)).r,
                  f_pattern0.z);
  vec2 drift = vec2(f_pattern2.x * 0.013, -f_pattern2.x * 0.009);
  float cells = smoothstep(0.55, 0.85, vnoise(u * 5.0 + drift) * 0.65 + vnoise(u * 13.0 - drift * 1.7) * 0.35);
  cells *= 1.0 - smoothstep(0.55, 1.0, length(u));
  return mix(cells, pat, f_pattern1.y) * edge;
}
