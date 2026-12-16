// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/resolve_ps.glsl: BF1943 NativeXRenderer sky.cpp's kResolvePS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).


layout(set = 0, binding = 2) uniform sampler2D cloudTex;
layout(set = 0, binding = 3) uniform sampler2D historyTex;
layout(set = 0, binding = 4) uniform sampler2D whereTex;
layout(set = 0, binding = 5) uniform sampler2D whereHistoryTex;
//@ext sky.resolve_ps.0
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
#ifndef OLD_CLOUD_HISTORY
  // D651: An empty pixel at a moving edge follows the nearest cloud beside it.
  const float min_w = 1e-4;
  vec4 nearest_w = now_w;
#else
  vec3 c = vec3(dot(last0.xyz, rd), dot(last1.xyz, rd), dot(last2.xyz, rd));
  if (c.z <= 1e-4) return;
  vec2 uv = (c.xy / c.z - last_to_ndc.zw) / last_to_ndc.xy;
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return;
  vec4 then = textureLod(historyTex, uv, 0.0);
  vec4 then_w = textureLod(whereHistoryTex, uv, 0.0);
#endif
  // Kept within what this frame shows around the pixel: clouds that moved or changed do not leave a trail.
  vec4 lo = now, hi = now, lo_w = now_w, hi_w = now_w;
  for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x) {
//@ext sky.resolve_ps.3 begin
      vec2 at = v_uv + vec2(float(x), float(y)) * px;
      vec4 s = textureLod(cloudTex, at, 0.0), sw = textureLod(whereTex, at, 0.0);
//@ext end
#ifndef OLD_CLOUD_HISTORY
      if (now_w.z <= min_w && sw.z > min_w &&
          (nearest_w.z <= min_w || sw.x * nearest_w.z < nearest_w.x * sw.z)) nearest_w = sw;
#endif
      lo = min(lo, s), hi = max(hi, s);
      lo_w = min(lo_w, sw), hi_w = max(hi_w, sw);
    }
#ifndef OLD_CLOUD_HISTORY
  bool found = nearest_w.z > min_w;
  float km = found ? nearest_w.x / nearest_w.z : 0.0;
  bool moved = found && cloud_move.w > 0.5;
  vec3 last_ray = moved ? rd * (1000.0 * km) + cloud_move.xyz : rd;
  vec3 c = vec3(dot(last0.xyz, last_ray), dot(last1.xyz, last_ray), dot(last2.xyz, last_ray));
  if (c.z <= 1e-4) return;
  vec2 uv = (c.xy / c.z - last_to_ndc.zw) / last_to_ndc.xy;
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return;
  vec4 then = textureLod(historyTex, uv, 0.0);
  vec4 then_w = textureLod(whereHistoryTex, uv, 0.0);
  float reject = 0.0;
  if (found && then_w.z > min_w) {
    // D651: the cloud in the history may be another, nearer or farther. That matters only as far as it would have been
    // looked up elsewhere: how many pixels apart the two distances put it (none with the eye still, so a ragged edge,
    // whose distance jumps from frame to frame, keeps its history and does not grain).
    float last_km = moved ? length(last_ray) * 0.001 : km;
    if (moved) {
      vec3 r2 = rd * (1000.0 * max(then_w.x / then_w.z + km - last_km, 0.0)) + cloud_move.xyz;
      vec3 c2 = vec3(dot(last0.xyz, r2), dot(last1.xyz, r2), dot(last2.xyz, r2));
      reject = c2.z > 1e-4 ? smoothstep(1.0, 4.0, length(((c2.xy / c2.z - last_to_ndc.zw) / last_to_ndc.xy - uv) / px)) : 1.0;
    }
    // D651: Store distances from this eye, still weighted by the cloud amount.
    then_w.xw = max(vec2(0.0), then_w.xw + (km - last_km) * then_w.z);
    float weight = clamp(then_w.z, lo_w.z, hi_w.z);
    then_w *= weight / then_w.z;
  } else {
    then_w = vec4(0.0);
  }
  then = clamp(then, lo, hi);
#else
  then = clamp(then, lo, hi);
  then_w = clamp(then_w, lo_w, hi_w);
#endif
  // (The faster the eye moves through the layer, the more of this frame: the frames before were seen from elsewhere.)
  float take = misc.w > 0.0 ? misc.w : 0.1;
#ifndef OLD_CLOUD_HISTORY
  take = max(take, 0.6 * reject);  // (0.6: the most the blend takes of this frame in fast flight, as before)
#endif
//@ext sky.resolve_ps.5
  out_color = mix(then, now, take);
  out_where = mix(then_w, now_w, take);
}
