// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/advect_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kAdvectCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = g_pos[i].xyz, xs = g_pred[i].xyz;
  vec3 v = (xs - x) / max(dt(), 1e-6);
  float s = length(v);
  if (s > f_force3.w) v *= f_force3.w / s;
  g_vel[i] = vec4(v, 0.0);
  g_pos[i] = vec4(xs, 0.0);
}
