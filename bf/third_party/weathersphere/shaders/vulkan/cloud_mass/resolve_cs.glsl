// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/cloud_mass/resolve_cs.glsl: BF1943 NativeXRenderer cloud_mass.cpp's kResolveCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 3) uniform sampler2D g_prev;
layout(set = 0, binding = 4, r16f) uniform writeonly image2D g_out;
void main() {
  int n = int(c_grid.x);
  ivec2 t = ivec2(gl_GlobalInvocationID.xy);
  if (t.x >= n || t.y >= n) return;
  // (Nine cells each way: about a hundred tracers a place, so their own scatter is a twentieth of the mass.)
  const float k[9] = float[9](1.0, 8.0, 28.0, 56.0, 70.0, 56.0, 28.0, 8.0, 1.0);
  float sum = 0.0;
  for (int dy = -4; dy <= 4; ++dy)
    for (int dx = -4; dx <= 4; ++dx) {
      ivec2 q = clamp(t + ivec2(dx, dy), ivec2(0), ivec2(n - 1));
      sum += float(g_cnt[uint(q.x) + uint(q.y) * uint(n)]) * k[dx + 4] * k[dy + 4];
    }
  sum /= 65536.0;
  float mass = clamp(sum / max(c_wind.w, 1.0) * 0.5, 0.0, 1.0);
  vec2 x = c_now.xy + (vec2(t) + 0.5) * c_now.z / float(n);
  vec2 uv = (x - c_last.xy) / c_now.z;
  bool known = c_last.z > 1.5 && all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
  float was = known ? textureLod(g_prev, uv, 0.0).r : mass;
  if (isnan(was)) was = mass;
  imageStore(g_out, t, vec4(mix(was, mass, c_last.w)));
}
