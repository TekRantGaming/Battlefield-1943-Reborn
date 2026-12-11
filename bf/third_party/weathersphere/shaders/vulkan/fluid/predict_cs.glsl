// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/predict_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kPredictCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = g_pos[i].xyz, v = g_vel[i].xyz;
  vec2 d = x.xz - f_force1.xz;
  float r = length(d);
  // The updraft: up and out of the layer, back at the source radius at a hashed bearing, at rest.
  if (f_force3.x > 0.0 && r < f_force3.x) {
    uint n = i * 747796405u + uint(f_force3.z) * 2891336453u;
    n = ((n >> ((n >> 28u) + 4u)) ^ n) * 277803737u;
    float a = float((n >> 22u) ^ n) / 4294967295.0 * 6.2831853;
    vec3 back = vec3(f_force1.x + cos(a) * f_force3.y, x.y, f_force1.z + sin(a) * f_force3.y);
    back = keep_in(back);
    g_pos[i] = vec4(back, 0.0);
    g_pred[i] = vec4(back, 0.0);
    g_vel[i] = vec4(0.0);
    return;
  }
  vec3 a = f_force0.xyz;
  vec2 dir = r > 1e-3 ? d / r : vec2(0.0);
  float near = 1.0 - smoothstep(f_force2.x * 0.8, f_force2.x * 1.25, r);
  a.xz += -dir * f_force1.w * near;                       // toward the low
  a.xz += vec2(-dir.y, dir.x) * f_force0.w * near;        // round it
  a.xz += f_force2.y * vec2(v.z, -v.x);                   // Coriolis: the moving air turned to its right
  v += a * dt();
  v *= max(1.0 - f_flow.w * dt(), 0.0);
  if (!is3d()) v.y = 0.0;
  g_vel[i] = vec4(v, 0.0);
  g_pred[i] = vec4(keep_in(x + v * dt()), 0.0);
}
