// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/cloud_shadow_read.glsl: BF1943 NativeXRenderer sky.cpp's kCloudShadowRead (with vulkan/sky/cloud_shadow_read.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

// D289: what of the direct light the clouds' shadow map lets through to a place `q` (the layer's units; `l2` the
// light's way, its height no less than 0.12, as the map was drawn), and how far inside the map that is (0 to 1, the
// last 4% fading). The map is the soft one (Sky::SoftenCloudShadow: a Gaussian of one texel, 62 m of the layer, and
// its mips): the further the cloud's base is from the place along the light, the softer the edge (a mip of the
// width the edge should have: SHADOW_EDGE_SPREAD of the distance, about 1.7 degrees; the sun's disc alone gives half
// a degree, a cloud's own ragged edge and the light it scatters forward the rest). With the eye's cloud at 450 m
// and the sun at 50 degrees, an edge's sigma is about 19 m of the world (10 to 90% over about 50 m); at a low sun
// up to four times that. NXR_SKY_DEFINES=OLD_SHADOW_EDGE: the map as drawn, sharp (the light of its texel's depth).
#ifndef SHADOW_EDGE_SPREAD
#define SHADOW_EDGE_SPREAD 0.03
#endif
float CloudShadowThrough(vec3 q, vec3 l2, out float in_map) {
  vec2 suv = ((q + l2 * ((cloud.z + cloud.w + 400.0 - q.y) / l2.y)).xz - shadow_map.xy) / shadow_map.z + 0.5;
  vec2 e2 = min(suv, 1.0 - suv);
  in_map = smoothstep(0.0, 0.04, min(e2.x, e2.y));
#ifdef OLD_SHADOW_EDGE
  return exp(-textureLod(cloudShadowTex, suv, 0.0).b * 0.012 * l2.y);
#else
  float texel = shadow_map.z / float(max(textureSize(cloudShadowTex, 0).x, 1));
  float sigma = SHADOW_EDGE_SPREAD * max(cloud.z - q.y, 0.0) / l2.y / max(texel, 1e-3);  // (in texels)
  return clamp(textureLod(cloudShadowTex, suv, clamp(log2(max(sigma, 1.0)), 0.0, 4.0)).r, 0.0, 1.0);
#endif
}
