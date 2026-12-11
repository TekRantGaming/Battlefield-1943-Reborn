// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/glow.glsl: BF1943 NativeXRenderer sky.cpp's kGlowPS (with vulkan/sky/glow_ps.head.glsl, vulkan/sky/glow_ps.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

#ifndef GLOW_CLAMP
#define GLOW_CLAMP 48.0
#endif
float GlowLuma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec3 GlowRead(vec2 uv, bool first) {
  vec2 half_t = 0.5 * glow_c.zw;
  vec3 c = textureLod(glowSrcTex, clamp(uv, half_t, max(glow_b.zw - half_t, half_t)), 0.0).rgb;
  if (any(isnan(c)) || any(isinf(c))) return vec3(0.0);
  c = max(c, vec3(0.0));
  if (first) {
    float l = GlowLuma(c), most = GLOW_CLAMP * max(view.z, 1e-3);
    if (l > most) c *= most / l;
  }
  return c;
}
vec3 GlowBox(vec3 a, vec3 b, vec3 c, vec3 d, bool first, float w, inout float sum) {
  vec3 m = (a + b + c + d) * 0.25;
  float k = first ? 1.0 / (1.0 + GlowLuma(m) / max(view.z, 1e-3)) : 1.0;
  sum += k * w;
  return m * (k * w);
}
vec3 GlowLower(vec2 uv) {
  vec3 c = textureLod(glowLowerTex, clamp(uv, vec2(0.0), vec2(1.0)), 0.0).rgb;
  return any(isnan(c)) || any(isinf(c)) ? vec3(0.0) : max(c, vec3(0.0));
}
