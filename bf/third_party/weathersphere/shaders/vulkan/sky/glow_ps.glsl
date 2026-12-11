// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/glow_ps.glsl: BF1943 NativeXRenderer sky.cpp's kGlowPS (with vulkan/sky/glow_ps.head.glsl, lib/sky/glow.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

void main() {
  vec2 uv = gl_FragCoord.xy / max(glow_c.xy, vec2(1.0));  // over the view, 0 to 1
  if (glow_b.x < 1.5) {
    bool first = glow_b.x < 0.5;
    vec2 s = uv * glow_b.zw, t = glow_c.zw;
    vec3 A = GlowRead(s + t * vec2(-2.0, -2.0), first), B = GlowRead(s + t * vec2(0.0, -2.0), first), C = GlowRead(s + t * vec2(2.0, -2.0), first);
    vec3 D = GlowRead(s + t * vec2(-1.0, -1.0), first), E = GlowRead(s + t * vec2(1.0, -1.0), first);
    vec3 F = GlowRead(s + t * vec2(-2.0, 0.0), first), G = GlowRead(s, first), H = GlowRead(s + t * vec2(2.0, 0.0), first);
    vec3 I = GlowRead(s + t * vec2(-1.0, 1.0), first), J = GlowRead(s + t * vec2(1.0, 1.0), first);
    vec3 K = GlowRead(s + t * vec2(-2.0, 2.0), first), L = GlowRead(s + t * vec2(0.0, 2.0), first), M = GlowRead(s + t * vec2(2.0, 2.0), first);
    float sum = 0.0;
    vec3 c = GlowBox(D, E, I, J, first, 0.5, sum) + GlowBox(A, B, F, G, first, 0.125, sum) + GlowBox(B, C, G, H, first, 0.125, sum) +
             GlowBox(F, G, K, L, first, 0.125, sum) + GlowBox(G, H, L, M, first, 0.125, sum);
    out_color = vec4(c / max(sum, 1e-6), 1.0);
  } else {
    vec2 t = 1.0 / vec2(max(textureSize(glowLowerTex, 0), ivec2(1)));
    vec3 tent = GlowLower(uv) * 4.0 +
                (GlowLower(uv + vec2(-t.x, 0.0)) + GlowLower(uv + vec2(t.x, 0.0)) + GlowLower(uv + vec2(0.0, -t.y)) + GlowLower(uv + vec2(0.0, t.y))) * 2.0 +
                (GlowLower(uv - t) + GlowLower(uv + t) + GlowLower(uv + vec2(-t.x, t.y)) + GlowLower(uv + vec2(t.x, -t.y)));
    vec3 here = textureLod(glowSrcTex, clamp(uv, vec2(0.0), vec2(1.0)), 0.0).rgb;
    if (any(isnan(here)) || any(isinf(here))) here = vec3(0.0);
    out_color = vec4(mix(tent / 16.0, max(here, vec3(0.0)), clamp(glow_b.y, 0.0, 1.0)), 1.0);
  }
}
