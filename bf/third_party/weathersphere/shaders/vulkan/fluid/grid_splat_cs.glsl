// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/grid_splat_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kGridSplatCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = g_pos[i].xyz, v = g_vel[i].xyz;
  uvec2 dims = f_cloud_dims.zw;
  vec2 g = (x.xz - f_domain_min.xz) / (f_domain_max.xz - f_domain_min.xz) * vec2(dims) - 0.5;
  ivec2 b = ivec2(floor(g));
  vec2 fr = g - vec2(b);
  for (int dz = -1; dz <= 2; ++dz)
    for (int dx = -1; dx <= 2; ++dx) {
      ivec2 q = b + ivec2(dx, dz);
      if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, ivec2(dims)))) continue;
      vec2 t = max(1.0 - abs(vec2(dx, dz) - fr) / 1.5, 0.0);
      float w = t.x * t.y;
      if (w <= 0.0) continue;
      uint c = (uint(q.x) + uint(q.y) * dims.x) * 3u;
      atomicAdd(g_gsum[c], int(w * 1024.0 + 0.5));
      atomicAdd(g_gsum[c + 1u], int(round(w * v.x * 64.0)));
      atomicAdd(g_gsum[c + 2u], int(round(w * v.z * 64.0)));
    }
}
