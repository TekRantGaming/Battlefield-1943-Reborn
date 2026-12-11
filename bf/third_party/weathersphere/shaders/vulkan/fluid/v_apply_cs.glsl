// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/v_apply_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kVApplyCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 change = g_dv[i].xyz;
  vec3 eta = g_eta[i].xyz;
  float el = length(eta);
  if (el >= 1e-12) change += cross(eta / el, g_omega[i].xyz) * (f_flow.x * dt());
  vec3 v = g_vel[i].xyz + change;
  if (!is3d()) v.y = 0.0;
  g_vel[i] = vec4(v, 0.0);
}
