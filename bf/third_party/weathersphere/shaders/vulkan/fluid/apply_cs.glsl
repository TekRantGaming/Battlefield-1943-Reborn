// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/apply_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kApplyCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 d = g_delta[i].xyz;
  float l = length(d), most = f_kernel.x * 0.25;  // (at most a quarter of h an iteration: run fluid4's first step threw
  if (l > most) d *= most / l;                     // particles at 650 m/s from a slightly packed start)
  g_pred[i] = vec4(keep_in(g_pred[i].xyz + d), 0.0);
}
