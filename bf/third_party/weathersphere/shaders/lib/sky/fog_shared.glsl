// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/fog_shared.glsl: BF1943 NativeXRenderer sky.cpp's kFogShared (with vulkan/sky/fog_shared.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

// D304: the height of the top of what stands over the world's point p along the way the rain or the snow falls (the
// blocker map's texel there; -1e9 where nothing does), and true; false where the map does not reach p (or is not read).
bool BlockTop(vec3 p, out float top) {
  top = -1e9;
#ifndef OLD_PRECIP_COVER
  if (mod(block_a.w, 2.0) < 0.5) return false;
  float n = block_b.w;
  vec2 m = vec2(p.x + block_a.x * (p.y - block_a.z), p.z + block_a.y * (p.y - block_a.z));
  vec2 t = (m - block_b.xy) / max(block_b.z, 1e-4) + 0.5 * n;
  if (any(isnan(t)) || any(isinf(t)) || isnan(p.y) || t.x < 1.0 || t.y < 1.0 || t.x >= n - 1.0 || t.y >= n - 1.0 ||
      p.y < block_c.x || p.y > block_c.x + block_c.y)
    return false;
  float z = texelFetch(blockTex, clamp(ivec2(t), ivec2(0), ivec2(int(n) - 1)), 0).r;
  if (z > 0.0) top = block_c.x + z * block_c.y;
  return true;
#else
  return false;
#endif
}
// 1 where the world's point p is under cover: D304: where the blocker map reaches p, something stands over it along
// the rain's way (40 cm higher at the least); past it, in the first cascade of the game's shadow map that holds it,
// something stands between it and the light (40 cm nearer at the least).
float Covered(vec3 p) {
  float top;
  if (BlockTop(p, top)) return top > p.y + 0.4 ? 1.0 : 0.0;
  if (rain.y < 0.5) return 0.0;
  for (int i = 0; i < 3; ++i) {
    vec4 rx = cover_m[i * 3], ry = cover_m[i * 3 + 1], rz = cover_m[i * 3 + 2];
    vec2 at = vec2(dot(rx.xyz, p) + rx.w, dot(ry.xyz, p) + ry.w);
    if (abs(at.x) < 0.48 && abs(at.y) < 0.48) {
      float stored = textureLod(coverTex, vec3(at + 0.5, float(i)), 0.0).r;
      return dot(rz.xyz, p) + rz.w > stored + 0.4 * length(rz.xyz) ? 1.0 : 0.0;
    }
  }
  return 0.0;
}
// The unnormalised ray of a pixel: the world's point at the view distance w along it is the eye + w * ray.
vec3 ViewRay(vec2 px) {
  vec2 ndc = px / view.xy * to_ndc.xy + to_ndc.zw;
  vec3 c = vec3(ndc, 1.0);
  return vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c));
}
