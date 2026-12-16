// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/particles/sim_cs.glsl: one step of every slot: spawn into this step's slots, move and age the rest.
// The spawn shapes (e_spawn.x): 0 a box round the eye, 1 the host's points; D434 to D437: 2 a bubble round the eye
// that stands in the world (the rain's streaks, the snow's flakes: each slot one drop or flake for good, falling in
// the world and wrapped round the box as the eye moves, born again at the box's top where it lands, on the terrain or
// on what covers the place along its way, the blocker map), 3 where the rain lands round the eye (its splashes), 4 the
// eaves round the eye (a roof's edge in the blocker map: drips, run-off streams and their splashes); D467: 5 the top
// edges of the openings the view shows near the eye (their drips).

layout(local_size_x = 64) in;

// D491: the kit's rain volume (AtmosphereKit rain_fall's streaks, e_spawn.w 1): a cylinder e_bubble.x in radius and
// e_bubble.y high, its base e_bubble.z from the eye (-2), shifted toward where the view looks by forward_bias (0.9) x
// half the radius, its emitter as the kit's adapter places it (its middle up and upwind by half the drop's velocity).
vec3 pt_kit_middle(int e, float fall) {
  vec3 f = vec3(p_view_proj[0].w, 0.0, p_view_proj[2].w);  // (the view's forward, flat: the clip w's row)
  f = dot(f, f) > 1e-8 ? normalize(f) : vec3(0.0);
  vec3 v = vec3(0.0, fall, 0.0) + w_drift.xyz * e_bubble[e].w;
  return p_eye.xyz + vec3(0.0, e_bubble[e].z + 0.5 * e_bubble[e].y, 0.0) - 0.5 * v + f * (0.9 * e_bubble[e].x * 0.5);
}
bool pt_kit_volume(int e) { return e_spawn[e].w > 0.5; }

// D434: a bubble emitter's drop or flake born: anywhere in its box (fill: the first step) or at its top.
void pt_bubble_born(int e, inout uint s, bool fill, out vec4 a, out vec4 b, out vec4 c, out vec4 d) {
  float hw = e_bubble[e].x, top = e_bubble[e].y, bottom = e_bubble[e].z;
  vec3 p = p_eye.xyz + vec3(pt_range(s, vec2(-hw, hw)), 0.0, pt_range(s, vec2(-hw, hw)));
  float fall = -pt_range(s, e_vel[e].xy);  // (e_vel.xy: the fall's speeds, m/s down)
  if (pt_kit_volume(e)) {  // (D491: anywhere in the cylinder, born or born again: the kit's place_in_cylinder)
    vec3 m = pt_kit_middle(e, fall);
    float r = sqrt(pt_rand(s)) * hw, t = pt_rand(s) * 6.2831853;
    p = m + vec3(cos(t) * r, (pt_rand(s) - 0.5) * top, sin(t) * r);
  } else if (e_spawn[e].y > 0.5) {  // (heights from the ground under it: blowing snow)
    float g = max(pt_terrain(p.xz), -1e8);
    if (g < -1e7) g = p_eye.y - 1.7;
    p.y = g + pt_range(s, vec2(0.05, top));
  } else {
    // (Born at the top a step's fall high at most, so those born together do not show as a sheet.)
    p.y = fill ? p_eye.y + pt_range(s, vec2(-bottom, top)) : p_eye.y + top - pt_rand(s) * max(-fall, 0.5) * 0.25;
  }
  float life = e_life[e].y > 0.0 ? pt_range(s, e_life[e].xy) : 1e9;
  a = vec4(p, fill && e_life[e].y > 0.0 ? pt_rand(s) * life : 0.0);
  b = vec4(0.0, fall, 0.0, life);
  c = vec4(pt_range(s, e_size[e].xy), pt_range(s, e_size[e].zw), max(pt_range(s, e_life[e].zw), 0.01), float(s & 0xffffu));
  d = vec4(-1e30, pt_range(s, e_shape[e].yz), float(e), fall);
}

void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= uint(p_up.w)) return;
  int e = pt_emitter(i);
  if (e < 0) return;
  float dt = p_right.w;
  vec4 a = g_particles[i * 4u + 0u], b = g_particles[i * 4u + 1u], c = g_particles[i * 4u + 2u], d = g_particles[i * 4u + 3u];
  float shape = e_spawn[e].x;
  if (shape > 1.5 && shape < 2.5) {
    // D434: the bubble. Never spawned by the host: each slot is born once to fill the box, then again at its top.
    // (None shown, as in the rain for the snow's: left as they are, at no cost.)
    if (e_motion[e].x <= 0.0 && b.w > 0.0) return;
    uint s = pt_hash(i * 747796405u ^ floatBitsToUint(p_eye.w) ^ 0x2545f491u);
    // (Not shown, of the share shown: moved, but not swirled.)
    bool shown = float(pt_hash(uint(c.w) * 2654435761u + 7u) >> 8) / 16777216.0 < e_motion[e].x;
    if (b.w <= 0.0) {
      pt_bubble_born(e, s, true, a, b, c, d);
    } else {
      // Its own fall (d.w), the wind's drift (w_drift times the emitter's full speed, AtmosphereKit runtime.md 13: the
      // gusts in it), a flutter side to side and the curl noise's swirl.
      vec3 v = vec3(0.0, d.w, 0.0) + w_drift.xyz * (e_bubble[e].w / c.z);
      if (shown && e_motion[e].y > 0.0) {
        float ph = fract(c.w * 0.618034) * 6.2831853;
        v.xz += vec2(cos(ph), sin(ph)) * (e_motion[e].y * sin(6.2831853 * e_motion[e].z * p_eye.w + ph * 3.0));
      }
      if (shown && e_force[e].z != 0.0) {
        float k = e_motion[e].w > 0.0 ? e_motion[e].w : 0.5;
        v += pt_curl(a.xyz * k + vec3(0.0, p_wind.w, 0.0)) * (e_force[e].z / c.z);
      }
      vec3 p_was = a.xyz;
      a.xyz += v * dt;
      a.w += dt;
      b.xyz = v;
      // D468: what crosses what the view shows near the eye (a roof, a wall, a vehicle, a trunk, a pole) ends there, the
      // blocker map's cover still ending it off the view (p_sun_color.w 1; only what lands under cover, e_fade.z 2 up).
      bool hit = mod(p_sun_color.w, 2.0) > 0.5 && e_fade[e].z > 1.5 && length(a.xyz - p_eye.xyz) < 30.0 &&
                 pt_depth_cross(p_was, a.xyz, max(0.3, 2.0 * length(v) * dt), 30.0) != 0;
      // Wrapped round the box as the eye moves (each stays where it is in the world until the eye leaves it a box
      // behind: then it is taken to the box's far side, at the same height).
      float hw = e_bubble[e].x;
      vec2 rel = a.xz - p_eye.xz;
      if (pt_kit_volume(e)) {
        // (D491: the kit's wrap_around_anchor: one that leaves the cylinder is taken to its far side.)
        vec3 m = pt_kit_middle(e, d.w);
        vec2 q = a.xz - m.xz;
        float l = length(q);
#ifndef OLD_RAIN_CYLINDER_WRAP
        if (hw > 0.0 && l > 3.0 * hw) a.xz = m.xz + q * ((mod(l + hw, 2.0 * hw) - hw) / l);
        else if (l > hw) a.xz = m.xz - q * ((2.0 * hw - l) / l);
#else
        if (l > hw) a.xz = m.xz - q * ((2.0 * hw - l) / l);
#endif
      } else {
        a.xz -= 2.0 * hw * floor((rel + hw) / (2.0 * hw));
      }
      // Landed (on the terrain, or under cover: on what covers the place), fallen out of the bottom, risen out of the
      // top or old: born again at the top.
      float kill = e_fade[e].z;
      bool landed = (mod(kill, 2.0) > 0.5 && a.y < pt_terrain(a.xz)) || (kill > 1.5 && pt_covered(a.xyz));
      bool out_of = a.y < p_eye.y - e_bubble[e].z || a.y > p_eye.y + e_bubble[e].y + 2.0 || a.w >= b.w;
      if (pt_kit_volume(e)) out_of = a.w >= b.w || a.y < p_eye.y - 40.0;  // (D491: its life, as the kit's)
      if (landed || out_of || hit) {
        vec4 c0 = c;
        pt_bubble_born(e, s, false, a, b, c, d);
        c.w = c0.w;  // (the same one: its share shown and its look kept)
      }
    }
    g_particles[i * 4u + 0u] = a; g_particles[i * 4u + 1u] = b; g_particles[i * 4u + 2u] = c; g_particles[i * 4u + 3u] = d;
    return;
  }
  if (pt_spawns(i, e)) {
    uint s = pt_hash(i * 747796405u ^ floatBitsToUint(p_eye.w));
    vec3 pos, n = vec3(0, 1, 0);
    float kill_y = -1e30;
    bool born = true;
    if (shape < 0.5) {  // a box round the eye
      pos = p_eye.xyz + vec3(pt_range(s, vec2(-1, 1)) * e_spawn[e].y, pt_range(s, vec2(-e_spawn[e].w, e_spawn[e].z)),
                             pt_range(s, vec2(-1, 1)) * e_spawn[e].y);
    } else if (shape < 1.5) {  // one of the points: the hot share of them more often
      float count = max(e_spawn[e].z, 1.0);
      float span = (e_spawn[e].w > 0.0 && pt_rand(s) < 0.5) ? max(1.0, floor(count * e_spawn[e].w)) : count;
      uint k = uint(e_spawn[e].y) + min(uint(pt_rand(s) * span), uint(count) - 1u);
      vec4 p0 = g_points[k * 2u], p1 = g_points[k * 2u + 1u];
      float r = sqrt(pt_rand(s)) * e_spawn2[e].x, t = pt_rand(s) * 6.2831853;
      n = length(p1.xyz) > 0.0 ? normalize(p1.xyz) : vec3(0, 1, 0);
      pos = p0.xyz + vec3(cos(t) * r, 0.0, sin(t) * r) + n * e_spawn2[e].y;
      kill_y = p0.w;
    } else if (shape < 3.5) {
      // D435: where the rain lands within e_spawn.y m of the eye (as many a square metre near as far): on what stands
      // there or the terrain, facing up at least e_spawn.w; on puddles only or off them (e_spawn.z 2, 1; 0 either).
      born = false;
      float r = sqrt(pt_rand(s)) * e_spawn[e].y, t = pt_rand(s) * 6.2831853;
      vec2 tex = pt_block_texel(p_eye.xyz + vec3(cos(t) * r, 0.0, sin(t) * r));
      vec4 at;
      if (pt_block_on() && pt_landing(tex, at)) {
        n = pt_landing_normal(tex, at);
        float pud = (e_spawn[e].z > 0.5 || e_bubble[e].z > 1.5) && at.w < 0.5 ? pt_puddle(at.xz) : 0.0;
        bool want = e_spawn[e].z < 0.5 || (e_spawn[e].z < 1.5 ? pud < 0.5 : pud > 0.5);
        if (want && n.y >= e_spawn[e].w) {
          born = true;
          pos = at.xyz + n * e_spawn2[e].y;
          kill_y = at.y - 0.1;
          // D446: its ring, from the same landing (e_bubble.z 1, or 2 only on a puddle; x its final diameter at
          // most (m, from half that), y its life at most (s, from 0.6 of that)).
          if (e_bubble[e].z > 0.5 && (e_bubble[e].z < 1.5 || pud > 0.5)) {
            ivec2 cell = ivec2(floor(at.xz / 0.125)) & ivec2(255);
            float dia = pt_range(s, vec2(0.5, 1.0) * e_bubble[e].x), rl = pt_range(s, vec2(0.6, 1.0) * e_bubble[e].y);
            g_rain_rings[cell.y * 256 + cell.x] = vec4(at.x, at.z, mod(p_eye.w, 4096.0), floor(dia * 1000.0) + min(rl, 0.999));
          }
        }
      }
    } else if (shape > 4.5) {
      // D467: the top edge of an opening the view shows within e_spawn.y m (a few looks for one): its hot spots (the
      // e_spawn.z share) always, the rest an eighth as often, as the eaves'.
      born = false;
      for (int k = 0; k < 8 && !born; ++k) {
        vec2 uv = vec2(pt_rand(s), pt_rand(s));
        vec4 start;
        float hash;
        if (!pt_opening_edge(uv, e_spawn[e].y, start, hash)) continue;
        if (!(hash < e_spawn[e].z || pt_rand(s) < 0.125)) continue;
        born = true;
        pos = start.xyz;
        kill_y = start.w;
      }
    } else {
      // D436: an eave within e_spawn.y m of the eye (a few looks for one): its hot texels (the e_spawn.z share of them)
      // always, the rest an eighth as often (half the drips from a tenth of the edge, as measured); e_spawn.w 1 the hot
      // ones only (a run-off stream), 2 where the drips land (their splashes: up, 1 cm off it).
      born = false;
      float texel = max(w_block_b.z, 1e-3);
      ivec2 t_eye = ivec2(floor(pt_block_texel(p_eye.xyz)));
      // (D466, e_fade.z 1: twice the looks, the drip a fifth of a texel inside the edge, the sea where it lands.)
      bool seen_way = e_fade[e].z > 0.5;
      int looks = seen_way ? 24 : 12;
      for (int k = 0; k < looks && !born && pt_block_on(); ++k) {
        float r = sqrt(pt_rand(s)) * e_spawn[e].y / texel, t = pt_rand(s) * 6.2831853;
        ivec2 t0 = t_eye + ivec2(floor(vec2(cos(t), sin(t)) * r));
        vec4 start;
        float hash;
        if (!pt_eave(t0, pt_hash(s), seen_way, start, hash)) continue;
        if (pt_kept_out(start.xyz - vec3(0.0, 0.05, 0.0))) continue;  // (D475: a fence's, a tree's or a palm's top)
        // D471 (e_fade.z 1 and p_sun_color.w +4): from its lip, as the view shows it; none off a tall side.
        if (seen_way && mod(floor(p_sun_color.w * 0.25), 2.0) > 0.5) {
          // D476 (p_sun_color.w +32): from the edge the view shows, out past it, under its lip.
          if (mod(floor(p_sun_color.w / 32.0), 2.0) > 0.5) {
            vec3 at;
            int got = pt_eave_edge(start.xyz, pt_eave_out, at);
            if (got == 0) continue;
            if (got == 1) start.xyz = at;
          } else {
            float lip;
            int got = pt_eave_lip(start.xyz, lip);
            if (got == 0) continue;
            if (got == 1) start.y = lip;
          }
        }
        bool hot = hash < e_spawn[e].z;
        // (D466, seen: the rest of the edge a third as often as a hot spot, not an eighth: the hut's eave showed a few
        // drips only, run ro5_ro_true.)
        if (e_spawn[e].w > 0.5 && e_spawn[e].w < 1.5 ? !hot : !(hot || pt_rand(s) < (seen_way ? 0.35 : 0.125))) continue;
        born = true;
        if (e_spawn[e].w > 1.5) {
          pos = vec3(start.x, start.w + 0.01, start.z);
          kill_y = start.w - 0.1;
        } else {
          pos = start.xyz;
          kill_y = start.w;
        }
      }
    }
    float life = e_life[e].y > 0.0 ? pt_range(s, e_life[e].xy) : 1e9;
    float ang = pt_rand(s) * 6.2831853, spread = pt_rand(s) * e_vel[e].z;
    vec3 vel = vec3(cos(ang) * spread, pt_range(s, e_vel[e].xy), sin(ang) * spread) + p_wind.xyz * e_vel[e].w;
    if (shape > 2.5 && shape < 3.5) {  // (thrown up along the surface's facing)
      vec3 t1 = normalize(abs(n.y) < 0.99 ? cross(n, vec3(0, 1, 0)) : vec3(1, 0, 0)), t2 = cross(n, t1);
      vel = n * pt_range(s, e_vel[e].xy) + (t1 * cos(ang) + t2 * sin(ang)) * spread;
    }
    if (e_spawn2[e].w > 2.5) vel = n * 1e-3;  // a bolt: still, its way down kept as its velocity
    if (!born) life = 0.0;
    a = vec4(born ? pos : vec3(0.0), 0.0);
    b = vec4(vel, life);
    c = vec4(pt_range(s, e_size[e].xy), pt_range(s, e_size[e].zw), max(pt_range(s, e_life[e].zw), 0.01), float(s & 0xffffu));
    d = vec4(kill_y, pt_range(s, e_shape[e].yz), float(e), 0.0);
  } else if (b.w > 0.0) {
    vec3 v = b.xyz;
    vec3 p_was = a.xyz;
    v.y -= e_force[e].x * dt;
    if (e_force[e].z != 0.0) v += pt_curl(a.xyz * 0.5 + vec3(0.0, p_wind.w, 0.0)) * (e_force[e].z / c.z) * dt;
    vec3 drift = p_wind.xyz * e_vel[e].w;
    v = drift + (v - drift) * exp(-e_force[e].y * dt);
    float sp = length(v);
    if (e_force[e].w > 0.0 && sp > e_force[e].w) v *= e_force[e].w / sp;
    a.xyz += v * dt;
    a.w += dt;
    b.xyz = v;
    float kill = e_spawn2[e].z;
    bool old = a.w >= b.w || a.w > 60.0;  // (60 s: a fall that never meets its height ends)
    bool under = a.y < d.x;
    // D468: a drip off an eave or an opening (e_fade.z 1) ends where it falls into what the view shows (a sill, a deck,
    // a rail) near the eye. (Not out of it: it starts inside the roof's or the lintel's edge.)
    if (mod(p_sun_color.w, 2.0) > 0.5 && shape > 3.5 && e_fade[e].z > 0.5 &&
        pt_depth_cross(p_was, a.xyz, max(0.3, 2.0 * length(v) * dt), 30.0) == 1)
      under = true;
    if ((kill < 0.5 && old) || (kill > 0.5 && kill < 1.5 && (under || a.w > 60.0)) || (kill > 1.5 && (old || under)))
      b.w = 0.0;
  }
  g_particles[i * 4u + 0u] = a; g_particles[i * 4u + 1u] = b; g_particles[i * 4u + 2u] = c; g_particles[i * 4u + 3u] = d;
}
