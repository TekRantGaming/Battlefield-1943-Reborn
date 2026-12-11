// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/resolve_ps.glsl: BF1943 NativeXRenderer sky.cpp's kResolvePS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).


layout(set = 0, binding = 2) uniform sampler2D cloudTex;
layout(set = 0, binding = 3) uniform sampler2D historyTex;
layout(set = 0, binding = 4) uniform sampler2D whereTex;
layout(set = 0, binding = 5) uniform sampler2D whereHistoryTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec4 out_where;
void main() {
  vec4 now = textureLod(cloudTex, v_uv, 0.0);
  vec4 now_w = textureLod(whereTex, v_uv, 0.0);
  vec2 px = 1.0 / vec2(textureSize(cloudTex, 0));
//@ext sky.resolve_ps.1
  out_color = now;
  out_where = now_w;
  if (misc.y < 0.5) return;
  vec3 rd = Ray(v_uv);
  vec3 c = vec3(dot(last0.xyz, rd), dot(last1.xyz, rd), dot(last2.xyz, rd));
  if (c.z <= 1e-4) return;
  vec2 uv = (c.xy / c.z - last_to_ndc.zw) / last_to_ndc.xy;
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return;
  vec4 then = textureLod(historyTex, uv, 0.0);
  vec4 then_w = textureLod(whereHistoryTex, uv, 0.0);
  // Kept within what this frame shows around the pixel: clouds that moved or changed do not leave a trail.
  vec4 lo = now, hi = now, lo_w = now_w, hi_w = now_w;
  for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x) {
//@ext sky.resolve_ps.3 begin
      vec2 at = v_uv + vec2(float(x), float(y)) * px;
      vec4 s = textureLod(cloudTex, at, 0.0), sw = textureLod(whereTex, at, 0.0);
//@ext end
      lo = min(lo, s), hi = max(hi, s);
      lo_w = min(lo_w, sw), hi_w = max(hi_w, sw);
    }
  then = clamp(then, lo, hi);
  then_w = clamp(then_w, lo_w, hi_w);
  // (The faster the eye moves through the layer, the more of this frame: the frames before were seen from elsewhere.)
  float take = misc.w > 0.0 ? misc.w : 0.1;
  out_color = mix(then, now, take);
  out_where = mix(then_w, now_w, take);
}
