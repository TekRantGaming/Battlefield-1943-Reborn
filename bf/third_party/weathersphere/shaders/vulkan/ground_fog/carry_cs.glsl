// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/carry_cs.glsl: BF1943 NativeXRenderer ground_fog.cpp's kCarryCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D g_solid_in;
layout(set = 0, binding = 2, r16f) uniform writeonly image2D g_solid_out;
layout(set = 0, binding = 3, r32ui) uniform uimage2D g_seen;
void main() {
  ivec2 dims = imageSize(g_solid_out);
  ivec2 t = ivec2(gl_GlobalInvocationID.xy);
  if (t.x >= dims.x || t.y >= dims.y) return;
  vec2 x = g_now.xy + (vec2(t) + 0.5) * g_now.z / float(dims.x);
  vec2 uv = (x - g_last.xy) / g_now.z;
  float was = any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) ? 0.0 : textureLod(g_solid_in, uv, 0.0).r;
  if (isnan(was)) was = 0.0;
  uint seen = imageLoad(g_seen, t).r;
  float now = (seen & 1u) != 0u ? 1.0 : (seen & 2u) != 0u ? was * 0.6 : was * exp(-g_now.w / 45.0);
  // The rooms of the level's buildings stand, seen or not (D267, third step): the air goes round a house.
  if (room_inside(x) > -0.4) now = 1.0;
  imageStore(g_solid_out, t, vec4(now));
  imageStore(g_seen, t, uvec4(0u));
}
