// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/lambda_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kLambdaCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = g_pred[i].xyz;
  float m = f_solve.w, rho = 0.0, gsq = 0.0;
  vec3 gsum = vec3(0.0);
  uint n = g_nbr_count[i];
  for (uint k = 0u; k < n; ++k) {
    uint j = g_nbr[i * MAXN + k];
    vec3 r = x - g_pred[j].xyz;
    rho += m * poly6(dot(r, r));
    vec3 g = spiky_grad(r) * m;
    gsum += g;
    gsq += dot(g, g);
  }
  float c = rho * f_solve.y - 1.0;
  if (c <= 0.0) {
    g_lambda[i] = 0.0;
    return;
  }
  float norm = (dot(gsum, gsum) + gsq) * f_solve.y * f_solve.y;
  g_lambda[i] = -c / max(norm + f_solve.z, 1e-20);
}
