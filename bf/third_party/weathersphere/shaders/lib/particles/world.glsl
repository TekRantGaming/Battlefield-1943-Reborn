// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// lib/particles/world.glsl: what the weather particles' simulation reads of the world round the eye (D434 to D437):
// the terrain's height (its heightmap, as the sky pass's terrain_read.glsl reads it), the blocker map's tops (as its
// fog_shared.glsl's BlockTop), where the rain lands (the higher of the two along its way) and the eaves (a roof's edge
// in the blocker map), and D433's puddles' mask. Functions only (no bindings, no main).

float pt_terrain_decode(float h) {
  if (w_terr.y == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (w_terr.y == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
// The terrain's height at xz (bilinear between its heightmap's texels); -1e9 without one.
float pt_terrain(vec2 xz) {
  if (w_terr.z <= 0.5) return -1e9;
  vec2 g = (xz - w_terr_offset.xz) / w_terr_scale.xz;
  vec2 t = (g * w_terr_uv.xy + w_terr_uv.zw) * w_terr.x - 0.5;
  vec2 i = floor(t), f = t - i;
  vec4 h = textureGather(g_height, vec3((clamp(i, vec2(0.0), vec2(w_terr.x - 2.0)) + 1.0) / w_terr.x, 0.0), 0);
  float a = mix(pt_terrain_decode(h.w), pt_terrain_decode(h.z), f.x);
  float b = mix(pt_terrain_decode(h.x), pt_terrain_decode(h.y), f.x);
  return mix(a, b, f.y) * w_terr_scale.y + w_terr_offset.y;
}
// The terrain's facing at xz, smooth across its heightmap's texels (central differences `e` metres apart).
vec3 pt_terrain_normal(vec2 xz, float e) {
  float hx0 = pt_terrain(xz - vec2(e, 0.0)), hx1 = pt_terrain(xz + vec2(e, 0.0));
  float hz0 = pt_terrain(xz - vec2(0.0, e)), hz1 = pt_terrain(xz + vec2(0.0, e));
  return normalize(vec3(-(hx1 - hx0), 2.0 * e, -(hz1 - hz0)));
}
bool pt_block_on() { return mod(w_block_a.w, 2.0) > 0.5 && w_block_b.w > 2.0; }
// The blocker map's texel a world place falls in (along the lean), as a float texel (its middle at .5).
vec2 pt_block_texel(vec3 p) {
  vec2 m = p.xz + w_block_a.xy * (p.y - w_block_a.z);
  return (m - w_block_b.xy) / max(w_block_b.z, 1e-4) + 0.5 * w_block_b.w;
}
// The world's x and z at a height y of the leaned column through texel t (a float texel).
vec2 pt_block_xz(vec2 t, float y) {
  vec2 m = (t - 0.5 * w_block_b.w) * w_block_b.z + w_block_b.xy;
  return m - w_block_a.xy * (y - w_block_a.z);
}
// The top of what stands in the leaned column of texel t (-1e9 nothing; false off the map).
bool pt_block_top(ivec2 t, out float top) {
  top = -1e9;
  float n = w_block_b.w;
  if (!pt_block_on() || t.x < 1 || t.y < 1 || float(t.x) >= n - 1.0 || float(t.y) >= n - 1.0) return false;
  float z = texelFetch(g_block, t, 0).r;
  if (z > 0.0) top = w_block_c.x + z * w_block_c.y;
  return true;
}
// Whether p is under cover from the rain and the snow (what stands over it along their way, 10 cm higher at least).
bool pt_covered(vec3 p) {
  if (p.y < w_block_c.x || p.y > w_block_c.x + w_block_c.y) return false;
  float top;
  return pt_block_top(ivec2(floor(pt_block_texel(p))), top) && top > p.y + 0.1;
}
// Where what falls along the leaned column of texel t lands: on what stands there (its top) or on the terrain under
// it (found along the lean in three steps). w 1 on what stands there (a roof), 0 on the terrain; false nowhere.
bool pt_landing(vec2 t, out vec4 at) {
  float top;
  bool on_map = pt_block_top(ivec2(floor(t)), top);
  float y = w_terr.z > 0.5 ? pt_terrain(pt_block_xz(t, w_block_a.z)) : -1e9;
  for (int k = 0; k < 2 && y > -1e8; ++k) y = pt_terrain(pt_block_xz(t, y));
  bool roof = on_map && top > y + 0.25;
  float h = roof ? top : y;
  if (h < -1e8) return false;
  vec2 xz = pt_block_xz(t, h);
  at = vec4(xz.x, h, xz.y, roof ? 1.0 : 0.0);
  return true;
}
// The landing place's facing: up on a roof (its top's slope two texels across), the terrain's smooth facing on it.
vec3 pt_landing_normal(vec2 t, vec4 at) {
  if (at.w < 0.5) return pt_terrain_normal(at.xz, 1.5);
  float l, r, d, u;
  ivec2 i = ivec2(floor(t));
  if (!pt_block_top(i - ivec2(2, 0), l) || !pt_block_top(i + ivec2(2, 0), r) || !pt_block_top(i - ivec2(0, 2), d) ||
      !pt_block_top(i + ivec2(0, 2), u) || min(min(l, r), min(d, u)) < at.y - 1.0)
    return vec3(0.0, 1.0, 0.0);
  float e = 4.0 * w_block_b.z;
  return normalize(vec3(-(r - l), e, -(u - d)));
}

// D433's puddles' mask at xz (fog_ps.glsl's WetPuddle without the green test, seen from 10 m; the same noise, the
// same limits), at the soaking w_weather.z: 0 to 1.
float pt_h21(vec2 p) {
  p = fract(p * vec2(123.34, 456.21));
  p += dot(p, p + 45.32);
  return fract(p.x * p.y);
}
float pt_vnoise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(pt_h21(i), pt_h21(i + vec2(1.0, 0.0)), f.x), mix(pt_h21(i + vec2(0.0, 1.0)), pt_h21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float pt_puddle(vec2 x) {
  float soak = w_weather.z;
  if (soak <= 0.45 || w_block_c.z < 0.5 || w_terr.z < 0.5) return 0.0;
  vec2 x1 = mat2(0.8776, 0.4794, -0.4794, 0.8776) * x;
  vec2 x2 = mat2(0.2675, 0.9636, -0.9636, 0.2675) * x;
  float fine = 0.57;
  if (textureSize(g_puddle_noise, 0).x > 1) fine = clamp((0.5 - textureLod(g_puddle_noise, x / 500.0, 0.0).r) / 0.3, 0.0, 1.0);
  float f = 0.62 * pt_vnoise(x1 / 3.0) + 0.23 * pt_vnoise(x2 / 1.25 + vec2(17.3, 3.1)) + 0.15 * fine;
  f += 0.4 * (pt_vnoise(x / 13.0 + vec2(5.1, 2.7)) - 0.5);
  vec2 tex = w_terr_scale.xz / max(w_terr_uv.xy * w_terr.x, vec2(1e-6));
  vec2 e = 2.0 * abs(tex);
  float h0 = pt_terrain(x);
  float hx0 = pt_terrain(x - vec2(e.x, 0.0)), hx1 = pt_terrain(x + vec2(e.x, 0.0));
  float hz0 = pt_terrain(x - vec2(0.0, e.y)), hz1 = pt_terrain(x + vec2(0.0, e.y));
  f += clamp(0.6 * (0.25 * (hx0 + hx1 + hz0 + hz1) - h0), -0.1, 0.15);
  vec3 up = normalize(vec3(-(hx1 - hx0) / (2.0 * max(e.x, 1e-3)), 1.0, -(hz1 - hz0) / (2.0 * max(e.y, 1e-3))));
  float sk = smoothstep(0.45, 1.0, soak);
  float t = 0.9 - 0.27 * sk * sk * sk;
  float tilt = sqrt(max(1.0 - up.y * up.y, 0.0)) / max(up.y, 1e-3);
  float flat_here = 1.0 - smoothstep(0.03, 0.075, tilt);
  return smoothstep(t - 0.014, t + 0.014, f) * flat_here;
}

// An eave near the texel t0: a roof's edge in the blocker map (a top over the terrain with a fall of a metre or more
// to the next texel along one of the four ways). out: the drip's start (xyz, its top less 3 cm) and the height it
// lands at (w); its texel's hash (for the hot spots). False when none of the four ways is an edge.
bool pt_eave(ivec2 t0, uint s, bool inside, out vec4 start, out float hash);
vec3 pt_eave_out = vec3(0.0);  // D476: the last eave's way out (level, unit; the world's), set by pt_eave
// D466: the sea's height (p_ambient.w; -1e9 none): it is not in the blocker map, so what drips over it (a carrier's
// deck edge, a jetty) lands there and not on the sea's floor.
float pt_sea() { return p_ambient.w; }
// D436 (D466: `inside` with the eaves seen, e_fade.z 1: the drip starts a fifth of a texel inside the edge, under the
// roof's own edge, not up to half a texel out in the air past it, and the sea's height counts as where it lands).
bool pt_eave(ivec2 t0, uint s, out vec4 start, out float hash) { return pt_eave(t0, s, false, start, hash); }
bool pt_eave(ivec2 t0, uint s, bool inside, out vec4 start, out float hash) {
  float top;
  if (!pt_block_top(t0, top) || top < -1e8) return false;
  vec2 c = vec2(t0) + 0.5;
  float ground = pt_terrain(pt_block_xz(c, top));
  if (top < ground + 1.2) return false;  // (the terrain itself, or something low)
  int k0 = int(s & 3u);
  for (int j = 0; j < 4; ++j) {
    int k = (k0 + j) & 3;
    ivec2 d = ivec2(k == 0 ? 1 : k == 1 ? -1 : 0, k == 2 ? 1 : k == 3 ? -1 : 0);
    float next;
    if (!pt_block_top(t0 + d, next)) continue;
    vec2 cn = c + vec2(d);
    float land = max(next, pt_terrain(pt_block_xz(cn, top)));
    if (inside) land = max(land, pt_sea());
    if (top - land < 1.0) continue;
    // (At the edge between the two texels, along it anywhere: the texel's own place drawn along its side.)
    float along = float((s >> 2) & 1023u) / 1023.0 - 0.5;
    vec2 e = c + (inside ? 0.3 : 0.5) * vec2(d) + along * vec2(d.y, d.x);
    vec2 xz = pt_block_xz(e, top);
    // (D476: the step's way out in the world, toward the lower texel, for the lip's search.)
    vec2 out2 = pt_block_xz(c + vec2(d), top) - pt_block_xz(c, top);
    pt_eave_out = dot(out2, out2) > 1e-8 ? vec3(normalize(out2), 0.0).xzy : vec3(0.0);
    start = vec4(xz.x, top - 0.03, xz.y, land);
    hash = float(pt_hash(uint(t0.x) * 73856093u ^ uint(t0.y) * 19349663u) >> 8) / 16777216.0;
    return true;
  }
  return false;
}

// D467, D468: the view's depth near the eye. The view distance (along the view's axis, m) of what the view shows at
// uv (0 to 1, y down); 1e9 the sky.
float pt_scene_w(vec2 uv) {
  vec2 duv = clamp(uv, vec2(0.0), vec2(1.0)) * p_screen_uv.xy;
  float d = max(textureLod(g_sim_depth, duv, 0.0).r, textureLod(g_sim_world_depth, duv, 0.0).r);  // (D489)
  return d > 0.0 ? p_screen.z / d : 1e9;
}
// A world place's clip (x, y its NDC: x = 2u - 1, y = 1 - 2v; w the view distance).
vec4 pt_clip(vec3 p) {
  return mat4(p_view_proj[0], p_view_proj[1], p_view_proj[2], p_view_proj[3]) * vec4(p, 1.0);
}
vec2 pt_uv_of(vec4 c) { return vec2(c.x / c.w * 0.5 + 0.5, 0.5 - 0.5 * c.y / c.w); }
// The world place the view shows at NDC `ndc` at the view distance w: the three planes x = ndc.x w, y = ndc.y w and
// the distance w, solved (the matrix's z row is half its w row: it has no inverse of its own).
vec3 pt_world_at(vec2 ndc, float w) {
  mat4 m = mat4(p_view_proj[0], p_view_proj[1], p_view_proj[2], p_view_proj[3]);
  vec4 r0 = vec4(m[0][0], m[1][0], m[2][0], m[3][0]), r1 = vec4(m[0][1], m[1][1], m[2][1], m[3][1]);
  vec4 r3 = vec4(m[0][3], m[1][3], m[2][3], m[3][3]);
  mat3 a = transpose(mat3(r0.xyz - ndc.x * r3.xyz, r1.xyz - ndc.y * r3.xyz, r3.xyz));
  return inverse(a) * vec3(ndc.x * r3.w - r0.w, ndc.y * r3.w - r1.w, w - r3.w);
}
// D468: whether a step from p0 to p1 crossed what the view shows (both read in this frame's depth, so the camera's own
// turn moves nothing): 1 into it (in front of it, then up to `thick` behind it), 2 out of it (up to `thick` behind, then
// in front: down through a ceiling seen from under it), 0 neither, off the view, past `reach` m, or on what is within
// 1.5 m (the weapon held).
int pt_depth_cross(vec3 p0, vec3 p1, float thick, float reach) {
  vec4 c0 = pt_clip(p0), c1 = pt_clip(p1);
  if (c0.w < 1.5 || c1.w < 1.5 || c1.w > reach) return 0;
  vec2 u0 = pt_uv_of(c0), u1 = pt_uv_of(c1);
  if (any(lessThan(min(u0, u1), vec2(0.0))) || any(greaterThan(max(u0, u1), vec2(1.0)))) return 0;
  float s0 = pt_scene_w(u0), s1 = pt_scene_w(u1);
  if (s0 < 1.5 || s1 < 1.5) return 0;
  float d0 = c0.w - s0, d1 = c1.w - s1, eps = 0.02;
  if (d0 <= eps && d1 > eps && d1 < thick) return 1;
  if (d0 > eps && d0 < thick && d1 <= eps) return 2;
  return 0;
}
// D467: whether the air at p is open as the view sees it (what the view shows there lies well behind it: an opening, or
// the open air under an edge), solid (what is there is at p or in front of it), or not known (off the view).
// 1 open, 0 solid, -1 not known.
int pt_seen_open(vec3 p) {
  vec4 c = pt_clip(p);
  if (c.w < 0.3) return -1;
  vec2 u = pt_uv_of(c);
  if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) return -1;
  float w = pt_scene_w(u);
  return w > c.w + max(0.3, 0.04 * c.w) ? 1 : 0;
}
// D471: the same with a margin of one's own (m, and a share of the distance).
int pt_seen_open(vec3 p, float margin, float share) {
  vec4 c = pt_clip(p);
  if (c.w < 0.3) return -1;
  vec2 u = pt_uv_of(c);
  if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) return -1;
  return pt_scene_w(u) > c.w + max(margin, share * c.w) ? 1 : 0;
}
// D475 (p_sun_color.w +16; the owner: "I'm thinking fences and trees shouldn't get the run-offs"): whether a place the
// view shows is on a fence, a tree, a palm or the undergrowth (the surface mask's alpha there). False off the view.
bool pt_kept_out(vec3 p) {
  if (mod(floor(p_sun_color.w / 16.0), 2.0) < 0.5) return false;
  vec4 c = pt_clip(p);
  if (c.w < 0.3) return false;
  vec2 u = pt_uv_of(c);
  if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) return false;
  return textureLod(g_sim_surface, u * p_screen_uv.xy, 0.0).a > 0.5;
}
// D471: an eave the blocker map found (its top's edge), checked against what the view shows when it shows it: water
// drops free only from a lip, the lowest edge of what juts out, with open air under it. Down from the top's edge in 10 cm
// steps (to 3 m) to the first place in open air (the view shows something at least 12 cm, or 1.5% of the distance,
// farther away there): that is the lip, then open for another 0.25 m under it. 1 a lip (`y` its height), 0 none (a tall
// side, or a face going on down: its water runs down it as the walls' film, D436), -1 not known (off the view: as
// before, from the top).
int pt_eave_lip(vec3 start, out float y) {
  y = start.y;
  for (int i = 0; i < 30; ++i) {
    vec3 p = start - vec3(0.0, 0.05 + 0.1 * float(i), 0.0);
    int r = pt_seen_open(p, 0.12, 0.015);
    if (r < 0) return -1;
    if (r == 1) {
      // (Open a quarter metre under it too: a lip with air below, not a seam or a groove in a side. A sill may be just
      // under that: a bunker's slit is some 0.4 m tall, and a test 0.6 and 1.2 m down took its lintel's drips, run ro7.)
      if (pt_seen_open(p - vec3(0.0, 0.25, 0.0), 0.12, 0.015) == 0) return 0;
      if (pt_kept_out(p + vec3(0.0, 0.1, 0.0))) return 0;  // (D475: the lip a fence's, a tree's or a palm's)
      y = p.y + 0.03;
      return 1;
    }
  }
  return 0;
}
// D476 (the owner, on the carrier: "some of these run-off drips are meant to be over the carrier deck's edge to the
// ocean below, but are showing from the wrong side of the object"): the edge itself as the view shows it. The blocker
// map's half-metre texel says only that the edge is somewhere in it, and the drip started a tenth of a metre inside the
// texel's side, 3 cm under its top: up to half a metre inside a deck. Across the texel along the step's way out
// (`out_way`), from 5 cm past its side inward in 5 cm steps at that height, to the first place the view shows as solid
// (the edge); then down just inside that edge to its underside (D471's lip, a quarter metre of air under it); the drip
// starts 5 cm out past the edge, under the lip: on the open air's side, never over the top it drips from. 1 found
// (`at` the start), 0 none (no edge seen, a tall side, or kept out), -1 not known (off the view).
int pt_eave_edge(vec3 start, vec3 out_way, out vec3 at) {
  at = start;
  if (dot(out_way, out_way) < 0.5) return -1;
  vec3 side = start + out_way * 0.15;  // (the texel's side: 0.2 of a 0.5 m texel past the start, and 5 cm beyond)
  vec3 edge = vec3(0.0);
  bool found = false;
  for (int i = 0; i < 12; ++i) {
    vec3 q = side - out_way * (0.05 * float(i));
    int r = pt_seen_open(q, 0.04, 0.004);
    if (r < 0) return -1;
    if (r == 0) { edge = q; found = true; break; }
  }
  if (!found) return 0;
  if (pt_kept_out(edge)) return 0;  // (D475)
  vec3 inner = edge - out_way * 0.02;
  for (int k = 0; k < 30; ++k) {
    vec3 p = inner - vec3(0.0, 0.05 + 0.1 * float(k), 0.0);
    int r = pt_seen_open(p, 0.04, 0.004);
    if (r < 0) return -1;
    if (r == 1) {
      if (pt_seen_open(p - vec3(0.0, 0.25, 0.0), 0.12, 0.015) == 0) return 0;
      at = vec3(edge.x, p.y + 0.03, edge.z) + out_way * 0.05;
      return 1;
    }
  }
  return 0;
}
// D467: the top edge of an opening the view shows near the eye (a window without glass, a broken one, a bunker's slit, a
// doorway's top, a hole in a damaged wall): a place on a wall or an underside with something solid over it and open air
// under it for half a metre, not under cover a metre out from the face (an overhang over it drips from its own edge,
// D436). `uv` where on the view to look. out: the drip's start (xyz) and the height it falls to (w); its spot's hash.
bool pt_opening_edge(vec2 uv, float reach, out vec4 start, out float hash) {
  float w = pt_scene_w(uv);
  if (w < 1.5 || w > reach) return false;
  vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
  vec2 px = 2.0 / p_screen.xy;
  vec3 P = pt_world_at(ndc, w);
  vec2 uv_r = uv + vec2(px.x, 0.0), uv_u = uv - vec2(0.0, px.y);
  float wr = pt_scene_w(uv_r), wu = pt_scene_w(uv_u);
  if (abs(wr - w) > 0.05 * w + 0.05 || abs(wu - w) > 0.05 * w + 0.05) return false;  // (on an edge across: no facing)
  vec3 Pr = pt_world_at(vec2(uv_r.x * 2.0 - 1.0, 1.0 - uv_r.y * 2.0), wr);
  vec3 Pu = pt_world_at(vec2(uv_u.x * 2.0 - 1.0, 1.0 - uv_u.y * 2.0), wu);
  vec3 n = cross(Pr - P, Pu - P);
  if (dot(n, n) < 1e-12) return false;
  n = normalize(n);
  if (dot(n, p_eye.xyz - P) < 0.0) n = -n;
  if (n.y > 0.5) return false;  // (a top: water lies on it or runs off its edge as an eave's)
  if (pt_kept_out(P)) return false;  // (D475: a fence's or a tree's)
  // Open air under it for half a metre, as the view sees it.
  for (int k = 0; k < 3; ++k) {
    float h = k == 0 ? 0.06 : k == 1 ? 0.25 : 0.5;
    if (pt_seen_open(P + n * 0.02 - vec3(0.0, h, 0.0)) != 1) return false;
  }
  // Something solid (or hidden) over it: not a hanging wire's or a leaf's underside.
  if (pt_seen_open(P + n * 0.01 + vec3(0.0, 0.12, 0.0)) == 1) return false;
  // Not under an overhang (a metre out from the face, a little up).
  vec3 out_way = vec3(n.x, 0.0, n.z);
  out_way = dot(out_way, out_way) > 1e-4 ? normalize(out_way) : vec3(0.0);
  if (pt_covered(P + out_way * 1.0 + vec3(0.0, 0.1, 0.0))) return false;
  float ground = max(pt_terrain(P.xz), pt_sea());
  start = vec4(P + n * 0.015 - vec3(0.0, 0.01, 0.0), ground > -1e8 ? ground : P.y - 30.0);
  // (Its spot by 6 cm along the edge: the same drip spots every frame, as a line's points.)
  ivec3 q = ivec3(floor(P / 0.06));
  hash = float(pt_hash(uint(q.x) * 73856093u ^ uint(q.y) * 83492791u ^ uint(q.z) * 19349663u) >> 8) / 16777216.0;
  return true;
}
