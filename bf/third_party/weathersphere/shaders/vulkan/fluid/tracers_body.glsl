// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/tracers_body.glsl: BF1943 NativeXRenderer fluid.cpp's kTracersBody:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint s = gl_GlobalInvocationID.x, cap = uint(f_counts.y);
  if (s >= cap) return;
  uint emit = uint(f_force2.w), base = uint(f_splat_min.w), emitters = max(f_splat_dims.w, 1u);
  uint rel = (s + cap - base) % cap;
  if (rel < emit && f_pattern1.w > 0.5) {
    // Up to eight tries at random in the disc, each kept with its chance there; none kept: no tracer this time.
    for (uint k = 0u; k < 8u; ++k) {
      uint seed = s * 9781u + base * 6271u + k * 1013u;
      float a = hash11(seed) * 6.2831853, rr = f_pattern1.z * sqrt(hash11(seed + 1u));
      vec2 q = vec2(cos(a), sin(a)) * rr;
      if (hash11(seed + 2u) < emit_chance(q)) {
        g_tpos[s] = vec4(keep_in(vec3(f_force1.x + q.x, f_domain_min.y, f_force1.z + q.y)), 0.0);
        g_tvel[s] = vec4(0.0);
        return;
      }
    }
    g_tpos[s] = vec4(0.0, 0.0, 0.0, -1.0);
    return;
  }
  if (rel < emit && f_splat_dims.w > 0u) {
    vec4 e = f_emit[rel % emitters];
    float a = hash11(s * 7u + base * 13u) * 6.2831853, rr = e.w * sqrt(hash11(s * 11u + base * 3u + 1u));
    vec3 p = e.xyz + vec3(cos(a) * rr, 0.0, sin(a) * rr);
    if (is3d()) p.y += (hash11(s * 5u + base + 2u) - 0.5) * e.w;
    g_tpos[s] = vec4(keep_in(p), 0.0);
    g_tvel[s] = vec4(0.0);
    return;
  }
  vec4 tp = g_tpos[s];
  if (tp.w < 0.0) return;
  float age = tp.w + dt();
  vec3 p = tp.xyz;
  if (age > f_flow.z) {
    g_tpos[s].w = -1.0;
    return;
  }
  ivec3 c = cell_of(p);
  int yr = is3d() ? 1 : 0;
  vec3 vsum = vec3(0.0);
  float wsum = 0.0;
  uint seen[27];
  uint nseen = 0u;
  for (int dx = -1; dx <= 1; ++dx)
    for (int dy = -yr; dy <= yr; ++dy)
      for (int dz = -1; dz <= 1; ++dz) {
        uint key = key_of(c + ivec3(dx, dy, dz));
        bool again = false;
        for (uint q = 0u; q < nseen; ++q) again = again || seen[q] == key;
        if (again) continue;
        seen[nseen++] = key;
        uint s0 = g_starts[key], s1 = s0 + g_counts[key];
        for (uint k = s0; k < s1; ++k) {
          uint j = g_sorted[k];
          vec3 r = p - g_pos[j].xyz;
          float w = poly6(dot(r, r));
          vsum += g_vel[j].xyz * w;
          wsum += w;
        }
      }
  vec3 v = wsum > 1e-20 ? vsum / wsum : vec3(0.0);
  if (!is3d()) v.y = 0.0;
  g_tpos[s] = vec4(keep_in(p + v * dt()), age);
  g_tvel[s] = vec4(v, 0.0);
}
