// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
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

// ---- D477: D217's beads and runs at the world's sizes and the world's down ----
// (The owner: "Maybe we should just stick with the previous weapon wetness, and instead just improve it following our
// current to-do list; scaled per weapon to keep consistency, runs by gravity, more frequent and faster runs in heavier
// rain or storm.") The same Bead and Run, the same glass look, laid in metres on the texture: the bake (D470's meshA)
// gives each texel its place on the mesh, so a texel's metres along the texture's x and y are known, and a bead's cell
// is a size in centimetres on every part and model (the scope and the receiver alike). The runs go down the world's way
// down as it crosses the texture there.
struct WetMetric {
  bool ok;       // the bake covers this texel and its neighbours
  vec2 m;        // metres a texel along the texture's x and y
  vec2 down;     // the world's down across the texture (unit, in the metric frame; 0 where the face looks up or down)
};
WetMetric WetMetricAt(vec2 px) {
  WetMetric w;
  w.ok = false, w.m = vec2(0.0), w.down = vec2(0.0);
  if (misc.y < 0.5) return w;
  vec4 a0 = textureLod(meshA, px / view.xy, 0.0);
  vec4 ax = textureLod(meshA, (px + vec2(2.0, 0.0)) / view.xy, 0.0);
  vec4 ay = textureLod(meshA, (px + vec2(0.0, 2.0)) / view.xy, 0.0);
  if (a0.w < 0.5 || ax.w < 0.5 || ay.w < 0.5) return w;
  vec3 dx = (ax.xyz / ax.w - a0.xyz / a0.w) * 0.5, dy = (ay.xyz / ay.w - a0.xyz / a0.w) * 0.5;
  w.m = vec2(length(dx), length(dy));
  // (Not across a seam: a texel's neighbour two texels off more than 5 cm away is another island of the UVs.)
  if (w.m.x < 1e-6 || w.m.y < 1e-6 || w.m.x > 0.025 || w.m.y > 0.025) return w;
  vec3 down = normalize(wind_b.xyz + vec3(0.0, -1e-6, 0.0));
  vec2 t = vec2(dot(down, dx / w.m.x), dot(down, dy / w.m.y));
  w.down = dot(t, t) > 0.04 ? normalize(t) : vec2(0.0);
  w.ok = true;
  return w;
}
// D217's run in metres: columns `cell` m wide across the world's way down, a head creeping down them over `span` m
// at `pace` turns a second, its trail behind. q: the place in the metric frame turned to (across, down).
vec4 RunMetric(vec2 q, float cell, float count, float t, float rain_now) {
  const float span = 0.5;
  float cx = q.x / cell;
  float id = floor(cx), fx = fract(cx) - 0.5;
  float r1 = h21(vec2(id, 3.0)), r2 = h21(vec2(id, 7.0));
  // (Light rain: few columns, slow; heavy rain or a storm: most of them, three times as fast.)
  float on = step(1.0 - min(count * 0.85 * (0.25 + 0.75 * rain_now), 0.85), h21(vec2(id, 11.0)));
  float pace = (0.012 + 0.02 * r1) * (0.5 + 1.5 * rain_now);
  pace = floor(pace * 3600.0 + 0.5) / 3600.0;  // (D305: whole runs in the clock's hour)
  float y = fract(t * pace + r2) * span;
  float qy = mod(q.y, span);
  float dx = fx - 0.06 * sin(q.y / cell * 0.9 + r2 * 20.0);
  float dy = (qy - y) / cell;
  vec2 d = vec2(dx, dy * 0.5);
  float head = smoothstep(0.16, 0.08, length(d)) * on;
  float up = clamp(-dy / 6.0, 0.0, 1.0);
  float width = mix(0.11, 0.03, up);
  float trail = smoothstep(width, width * 0.4, abs(dx)) * step(dy, 0.0) * (1.0 - up) * (1.0 - up) * on;
  return vec4(d / 0.16, head, trail * (1.0 - head));
}
// D217's bead in metres, its places varied: jittered over most of its cell and fewer or more by a slow noise across
// the surface (not D217's even field of one in every other cell).
vec4 BeadMetric(vec2 q, float cell, float count, float key) {
  vec2 g = q / cell;
  vec2 id = floor(g), f = fract(g) - 0.5;
  vec2 rnd = vec2(h21(id + key), h21(id + 37.3 + key));
  float local = count * (0.45 + 1.1 * vnoise(g * 0.13 + key * 0.37));
  float on = step(1.0 - clamp(local * (rain.x > 0.5 ? 0.6 : 0.45), 0.0, 0.9), h21(id + 5.1 + key));
  float size = (0.1 + 0.26 * h21(id + 9.2)) * (0.6 + 0.4 * count);
  vec2 d = f - (rnd - 0.5) * 0.75;
  float turn = rnd.x * 6.2832;
  vec2 across = vec2(cos(turn), sin(turn));
  vec2 e = d - across * dot(d, across) * (0.12 + 0.22 * rnd.y);
  float edge = length(e) + size * 0.28 * (vnoise(g * 4.5 + rnd * 9.0) - 0.5);
  float m = smoothstep(size, size * 0.62, edge) * on;
  float shadow = smoothstep(size * 1.2, size * 0.7, length(d - vec2(0.22, 0.22) * size)) * on * (1.0 - m);
  return vec4(d / max(size, 1e-3), m, shadow);
}
// The cells, metres: D217's 30 and 15 texels of a 1024 on the Thompson (2.06 of its texture a metre): 1.4 and 0.7 cm.
const float kBeadCellM = 0.014;

// ---- D470: the weather on a weapon's or a vehicle's own surface, in its mesh's space ----
// One weather input a surface (its amounts of each layer), one place on the mesh a texel (where it is in metres, its
// facing, the world's down), and each layer its own function. The wet layer (the walls' beads and runs, D453 and D436:
// AtmosphereKit surface-weather.md 4.2 to 4.5) is the one built; frost (AtmosphereKit's ice_formation), dust or sand
// (4.6's dust path) and light settling snow (4.6, on what faces up) plug in beside it with their amounts here, each its
// own function over the same MeshPlace.
struct SurfaceWeather {
  float wet;    // the wet layer now (beads, runs, the film's darkening): 0 to 1
  float frost;  // (later: the frost layer)
  float dust;   // (later: dust or sand)
  float snow;   // (later: light snow settling on what faces up)
};
// The constants of the wet copy (D470): misc.x 1 with this model, misc.y 1 with the mesh baked (meshA the place on the
// mesh a texel shows, metres in the mesh's frame, w 1 covered; meshB its smooth facing, w 2 on a vehicle's controls,
// D482), misc.z 1 a weapon (0 a vehicle), wind_b.xyz the world's down in the mesh's frame, wind_c the four layers' amounts (wet, frost, dust, snow).
SurfaceWeather SurfaceWeatherNow() { return SurfaceWeather(wind_c.x, wind_c.y, wind_c.z, wind_c.w); }
struct MeshPlace {
  vec3 p;        // the place on the mesh (m, the mesh's frame): beads and runs are laid by it, never by the UVs
  vec3 n;        // the facing (the mesh's frame)
  vec3 down;     // the world's down (the mesh's frame)
  float up;      // how much it faces up in the world (-1 down to 1 up)
  float framed;  // 1 where the mesh is known (else only the film: no beads or runs, whose size the UVs would set)
};
MeshPlace MeshPlaceAt(vec2 px) {
  MeshPlace mp;
  mp.p = vec3(0.0), mp.n = vec3(0.0, 1.0, 0.0), mp.up = 0.0, mp.framed = 0.0;
  mp.down = normalize(wind_b.xyz + vec3(0.0, -1e-6, 0.0));
  if (misc.y > 0.5) {
    vec2 uv = px / view.xy;
    vec4 a = textureLod(meshA, uv, 0.0), b = textureLod(meshB, uv, 0.0);
    if (a.w > 0.5 && dot(b.xyz, b.xyz) > 1e-6) {
      mp.p = a.xyz / a.w, mp.n = normalize(b.xyz), mp.framed = 1.0;
      mp.up = -dot(mp.n, mp.down);
    }
  }
  return mp;
}
// The beads (4.3, as the walls' D453): the CC0 drops laid on the mesh's place in three planes, weighted by the facing
// (pow 4, as the walls'), a tile of 2.1 m (droplets_scale 3 x 0.7): the same bead size in centimetres on every part and
// model; each on its own phase at the drips' pace, as many as `amount`; fewer on what faces down. x how much a bead is
// here, yzw its dome's lean (the drop's own normal, the mesh's frame, 0 at its top, to about 1 at its edge). `shade`:
// how much of a bead's shadow falls here (D473: the bead 4 mm up the world's way up, as the light comes from the sky).
vec4 WetBeadsLayer(MeshPlace mp, float amount, float tsec, out float shade) {
  shade = 0.0;
  if (mp.framed < 0.5 || amount <= 0.0) return vec4(0.0);
  const float kTile = 3.0 * 0.7;
  vec3 w = pow(abs(mp.n), vec3(4.0));
  w /= max(w.x + w.y + w.z, 1e-4);
  float pace = fract(tsec * 64.0 * 0.005);
  float shown = amount * (1.0 - 0.7 * clamp(-mp.up, 0.0, 1.0));
  bool dome = misc.x > 1.5;  // (D473)
  vec4 out_b = vec4(0.0);
  for (int k = 0; k < 3; ++k) {
    float wk = w[k];
    if (wk < 0.02) continue;
    vec3 ax1 = k == 0 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 ax2 = k == 1 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
    // (Each plane offset by its own amount, so the three never line up where they blend.)
    vec2 off = vec2(0.37, 0.71) * float(k);
    vec2 q = vec2(dot(mp.p, ax1), dot(mp.p, ax2)) / kTile + off;
    vec4 d = texture(beadTex, q);
    float life = fract(d.a - pace);
    float on = smoothstep(0.0, 0.04, life) * (1.0 - smoothstep(0.9 * shown, shown, life));
    float body = smoothstep(0.15, 0.6, d.b) * on;
    vec2 lean = dome ? clamp(d.rg * 2.0 - 1.0, vec2(-1.0), vec2(1.0)) : (d.rg * 2.0 - 1.0) * 4.0;
    out_b += wk * vec4(body, lean.x * ax1 + lean.y * ax2);
    if (dome) {
      vec3 above = mp.p - mp.down * 0.004;
      vec4 d2 = texture(beadTex, vec2(dot(above, ax1), dot(above, ax2)) / kTile + off);
      float life2 = fract(d2.a - pace);
      float on2 = smoothstep(0.0, 0.04, life2) * (1.0 - smoothstep(0.9 * shown, shown, life2));
      shade += wk * smoothstep(0.15, 0.6, d2.b) * on2;
    }
  }
  shade *= 1.0 - clamp(out_b.x, 0.0, 1.0);
  return out_b;
}
vec4 WetBeadsLayer(MeshPlace mp, float amount, float tsec) {
  float shade;
  return WetBeadsLayer(mp, amount, tsec, shade);
}
// The runs (4.4, as the walls' D436): the CC0 drip noise laid along the world's down across the surface (the mesh's
// place, metres), a tile every 1.5 m stretched twice along it, scrolled down at the measured 64 x 0.005 a second; only
// on steep faces (as the walls': by how little the facing is up or down). `shift` moves the place looked at (m, the
// mesh's frame): D473 asks it beside and ahead of a texel for the trail's own slope and its head.
float WetRunsLayer(MeshPlace mp, float wet, float rain, float tsec, vec3 shift) {
  if (mp.framed < 0.5 || wet <= 0.05) return 0.0;
  float face = clamp((1.0 - abs(mp.up)) * 3.0 - 1.0, 0.0, 1.0);
  vec3 along = mp.down - mp.n * dot(mp.n, mp.down);
  if (face <= 0.0 || dot(along, along) < 1e-4) return 0.0;
  along = normalize(along);
  vec3 side = cross(mp.n, along);
  const float kPorosity = 0.3, kTile = 1.5;
  float r = clamp(rain + 0.05, 0.0, 1.0);
  vec3 p = mp.p + shift;
  vec2 q = vec2(dot(p, side), 0.5 * dot(p, along)) / kTile;
  vec4 s1 = texture(dripTex, q - vec2(0.0, fract(tsec * 64.0 * 0.005)));
  vec4 s2 = texture(dripTex, q + vec2(r * 0.01 * (s1.r - 0.5), 0.0));
  float drip = s2.r * ((0.2 - 0.6 * s1.a) * r + 0.9) - 1.0 + (0.5 + 0.04 * kPorosity) * face;
  return clamp(clamp(wet * wet * max(drip, 0.0), 0.0, 1.0) * (25.0 - 22.0 * kPorosity), 0.0, 1.0) * 0.8 * face;
}
float WetRunsLayer(MeshPlace mp, float wet, float rain, float tsec) { return WetRunsLayer(mp, wet, rain, tsec, vec3(0.0)); }
// D473: the surface's own way up across it (the sky's light comes from there) and its side, the mesh's frame.
void WetFrame(MeshPlace mp, out vec3 u, out vec3 s) {
  u = -mp.down - mp.n * dot(mp.n, -mp.down);
  if (dot(u, u) < 1e-4) u = abs(mp.n.y) < 0.9 ? cross(mp.n, vec3(0.0, 1.0, 0.0)) : cross(mp.n, vec3(1.0, 0.0, 0.0));
  u = normalize(u);
  s = cross(mp.n, u);
}
// The wet layer on a colour texture: darker (the film's coat, WetKeepEncoded), the runs' film darker still, the beads
// clear water drawn as small lenses (what is under them a little bent, a glint on their upper side, a darker lower
// rim). `beads` 0 to 1: how many (the weapon fewer than a wall, the same size). `skin` no beads or runs (the hands).
// D473 (misc.x 2; the owner: "The wetness on the weapons should look 3D like the previous beaded shader with runs we
// had"): each bead a dome of glass as the old beads (D217's look) were, its own normal from the drops' texture (4.7 step
// 2: the bead's tilt in the normal) turned to the world: the light from the sky's side, so a sharp glint and the sky's
// reflection on its upper side, the light gathered in a crescent low inside it, a dark rim on its lower edge, the metal
// under it drawn in and bent, and its shadow just below it. The runs raised trails: their own slope across them (lit on
// one flank, dark on the other), a clearer brighter line, and a bead at each run's head.
// `plain` 0 to 1: how much of the surface is wood (D473, as D217 told it: warm in colour, red well over green and
// green over blue): there only the film's darkening (the owner: "the wood of weapons don't get the shader, they just get
// the darker tinting to denote them as wet"); `beads` already has it taken off by the caller.
vec3 WetLayer(vec2 px, vec3 c, MeshPlace mp, SurfaceWeather sw, float beads, bool skin, float plain) {
  float wet = clamp(sw.wet, 0.0, 1.0);
  vec3 darker = WetKeepEncoded(c, min(wet * 2.0, 1.0));
  vec3 surface = c * darker;
  if (skin || wet <= 0.0) return surface;
  float tsec = eye.w;
  bool dome = misc.x > 1.5;
  float film = WetRunsLayer(mp, wet, rain.y, tsec) * (dome ? 1.0 - plain : 1.0);
  float shade = 0.0;
  vec4 b = WetBeadsLayer(mp, clamp(wet * 2.0, 0.0, 1.0) * beads, tsec, shade);
  if (!dome) {
    surface *= 1.0 - 0.35 * film;
    if (b.x <= 0.001) return surface;
    float upper = clamp(dot(b.yzw, -mp.down) * 0.5, -1.0, 1.0);
    vec2 bend = vec2(dot(b.yzw, vec3(1.0, 0.0, 0.0)), dot(b.yzw, vec3(0.0, 1.0, 0.0))) * 1.5;
    vec3 through = textureLod(srcTex, (px - bend) / view.xy, 0.0).rgb * mix(darker, vec3(1.0), 0.5);
    vec3 drop = through * (1.05 - 0.4 * clamp(-upper, 0.0, 1.0)) + vec3(0.9, 0.95, 1.0) * 0.7 * clamp(upper, 0.0, 1.0);
    return mix(surface, drop, clamp(b.x, 0.0, 1.0) * 0.85);
  }
  vec3 u, s;
  WetFrame(mp, u, s);
  // (A bead's radius in texels: 3 mm at the texture's metres, wind_b.w its UV a metre; the texture's own way across
  // the bead from its coverage's slope there, so what is under it is drawn in from the right side however the UVs lie.)
  float r_px = clamp(0.003 * wind_b.w * view.x, 0.75, 12.0);
  float m = clamp(b.x, 0.0, 1.0);
  vec2 g = vec2(dFdx(m), dFdy(m));
  vec2 outward = dot(g, g) > 1e-8 ? -normalize(g) : vec2(0.0);
  // The runs: a bead's width beside and ahead (along the world's down) for the trail's slope and its head.
  vec3 along = cross(s, mp.n);  // (the surface's way down)
  float f_side = WetRunsLayer(mp, wet, rain.y, tsec, s * 0.002) - WetRunsLayer(mp, wet, rain.y, tsec, -s * 0.002);
  float f_ahead = WetRunsLayer(mp, wet, rain.y, tsec, -along * 0.004);
  float head = smoothstep(0.15, 0.5, film - f_ahead) * step(0.2, film) * (1.0 - plain);
  f_side *= 1.0 - plain;
  // The trail: the film's coat darker, a clearer brighter line along its middle, lit on its flank toward the light
  // (the sky's side: here the view's left of the way down), its other flank in shade.
  float slope = clamp(f_side * 2.0, -1.0, 1.0);
  surface *= 1.0 - 0.3 * film;
  surface = mix(surface, c * mix(darker, vec3(1.0), 0.35) + vec3(0.05), 0.55 * film * (1.0 - abs(slope)));
  surface += vec3(0.85, 0.9, 1.0) * 0.35 * clamp(-slope, 0.0, 1.0) * film;
  surface *= 1.0 - 0.3 * clamp(slope, 0.0, 1.0) * film;
  surface *= 1.0 - 0.22 * shade * (1.0 - plain);
  // The bead (or a run's head bead): its dome's place, x across, y up the surface (1 at its upper edge).
  vec2 nn = clamp(vec2(dot(b.yzw, s), dot(b.yzw, u)) / max(b.x, 1e-3), vec2(-1.0), vec2(1.0));
  if (head > m) m = head, nn = vec2(clamp(slope, -1.0, 1.0), -0.6 * head);
  if (m <= 0.001) return surface;
  float lean = clamp(length(nn), 0.0, 1.0);
  vec3 through = textureLod(srcTex, (px + outward * lean * r_px * 1.6) / view.xy, 0.0).rgb * mix(darker, vec3(1.0), 0.5);
  float glint = smoothstep(0.34, 0.05, length(nn - vec2(-0.3, 0.45))) * m;
  float sky = smoothstep(-0.25, 0.7, nn.y + 0.3 * nn.x) * m;
  float gathered = smoothstep(0.8, 0.2, length(nn - vec2(0.25, -0.45))) * m;
  float rim = smoothstep(0.55, 0.95, lean) * m;
  float low_edge = clamp(-nn.y, 0.0, 1.0), high_edge = clamp(nn.y, 0.0, 1.0);
  vec3 drop = through * (0.92 + 0.5 * gathered - 0.55 * rim * low_edge) + vec3(0.55, 0.62, 0.72) * 0.3 * sky +
              vec3(0.85, 0.9, 1.0) * 0.4 * rim * high_edge + vec3(1.0) * 1.2 * glint;
  return mix(surface, drop, smoothstep(0.0, 0.35, m));
}
// The beads as relief in a normal map: raised where they are, leaned by their own lean (a texel's frame is not known,
// so only by how strongly: the bead's dome). D473: outward from the bead's middle along the texture's own slope of it
// (the texture's frame, as the old beads' relief), as steep as its dome, the runs' trails raised the same way.
vec3 WetLayer(vec2 px, vec3 c, MeshPlace mp, SurfaceWeather sw, float beads, bool skin) {
  return WetLayer(px, c, mp, sw, beads, skin, 0.0);
}
vec3 WetLayerRelief(vec3 c, MeshPlace mp, SurfaceWeather sw, float beads) {
  vec4 b = WetBeadsLayer(mp, clamp(sw.wet * 2.0, 0.0, 1.0) * beads, eye.w);
  vec3 normal = c * 2.0 - 1.0;
  if (misc.x > 1.5) {
    float m = clamp(b.x, 0.0, 1.0);
    float film = WetRunsLayer(mp, clamp(sw.wet, 0.0, 1.0), rain.y, eye.w);
    float h = m * sqrt(max(1.0 - min(dot(b.yzw, b.yzw) / max(m * m, 1e-6), 1.0), 0.0)) + 0.5 * film;
    vec2 g = vec2(dFdx(h), dFdy(h));
    float r_px = clamp(0.003 * wind_b.w * view.x, 0.75, 12.0);
    normal.xy -= clamp(g * r_px, vec2(-1.5), vec2(1.5)) * 1.5;
    return normalize(normal) * 0.5 + 0.5;
  }
  normal.xy += b.yz * 0.25 * b.x;
  return normalize(normal) * 0.5 + 0.5;
}
// (Later layers, each its own function over the same MeshPlace and SurfaceWeather: FrostLayer (ice_formation), DustLayer
// (4.6's dust path), SnowLayer (4.6's settling snow on what faces up: mp.up). Not built.)
