// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/delta_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kDeltaCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = g_pred[i].xyz;
  float li = g_lambda[i];
  vec3 sum = vec3(0.0);
  uint n = g_nbr_count[i];
  for (uint k = 0u; k < n; ++k) {
    uint j = g_nbr[i * MAXN + k];
    sum += spiky_grad(x - g_pred[j].xyz) * ((li + g_lambda[j]) * f_solve.w);
  }
  g_delta[i] = vec4(sum * f_solve.y, 0.0);
}
