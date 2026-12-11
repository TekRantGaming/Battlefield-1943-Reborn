// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/mark_cs.glsl: BF1943 NativeXRenderer ground_fog.cpp's kMarkCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(std140, set = 0, binding = 0) uniform GroundFogView {
  vec4 m_inv0, m_inv1, m_inv2;  // the world from clip x, y and w, rows
  vec4 m_eye;                   // xyz the camera; w the stored depth's numerator
  vec4 m_to_ndc;                // the view's 0 to 1 coordinate to NDC
  vec4 m_view;                  // xy the view's size in pixels; z pixels between the places looked at
  vec4 m_field;                 // xy the field's corner in the world (x, z); z its size
  vec4 m_scale, m_offset, m_uv; // the terrain: world = (grid.x, height, grid.y) * scale + offset; uv = grid * uv.xy + uv.zw
  vec4 m_terrain;               // x the heightmap's size, y how its texels are read (grass.cpp), z the sea's height
};
layout(set = 0, binding = 1) uniform sampler2D g_depth;
layout(set = 0, binding = 2) uniform sampler2DArray g_height;
layout(set = 0, binding = 3, r32ui) uniform uimage2D g_seen;
float Texel(ivec2 p) {
  int n = int(m_terrain.x);
  p = clamp(p, ivec2(0), ivec2(n - 1));
  float h = texelFetch(g_height, ivec3(p, 0), 0).r;
  if (m_terrain.y == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (m_terrain.y == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float Height(vec2 xz) {
  vec2 g = (xz - m_offset.xz) / m_scale.xz;
  vec2 t = (g * m_uv.xy + m_uv.zw) * m_terrain.x - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(Texel(i), Texel(i + ivec2(1, 0)), f.x);
  float b = mix(Texel(i + ivec2(0, 1)), Texel(i + ivec2(1, 1)), f.x);
  return max(mix(a, b, f.y) * m_scale.y + m_offset.y, m_terrain.z);
}
void main() {
  vec2 px = (vec2(gl_GlobalInvocationID.xy) + 0.5) * m_view.z;
  if (px.x >= m_view.x || px.y >= m_view.y) return;
  ivec2 q = clamp(ivec2(px), ivec2(0), ivec2(m_view.xy) - 1);
  float d = texelFetch(g_depth, q, 0).r;
  if (d <= 1e-6) return;
  vec2 ndc = px / m_view.xy * m_to_ndc.xy + m_to_ndc.zw;
  vec3 c = vec3(ndc, 1.0);
  vec3 ray = vec3(dot(m_inv0.xyz, c), dot(m_inv1.xyz, c), dot(m_inv2.xyz, c));
  float w = m_eye.w / d;
  if (w * length(ray) < 2.0) return;  // (not what is held in the hand)
  vec3 P = m_eye.xyz + ray * w;
  vec2 rel = (P.xz - m_field.xy) / m_field.z;
  if (any(lessThan(rel, vec2(0.0))) || any(greaterThanEqual(rel, vec2(1.0)))) return;
  float over = P.y - Height(P.xz);
  uint bit = over > 0.25 && over < 1.8 ? 1u : abs(over) <= 0.12 ? 2u : 0u;
  if (bit == 0u) return;
  imageAtomicOr(g_seen, ivec2(rel * vec2(imageSize(g_seen))), bit);
}
