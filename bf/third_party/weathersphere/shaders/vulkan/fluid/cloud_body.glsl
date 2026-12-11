// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/cloud_body.glsl: BF1943 NativeXRenderer fluid.cpp's kCloudBody (with vulkan/fluid/cloud_body.head.glsl, lib/fluid/cloud.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).

void main() {
  uvec2 dims = f_cloud_dims.xy;
  uint idx = gl_GlobalInvocationID.x;
  if (idx >= dims.x * dims.y) return;
  uvec2 t = uvec2(idx % dims.x, idx / dims.x);
  vec2 size = f_domain_max.xz - f_domain_min.xz;
  vec2 x = f_domain_min.xz + (vec2(t) + 0.5) / vec2(dims) * size;
  float speed = f_cloud0.x, step_dt = dt() * speed;
  vec2 back = x - grid_velocity(x - grid_velocity(x) * step_dt * 0.5) * step_dt;
  vec2 buv = (back - f_domain_min.xz) / size;
  bool reset = f_cloud2.w > 0.5;
  vec4 d = texture(g_cloud_in, buv) + vec4(back - x, back - x);
  if (reset || f_cloud0.y > 0.5 || any(isnan(d.xy))) d.xy = vec2(0.0);
  if (reset || f_cloud0.z > 0.5 || any(isnan(d.zw))) d.zw = vec2(0.0);
  imageStore(g_cloud_out, ivec2(t), clamp(d, vec4(-1e5), vec4(1e5)));
  vec2 rel = x - f_force1.xz;
  // The weather map where the air has carried it from, the two phases blended.
  vec2 sky = f_cloud1.xy + x * f_cloud1.z + f_cloud3.xy;
  vec2 pa = sky + d.xy * f_cloud1.z, pb = sky + d.zw * f_cloud1.z;
  vec2 wm = mix(textureLod(g_weather, pa * f_cloud1.w, 0.0).rg, textureLod(g_weather, pb * f_cloud1.w, 0.0).rg, f_cloud2.x);
  // D234: the storm's cloud is the sky's own clouds, gathered and carried (the user, 23 Nov 2026: "be like PBF so the
  // hurricane can be built from those clouds actually swirling and forming together"). Its r is no longer drawn toward
  // the radar's pattern: it is a cloud amount carried by the air (with no phases: it lasts), that grows out of the
  // clouds the sky has where the air brought them from (their columns as the march sees them: the shape noise at the
  // layer's foot, cut by the cover), keeps a while once grown and is carried on round, so its trails are wound by the
  // storm's turning into bands (the spiral is the flow's, not a picture); gathered where the air converges, cleared
  // in the eye as it opens. The radar's pattern (and the scattered cells before the storm organises) only says how
  // readily the clouds grow where they are.
  float m = texture(g_conv_in, buv).r;
  if (isnan(m) || reset) m = 0.0;
  {
    float hx = size.x / float(f_cloud_dims.z);
    float div = (grid_velocity(x + vec2(hx, 0.0)).x - grid_velocity(x - vec2(hx, 0.0)).x +
                 grid_velocity(x + vec2(0.0, hx)).y - grid_velocity(x - vec2(0.0, hx)).y) / (2.0 * hx);
    m *= clamp(exp(-div * step_dt), 0.9, 1.1);
  }
  float strength = f_cloud2.y;
  float r = length(rel) / max(f_pattern1.z, 1.0);   // in rain shields
  float eye = f_pattern2.z / max(f_pattern1.z, 1.0), eye_open = f_pattern2.w;
  // (The shape as the march reads it a third of the way up the layer, the forming clock's drift with it.)
  vec3 sy = vec3(0.0, 2000.0 + f_cloud3.w * 40.0, f_cloud3.w * 18.0);
  vec4 s = mix(textureLod(g_shape, (vec3(pa.x, 0.0, pa.y) + sy) / 9000.0, 0.0),
               textureLod(g_shape, (vec3(pb.x, 0.0, pb.y) + sy) / 9000.0, 0.0), f_cloud2.x);
  float wfbm = s.g * 0.625 + s.b * 0.25 + s.a * 0.125;
  float fs = clamp((s.r - (wfbm - 1.0)) / max(2.0 - wfbm, 1e-3), 0.0, 1.0);
  float cover = clamp(f_cloud3.z * (0.6 + wm.r * 0.8), 0.05, 1.0);
  float seed = clamp((fs - (1.0 - cover)) / cover, 0.0, 1.0);
//@ext fluid.cloud_body.1 begin
  // The eye's wall, where the inflow piles up and rises: a bell round 1.45 times the eye's radius, 0.14 of a rain
  // shield wide, falling off alike inward and outward. GLSL leaves pow(x, y) undefined for x < 0 (NaN or anything),
  // and the distance from the wall is negative everywhere inside it (the eye and the wall's inner side), so it goes in
  // as its size, abs(): the square of a size is the square of the distance, the bell's shape on both sides. (Clamped
  // at 0 instead, every place inside the wall would read as on it, and the inflow would heap up across the whole eye.)
  float wall = exp(-pow(abs(r - eye * 1.45) / 0.14, 2.0));
//@ext end
  float reach = 1.0 - smoothstep(0.55, 1.0, r);           // the rain shield
  float ready = f_pattern1.w > 0.5 ? mix(1.0, 0.45 + 1.1 * emit_chance(rel), 0.5) : 1.0;
  float target = strength * reach * clamp(smoothstep(mix(0.08, 0.0, wall), mix(0.55, 0.2, wall), seed) * ready, 0.0, 1.0);
  float rate = f_cloud2.z * (1.0 + 2.0 * wall);
  // Grows quickly toward what the clouds here make of it; once grown it is let go more slowly (half a minute), so it
  // is carried on round as a trail.
  m += (target - m) * (1.0 - exp(-(target > m ? rate : 1.0 / 30.0) * dt()));
  m *= 1.0 - (1.0 - exp(-0.6 * dt())) * eye_open * (1.0 - smoothstep(eye * 0.75, eye * 1.05, r));
  imageStore(g_conv_out, ivec2(t), vec4(clamp(m, 0.0, 1.0), wm, 1.0));
}
