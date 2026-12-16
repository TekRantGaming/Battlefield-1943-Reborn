// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// lib/sky/fog.glsl: BF1943 NativeXRenderer sky.cpp's kFogPS (with vulkan/sky/fog_ps.head.glsl, vulkan/sky/fog_ps.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

float ign(vec2 px) { return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715)))); }
// D298: the storm's own rain at a place of the world (x, z), as the rain at the eye was before (Sky::Fill: from 55% of
// the weather there, heavy at 95%): its rain shield, its eye and its bands as storm.h's WeatherAt has them.
float RainOfStorm(vec2 xz) {
  return smoothstep(0.55, 0.95, max(rain_map_b.x, storm_at(xz, storm_a, storm_b)));
}
// D298: the rain map at a place of the world (x, z): r how hard it rains there, g how wet the ground is; `inside` 1 in
// the map, to 0 over its outer tenth (nothing read beyond it).
vec2 RainMapAt(vec2 xz, out float inside) {
  vec2 n = vec2(textureSize(rainMapTex, 0));
  vec2 uv = (xz / max(rain_map.z, 1.0) - rain_map.xy) / max(n, vec2(1.0));
  vec2 e = min(uv, 1.0 - uv);
  inside = smoothstep(0.0, 0.1, min(e.x, e.y));
  return inside > 0.0 ? clamp(textureLod(rainMapTex, clamp(uv, 0.0, 1.0), 0.0).rg, 0.0, 1.0) : vec2(0.0);
}
// D281: the air's own light over what is far, each colour by how strongly the air scatters it (the physical sky's
// numbers at the sea: its molecules scatter blue nearly six times as much as red, its haze all alike). `h`: how much
// of the horizon's light the air between has gathered, as the world's haze works it out (one number, kept for the
// green); the blue gathers sooner and the red later, so the middle distance stands in a blue veil before it pales
// into the horizon, as hills do. The more haze in the air (the fog's setting, the weather), the less of a difference.
// By day and with the physical sky only; what shows of the scene behind is by `h` as before.
// NXR_SKY_DEFINES=OLD_AERIAL: one number for all three.
vec3 AirLight(float h) {
#ifdef OLD_AERIAL
  return vec3(h);
#else
  if (phys.x < 0.5 || h <= 0.0) return vec3(h);
  vec3 e = ps_extinction(vec3(1.0, 1.0, 0.0));
  vec3 by_colour = 1.0 - pow(vec3(max(1.0 - h, 1e-4)), e / e.g);
  return mix(by_colour, vec3(h), sun_color.w);
#endif
}
// The haze's optical depth: a density a at the sea thinning by exp(-h / H), from the height h0 along dy for L metres.
float haze_depth(float a, float H, float h0, float dy, float L) {
  float x = dy / H * L;
#ifndef OLD_HAZE_DEPTH
  // Join the exponents before a steep descent can overflow exp(-x). Keep the density below sea level.
  float b = -max(h0, 0.0) / H;
  if (abs(x) < 1e-3) return a * exp(b) * L;
  return a * ((exp(b) - exp(min(b - x, 88.72))) / x) * L;
#else
  float f = abs(x) < 1e-3 ? 1.0 : (1.0 - exp(-x)) / x;
  return a * exp(-max(h0, 0.0) / H) * L * f;
#endif
}
