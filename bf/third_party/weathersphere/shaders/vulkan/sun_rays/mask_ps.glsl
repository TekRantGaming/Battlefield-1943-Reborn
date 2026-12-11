// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sun_rays/mask_ps.glsl: BF1943 NativeXRenderer sun_rays.cpp's kMaskPS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D colorTex;
layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2D worldTex;
layout(location = 0) out vec4 out_color;
void main() {
  const vec2 v = gl_FragCoord.xy / view.zw;
  // The four pixels of the view under this texel: how many of them are sky (thin things, a palm's fronds, a wire,
  // then hide a share of it instead of flickering between all and none).
  const vec2 q = 0.5 / view.xy;
  float sky = 0.0;
  for (int i = 0; i < 4; ++i) {
    const vec2 o = vec2((i & 1) == 0 ? -q.x : q.x, (i & 2) == 0 ? -q.y : q.y);
    sky += DepthAt(depthTex, worldTex, v + o) < 2e-5 ? 0.25 : 0.0;
  }
  // The sky's own light, in the scene's own units (the view is drawn in floating point before the game's exposure:
  // the rays are then as bright as the sky they come from, whatever the hour). The sun's disc is far brighter than
  // the sky round it: no texel counts for more than mask.x times the sky's blue part, so the disc leads without
  // leaving sparks.
  vec3 c = max(textureLod(colorTex, v * color_uv.xy, 0.0).rgb, vec3(0.0));
  const float luma = dot(c, vec3(0.299, 0.587, 0.114));
  c *= min(1.0, mask.x * max(c.b, 1e-4) / max(luma, 1e-4));
  const vec2 d = (v - sun.xy) * vec2(sun.w, 1.0);
  const float glow = 1.0 / (1.0 + dot(d, d) / (mask.z * mask.z));
  // D284 (the user, 30 Nov 2026: "Fix the light shafts, either with the screen-space sun rays, or doing it
  // volumetric"): under broken cloud every texel of sky near the sun gave its light alike, the blue between the
  // clouds as the sun's own in a gap, and the smear of all of it was one white glow over the clouds with faint
  // streaks in it (run cl_z_b). The light now counts by how near it comes to the sun's disc's own brightness: the
  // plain sky a quarter of what it gave, a cloud's lit rim more, the disc and the glare round it in a gap all of it:
  // the gaps throw shafts and the clouds between them stay clouds.
  float source = 1.0;
  if (flare.y > 0.0) source = 0.25 + 0.75 * smoothstep(0.07, 0.3, luma / flare.y);
  out_color = vec4(c * (sky * glow * source), 1.0);
}
