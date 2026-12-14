// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// lib/particles/particles.glsl: the weather particles' maths, functions only (no bindings, no main). They read the
// ParticleConstants block's fields.

uint pt_hash(uint x) {  // a 32-bit integer hash (lowbias32)
  x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
  return x;
}
// A draw in [0, 1) from a running state.
float pt_rand(inout uint s) { s = pt_hash(s + 0x9e3779b9u); return float(s >> 8) * (1.0 / 16777216.0); }
float pt_range(inout uint s, vec2 r) { return mix(r.x, r.y, pt_rand(s)); }

float pt_noise(vec3 p) {  // value noise, 0 to 1
  vec3 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  uvec3 c = uvec3(ivec3(i) + ivec3(1 << 20));
  float n[8];
  for (int k = 0; k < 8; ++k) {
    uvec3 o = uvec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
    n[k] = float(pt_hash((c.x + o.x) ^ pt_hash((c.y + o.y) ^ pt_hash(c.z + o.z))) >> 8) * (1.0 / 16777216.0);
  }
  return mix(mix(mix(n[0], n[1], f.x), mix(n[2], n[3], f.x), f.y),
             mix(mix(n[4], n[5], f.x), mix(n[6], n[7], f.x), f.y), f.z);
}
vec3 pt_potential(vec3 p) {
  return vec3(pt_noise(p), pt_noise(p + vec3(31.4, 7.1, 13.7)), pt_noise(p + vec3(-11.9, 23.3, 5.3)));
}
// A divergence-free swirl, about unit size (the curl of a noise potential, central differences).
vec3 pt_curl(vec3 p) {
  const float e = 0.1;
  vec3 dx = (pt_potential(p + vec3(e, 0, 0)) - pt_potential(p - vec3(e, 0, 0))) / (2.0 * e);
  vec3 dy = (pt_potential(p + vec3(0, e, 0)) - pt_potential(p - vec3(0, e, 0))) / (2.0 * e);
  vec3 dz = (pt_potential(p + vec3(0, 0, e)) - pt_potential(p - vec3(0, 0, e))) / (2.0 * e);
  return vec3(dy.z - dz.y, dz.x - dx.z, dx.y - dy.x);
}

// A bolt's brightness over its life, 0 to 1 (a fit of the measured curve: up by 0.098, gone by 0.87).
float pt_bolt_curve(float t) {
  float k = clamp(t, 0.0, 1.0) * 82.0;
  if (k < 8.0) return 1.006 * smoothstep(0.0, 1.0, k / 8.0);
  return 1.006 * pow(1.0 - clamp((k - 8.0) / 63.0, 0.0, 1.0), 2.5);
}
float pt_fbm2(vec2 p) {  // 0 to 1
  return 0.5 * pt_noise(vec3(p, 0.0)) + 0.3 * pt_noise(vec3(p * 2.03, 3.1)) + 0.2 * pt_noise(vec3(p * 4.01, 7.7));
}

// The emitter a slot belongs to (-1 none).
int pt_emitter(uint slot) {
  int n = int(p_screen.w);
  for (int e = 0; e < n; ++e)
    if (slot >= e_slots[e].x && slot < e_slots[e].x + e_slots[e].y) return e;
  return -1;
}
// Whether this step spawns into the slot: the emitter's slots are a ring, this step's spawns the next ones round it.
bool pt_spawns(uint slot, int e) {
  uvec4 s = e_slots[e];
  uint local = slot - s.x;
  return (local + s.y - s.z) % s.y < s.w;
}
