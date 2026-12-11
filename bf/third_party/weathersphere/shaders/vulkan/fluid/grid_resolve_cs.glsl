// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/grid_resolve_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kGridResolveCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uvec2 dims = f_cloud_dims.zw;
  uint c = gl_GlobalInvocationID.x;
  if (c >= dims.x * dims.y) return;
  float w = float(g_gsum[c * 3u]) / 1024.0;
  vec2 v = vec2(float(g_gsum[c * 3u + 1u]), float(g_gsum[c * 3u + 2u])) / 64.0;
  g_gvel[c] = w > 0.05 ? v / w * smoothstep(0.05, 0.3, w) : vec2(0.0);
  g_gsum[c * 3u] = 0, g_gsum[c * 3u + 1u] = 0, g_gsum[c * 3u + 2u] = 0;
}
