// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/common.glsl: BF1943 NativeXRenderer fluid.cpp's kCommon:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(std140, set = 0, binding = 0) uniform FluidConstants {
  vec4 f_domain_min, f_domain_max, f_kernel, f_solve, f_counts, f_flow, f_force0, f_force1, f_force2, f_force3,
       f_pattern0, f_pattern1, f_pattern2, f_splat_min, f_splat_size, f_cloud0, f_cloud1, f_cloud2, f_cloud3;
  uvec4 f_splat_dims;
  uvec4 f_cloud_dims;
  vec4 f_emit[16];
};
layout(std430, set = 0, binding = 1) buffer FluidPos { vec4 g_pos[]; };
layout(std430, set = 0, binding = 2) buffer FluidPred { vec4 g_pred[]; };
layout(std430, set = 0, binding = 3) buffer FluidVel { vec4 g_vel[]; };
layout(std430, set = 0, binding = 4) buffer FluidLambda { float g_lambda[]; };
layout(std430, set = 0, binding = 5) buffer FluidDelta { vec4 g_delta[]; };
layout(std430, set = 0, binding = 6) buffer FluidOmega { vec4 g_omega[]; };
layout(std430, set = 0, binding = 7) buffer FluidEta { vec4 g_eta[]; };
layout(std430, set = 0, binding = 8) buffer FluidDv { vec4 g_dv[]; };
layout(std430, set = 0, binding = 9) buffer FluidKey { uint g_key[]; };
layout(std430, set = 0, binding = 10) buffer FluidCounts { uint g_counts[]; };
layout(std430, set = 0, binding = 11) buffer FluidStarts { uint g_starts[]; };
layout(std430, set = 0, binding = 12) buffer FluidCursor { uint g_cursor[]; };
layout(std430, set = 0, binding = 13) buffer FluidSorted { uint g_sorted[]; };
layout(std430, set = 0, binding = 14) buffer FluidNbr { uint g_nbr[]; };
layout(std430, set = 0, binding = 15) buffer FluidNbrCount { uint g_nbr_count[]; };
layout(std430, set = 0, binding = 16) buffer FluidTPos { vec4 g_tpos[]; };
layout(std430, set = 0, binding = 17) buffer FluidTVel { vec4 g_tvel[]; };
layout(std430, set = 0, binding = 18) buffer FluidAccum { uint g_accum[]; };
layout(std430, set = 0, binding = 21) buffer FluidGridSum { int g_gsum[]; };
layout(std430, set = 0, binding = 22) buffer FluidGridVel { vec2 g_gvel[]; };

const uint MAXN = 64u;
uint particle_count() { return uint(f_counts.x); }
bool is3d() { return f_domain_min.w > 2.5; }
float dt() { return f_domain_max.w; }
float poly6(float r2) {
  float d = max(f_kernel.y - r2, 0.0);
  return d * d * d * f_kernel.z;
}
vec3 spiky_grad(vec3 r) {
  float l = length(r);
  float t = max(f_kernel.x - l, 0.0);
  return (l > 1e-6 ? r / l : vec3(0.0)) * (-f_kernel.w * t * t);
}
ivec3 cell_of(vec3 p) { return ivec3(floor((p - f_domain_min.xyz) / f_counts.w)); }
uint key_of(ivec3 c) {
  uint h = (uint(c.x) * 73856093u) ^ (uint(c.y) * 19349663u) ^ (uint(c.z) * 83492791u);
  return h & (uint(f_counts.z) - 1u);
}
vec3 keep_in(vec3 p) {
  p = clamp(p, f_domain_min.xyz, f_domain_max.xyz);
  if (!is3d()) p.y = f_domain_min.y;
  return p;
}
