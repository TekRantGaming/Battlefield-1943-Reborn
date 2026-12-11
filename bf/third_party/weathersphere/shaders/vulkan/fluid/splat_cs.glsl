// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/splat_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kSplatCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint s = gl_GlobalInvocationID.x;
  if (s >= uint(f_counts.y)) return;
  vec4 tp = g_tpos[s];
  if (tp.w < 0.0) return;
  float life = f_flow.z;
  float w0 = f_force2.z * smoothstep(0.0, 2.0, tp.w) * (1.0 - smoothstep(life * 0.7, life, tp.w));
  uvec3 dims = f_splat_dims.xyz;
  vec3 g = (tp.xyz - f_splat_min.xyz) / f_splat_size.xyz * vec3(dims) - 0.5;
  if (dims.y == 1u) g.y = 0.0;
  ivec3 b = ivec3(floor(g));
  vec3 f = g - vec3(b);
  for (int k = 0; k < 8; ++k) {
    ivec3 o = ivec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
    if (dims.y == 1u && o.y == 1) continue;
    ivec3 q = b + o;
    if (any(lessThan(q, ivec3(0))) || any(greaterThanEqual(q, ivec3(dims)))) continue;
    vec3 t = mix(1.0 - f, f, vec3(o));
    float w = w0 * t.x * (dims.y == 1u ? 1.0 : t.y) * t.z;
    atomicAdd(g_accum[uint(q.x) + uint(q.y) * dims.x + uint(q.z) * dims.x * dims.y], uint(w * 256.0 + 0.5));
  }
}
