// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/scan_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kScanCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 256) in;
shared uint s_sum[256];
void main() {
  uint t = gl_LocalInvocationID.x;
  uint n = uint(f_counts.z), per = (n + 255u) / 256u, b = t * per;
  uint sum = 0u;
  for (uint k = 0u; k < per; ++k)
    if (b + k < n) sum += g_counts[b + k];
  s_sum[t] = sum;
  barrier();
  for (uint off = 1u; off < 256u; off <<= 1u) {
    uint add = t >= off ? s_sum[t - off] : 0u;
    barrier();
    s_sum[t] += add;
    barrier();
  }
  uint run = s_sum[t] - sum;
  for (uint k = 0u; k < per; ++k) {
    uint idx = b + k;
    if (idx < n) {
      g_starts[idx] = run;
      g_cursor[idx] = run;
      run += g_counts[idx];
    }
  }
}
