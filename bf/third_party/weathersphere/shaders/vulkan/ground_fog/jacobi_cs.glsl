// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/jacobi_cs.glsl: BF1943 NativeXRenderer ground_fog.cpp's kJacobiCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D g_p;
layout(set = 0, binding = 2) uniform sampler2D g_aux;
layout(set = 0, binding = 3) uniform sampler2D g_solid;
layout(set = 0, binding = 4, r32f) uniform writeonly image2D g_p_out;
float pressure(ivec2 p, ivec2 dims, float pc) {
  if (off_field(p, dims)) return 0.0;
  if (texelFetch(g_solid, clamp(p, ivec2(0), textureSize(g_solid, 0) - 1), 0).r > 0.5) return pc;
  return texelFetch(g_p, p, 0).r;
}
void main() {
  ivec2 dims = imageSize(g_p_out);
  ivec2 t = ivec2(gl_GlobalInvocationID.xy);
  if (t.x >= dims.x || t.y >= dims.y) return;
  float h = g_now.z / float(dims.x);
  float pc = texelFetch(g_p, t, 0).r;
  float b = texelFetch(g_aux, t, 0).x;
  float p = (pressure(t - ivec2(1, 0), dims, pc) + pressure(t + ivec2(1, 0), dims, pc) +
             pressure(t - ivec2(0, 1), dims, pc) + pressure(t + ivec2(0, 1), dims, pc) - h * h * b) * 0.25;
  imageStore(g_p_out, t, vec4(isnan(p) || isinf(p) ? 0.0 : p));
}
