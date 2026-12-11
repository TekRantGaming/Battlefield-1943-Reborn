// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/neighbours_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kNeighboursCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = g_pred[i].xyz;
  ivec3 c = cell_of(x);
  uint seen[27];
  uint nseen = 0u, cnt = 0u;
  int yr = is3d() ? 1 : 0;
  for (int dx = -1; dx <= 1; ++dx)
    for (int dy = -yr; dy <= yr; ++dy)
      for (int dz = -1; dz <= 1; ++dz) {
        uint key = key_of(c + ivec3(dx, dy, dz));
        bool again = false;
        for (uint s = 0u; s < nseen; ++s) again = again || seen[s] == key;
        if (again) continue;
        seen[nseen++] = key;
        uint s0 = g_starts[key], s1 = s0 + g_counts[key];
        for (uint k = s0; k < s1 && cnt < MAXN; ++k) {
          uint j = g_sorted[k];
          vec3 r = x - g_pred[j].xyz;
          if (dot(r, r) < f_kernel.y) g_nbr[i * MAXN + cnt++] = j;
        }
      }
  g_nbr_count[i] = cnt;
}
