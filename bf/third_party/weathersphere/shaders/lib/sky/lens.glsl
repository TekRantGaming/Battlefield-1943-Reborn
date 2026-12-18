// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// lib/sky/lens.glsl: BF1943 NativeXRenderer sky.cpp's kLensPS (with vulkan/sky/lens_ps.head.glsl, vulkan/sky/lens_ps.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

vec3 Beads(vec2 q, float scale, float t, float amount, float span) {
  vec2 g = q * scale;
  vec2 id = floor(g), f = fract(g) - 0.5;
  vec2 rnd = vec2(h21(id), h21(id + 37.3));
  float pace = 0.05 + 0.09 * rnd.x;
#ifndef OLD_PRECIP_FALL
  pace = floor(pace * span + 0.5) / span;  // (D305: whole lives in the clock's span, `t` at its wrap: no jump then)
#endif
  float life = fract(t * pace + rnd.y * 10.0);
  float pick = h21(id + 5.1);
  float show = step(1.0 - amount * 0.07, pick) * view.z;  // few: "it's a bit too busy" (14 Nov 2026)
  float size = (0.1 + 0.22 * h21(id + 9.2)) * smoothstep(0.0, 0.08, life) * (1.0 - smoothstep(0.8, 1.0, life));
  vec2 d = f - (rnd - 0.5) * 0.5;
  // Not a perfect circle ("break up the perfect circles, making them more blob-like", 14 Nov 2026): each a little
  // longer one way, at its own angle, with an uneven edge.
  float turn = rnd.x * 6.2832, longer = 0.12 + 0.22 * rnd.y;
  vec2 across = vec2(cos(turn), sin(turn));
  vec2 e = d + across * dot(d, across) * longer * -1.0;
  float edge = length(e) + size * 0.3 * (vnoise(g * 4.5 + rnd * 9.0) - 0.5);
#ifndef OLD_LENS_BEAD_EDGE
  float m = size > 0.0 ? (1.0 - smoothstep(size * 0.55, size, edge)) * show : 0.0;
#else
  float m = smoothstep(size, size * 0.55, edge) * show;
#endif
  return vec3(-d / max(size, 1e-3) * m, m);
}
vec3 Runners(vec2 q, float t, float amount) {
  float cx = q.x * 16.0;
  float id = floor(cx), fx = fract(cx) - 0.5;
  float r1 = h21(vec2(id, 3.0)), r2 = h21(vec2(id, 7.0));
  float pick = h21(vec2(id, 11.0));
  // (D217: more of them the harder it rains, 0.2 to 0.45 of the columns.)
  float show = max(step(1.0 - amount * (0.2 + 0.25 * amount), pick) * view.z, step(1.0 - amount * 0.2 - rain.w * 0.3, pick) * view.w);
  float clock = t * (0.06 + 0.1 * r1) * (1.0 + 2.5 * rain.w) + r2;  // splashed water runs off fast
  float fits = 40.0;
#ifndef OLD_PRECIP_FALL
  // D305: on the runs' own clock (precip_c.w, Sky::Lens: the lens's, each step times the splash's pace as it was then);
  // a splash's pace times the whole hour's clock jumped every run when a splash came and when it dried. Each pace and
  // the fits in whole turns over the clock's hour: no jump at its wrap.
  clock = precip_c.w * (floor((0.06 + 0.1 * r1) * 3600.0 + 0.5) / 3600.0) + r2;
  fits = 37.699112;  // (12 pi: whole turns a run)
#endif
  // It runs in fits: quick, then nearly still.
  float y = fract(clock) + 0.015 * sin(clock * fits);
  // A streak of water, not a tadpole ("The running droplets look like tadpoles, not wet droplets streaking",
  // 14 Nov 2026: a round head on a thin wavy tail): the head small and longer than wide, the wet trail above it as
  // wide as the head and narrowing upward as it thins, nearly straight, with a few small beads left behind in it.
  float dx = fx - 0.045 * sin(q.y * 8.0 + r2 * 20.0) * (0.5 + 0.5 * r1);
  float dy = (q.y - y * 1.2 + 0.1) * 16.0;
  vec2 d = vec2(dx, dy * 0.42);
#ifndef OLD_LENS_RUN_EDGES
  float head = 1.0 - smoothstep(0.06, 0.13, length(d));
#else
  float head = smoothstep(0.13, 0.06, length(d));
#endif
  float up = clamp(-dy / 7.0, 0.0, 1.0);
  float width = mix(0.115, 0.035, up);  // ("make the streaks a bit wider and less dark")
  float above = step(dy, 0.0);
#ifndef OLD_LENS_RUN_EDGES
  float trail = (1.0 - smoothstep(width * 0.4, width, abs(dx))) * above * (1.0 - up) * (1.0 - up) * 0.6;
  float left = (1.0 - smoothstep(0.02, 0.05, length(vec2(dx, (fract(dy * 0.8 + r1) - 0.5) * 0.7)))) * step(dy, -0.6) * (1.0 - up) * 0.5;
#else
  float trail = smoothstep(width, width * 0.4, abs(dx)) * above * (1.0 - up) * (1.0 - up) * 0.6;
  float left = smoothstep(0.05, 0.02, length(vec2(dx, (fract(dy * 0.8 + r1) - 0.5) * 0.7))) * step(dy, -0.6) * (1.0 - up) * 0.5;
#endif
  return vec3(-d / 0.13 * head + vec2(-dx / width, 0.0) * trail, max(head, max(trail, left))) * show;
}
// D303: vnoise with its lattice repeating every `period` cells up and down (a whole number), for what slides on a clock.
float VNoiseWrapY(vec2 p, float period) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  float y0 = mod(i.y, period), y1 = mod(i.y + 1.0, period);
  return mix(mix(h21(vec2(i.x, y0)), h21(vec2(i.x + 1.0, y0)), f.x), mix(h21(vec2(i.x, y1)), h21(vec2(i.x + 1.0, y1)), f.x), f.y);
}
