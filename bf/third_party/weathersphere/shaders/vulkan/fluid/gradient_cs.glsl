// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/gradient_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kGradientCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 xi = g_pos[i].xyz;
  float oi = g_omega[i].w, volume = f_solve.w * f_solve.y;
  vec3 eta = vec3(0.0);
  uint n = g_nbr_count[i];
  for (uint k = 0u; k < n; ++k) {
    uint j = g_nbr[i * MAXN + k];
    eta += spiky_grad(xi - g_pos[j].xyz) * ((g_omega[j].w - oi) * volume);
  }
  g_eta[i] = vec4(eta, 0.0);
}
