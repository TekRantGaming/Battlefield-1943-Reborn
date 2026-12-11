// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/curl_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kCurlCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 xi = g_pos[i].xyz, vi = g_vel[i].xyz;
  float volume = f_solve.w * f_solve.y;
  vec3 curl = vec3(0.0), smoothing = vec3(0.0);
  uint n = g_nbr_count[i];
  for (uint k = 0u; k < n; ++k) {
    uint j = g_nbr[i * MAXN + k];
    vec3 r = xi - g_pos[j].xyz, vj = g_vel[j].xyz;
    curl += cross(vi - vj, spiky_grad(r)) * volume;
    smoothing += (vj - vi) * poly6(dot(r, r)) * volume;
  }
  g_omega[i] = vec4(curl, length(curl));
  g_dv[i] = vec4(smoothing * f_flow.y, 0.0);
}
