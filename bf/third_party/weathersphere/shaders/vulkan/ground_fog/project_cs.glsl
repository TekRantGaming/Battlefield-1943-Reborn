// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/project_cs.glsl: BF1943 NativeXRenderer ground_fog.cpp's kProjectCS (with vulkan/ground_fog/project_cs.head.glsl, lib/ground_fog/project.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

void main() {
  ivec2 dims = imageSize(g_motion);
  ivec2 t = ivec2(gl_GlobalInvocationID.xy);
  if (t.x >= dims.x || t.y >= dims.y) return;
  float h = g_now.z / float(dims.x);
  vec4 m = safe(imageLoad(g_motion, t), vec4(0.0));
  if (solid(t, dims)) {
    imageStore(g_motion, t, vec4(0.0, 0.0, m.z, 0.0));
    return;
  }
  float pc = texelFetch(g_p, t, 0).r;
  vec2 grad = vec2(pressure(t + ivec2(1, 0), dims, pc) - pressure(t - ivec2(1, 0), dims, pc),
                   pressure(t + ivec2(0, 1), dims, pc) - pressure(t - ivec2(0, 1), dims, pc)) / (2.0 * h);
  vec2 v = m.xy - grad;
  if (solid(t - ivec2(1, 0), dims)) v.x = max(v.x, 0.0);
  if (solid(t + ivec2(1, 0), dims)) v.x = min(v.x, 0.0);
  if (solid(t - ivec2(0, 1), dims)) v.y = max(v.y, 0.0);
  if (solid(t + ivec2(0, 1), dims)) v.y = min(v.y, 0.0);
  imageStore(g_motion, t, safe(vec4(v, m.z, 0.0), vec4(0.0)));
}
