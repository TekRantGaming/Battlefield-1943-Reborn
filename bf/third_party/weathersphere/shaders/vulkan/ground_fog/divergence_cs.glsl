// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/divergence_cs.glsl: BF1943 NativeXRenderer ground_fog.cpp's kDivergenceCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D g_motion;
layout(set = 0, binding = 2) uniform sampler2D g_solid;
layout(set = 0, binding = 3) uniform sampler2D g_pressure_last;
layout(set = 0, binding = 4, rgba16f) uniform writeonly image2D g_aux_out;
layout(set = 0, binding = 5, r32f) uniform writeonly image2D g_pressure_out;
vec2 motion(ivec2 p, ivec2 dims) {
  ivec2 c = clamp(p, ivec2(0), dims - 1);
  if (texelFetch(g_solid, clamp(c, ivec2(0), textureSize(g_solid, 0) - 1), 0).r > 0.5) return vec2(0.0);  // (what stands is still)
  return safe(texelFetch(g_motion, c, 0), vec4(0.0)).xy;
}
void main() {
  ivec2 dims = imageSize(g_aux_out);
  ivec2 t = ivec2(gl_GlobalInvocationID.xy);
  if (t.x >= dims.x || t.y >= dims.y) return;
  float h = g_now.z / float(dims.x);
  vec2 l = motion(t - ivec2(1, 0), dims), r = motion(t + ivec2(1, 0), dims);
  vec2 b = motion(t - ivec2(0, 1), dims), f = motion(t + ivec2(0, 1), dims);
  float div = (r.x - l.x + f.y - b.y) / (2.0 * h);
  float curl = (r.y - l.y - (f.x - b.x)) / (2.0 * h);
  float q = safe(texelFetch(g_motion, t, 0), vec4(0.0)).z;
  imageStore(g_aux_out, t, vec4(div - q, curl, 0.0, 0.0));
  vec2 x = g_now.xy + (vec2(t) + 0.5) * h;
  vec2 uv = (x - g_last.xy) / g_now.z;
  float p = edge_out(uv) ? 0.0 : textureLod(g_pressure_last, uv, 0.0).r;
  imageStore(g_pressure_out, t, vec4(isnan(p) || isinf(p) ? 0.0 : p * 0.95));
}
