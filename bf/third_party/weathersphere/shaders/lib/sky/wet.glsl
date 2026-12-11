// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/wet.glsl: BF1943 NativeXRenderer sky.cpp's kWetPS (with vulkan/sky/wet_ps.head.glsl, vulkan/sky/wet_ps.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

// As the lens's drops ("Let's make it look similar to the lens droplets", then "make them look more wet reflective
// and a bit 3D", 14 Nov 2026): xy the place within the drop (-1 to 1 across it), z how much of a drop is here, w the
// shadow it casts beside itself.
vec4 Bead(vec2 px, float cell, float count, float key) {
  // (D217: the drops seeded by `key`, the cell's size at 1024 texels, not by its size here: a vehicle's colour and its
  // normal map, copied at other sizes, get their drops in the same places.)
  vec2 g = px / cell;
  vec2 id = floor(g), f = fract(g) - 0.5;
  vec2 rnd = vec2(h21(id + key), h21(id + 37.3 + key));
  // (Half as many as at first: "it's a bit too much there too. Probably about 50% less droplets", 14 Nov 2026. D217:
  // plenty again, "rain-drop sized, and plenty", 19 Nov 2026: 0.45 of the cells on the weapon, 0.6 on a vehicle.)
  float on = step(1.0 - count * (rain.x > 0.5 ? 0.6 : 0.45), h21(id + 5.1 + key));
  float size = (0.12 + 0.22 * h21(id + 9.2)) * (0.6 + 0.4 * count);
  vec2 d = f - (rnd - 0.5) * 0.5;
  // A blob, not a circle (as the lens's): a little longer one way, with an uneven edge.
  float turn = rnd.x * 6.2832;
  vec2 across = vec2(cos(turn), sin(turn));
  vec2 e = d - across * dot(d, across) * (0.12 + 0.22 * rnd.y);
  float edge = length(e) + size * 0.28 * (vnoise(g * 4.5 + rnd * 9.0) - 0.5);
  float m = smoothstep(size, size * 0.62, edge) * on;
  float shadow = smoothstep(size * 1.2, size * 0.7, length(d - vec2(0.22, 0.22) * size)) * on * (1.0 - m);
  return vec4(d / max(size, 1e-3), m, shadow);
}
// Water running down ("We can have streaks on the weapon and hands too", 14 Nov 2026): in columns of the texture, a
// small drop that creeps along it with a thin wet trail behind. xy the place within its head, z the head, w the trail.
// (Along the texture, which is not down on every part of the model: the texture does not say which way is down.)
vec4 Run(vec2 px, float cell, float count, float t) {
  float cx = px.x / cell;
  float id = floor(cx), fx = fract(cx) - 0.5;
  float r1 = h21(vec2(id, 3.0)), r2 = h21(vec2(id, 7.0));
  // (as many runs as at first, asked back on 14 Nov 2026; D217: "more frequent droplet runs", in 0.6 of the columns)
  // (the wetter and the harder it rains, the more: to 85% of the columns)
  float on = step(1.0 - min(count * 0.85 * (0.5 + 0.5 * rain.y), 0.85), h21(vec2(id, 11.0)));
  float pace = 0.012 + 0.02 * r1;
#ifndef OLD_PRECIP_FALL
  pace = floor(pace * 3600.0 + 0.5) / 3600.0;  // (D305: whole runs in the clock's hour: no jump at its wrap)
#endif
  float clock = t * pace + r2;
  float y = fract(clock);
  float dx = fx - 0.06 * sin(px.y / cell * 0.9 + r2 * 20.0);
  float dy = (px.y / view.y - y) * view.y / cell;
  vec2 d = vec2(dx, dy * 0.5);
  float head = smoothstep(0.16, 0.08, length(d)) * on;
  float up = clamp(-dy / 6.0, 0.0, 1.0);
  float width = mix(0.11, 0.03, up);
  float trail = smoothstep(width, width * 0.4, abs(dx)) * step(dy, 0.0) * (1.0 - up) * (1.0 - up) * on;
  return vec4(d / 0.16, head, trail * (1.0 - head));
}
