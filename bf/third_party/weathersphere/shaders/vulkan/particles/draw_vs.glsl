// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/particles/draw_vs.glsl: six vertices a slot, a quad facing the eye (a streak along its velocity where the
// emitter stretches it; D435: or lying flat, facing up). Slots with nothing alive in them are put off the screen.
// D434: the new shapes' (e_spawn.x 2 and up) only the share of their slots e_motion.x shown, faded near the eye
// (e_fade.xy), and never drawn thinner than about a pixel: past that, fainter instead (as many drops seen far off).

layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_look;   // alpha, the eye's distance (m), the flipbook cell, its look (e_fade.w)
layout(location = 2) flat out int v_emitter;
layout(location = 3) out vec4 v_world;  // the world (xyz), the share of its life (w)
void main() {
  uint i = uint(gl_VertexIndex) / 6u, corner = uint(gl_VertexIndex) % 6u;
  vec4 a = g_particles[i * 4u + 0u], b = g_particles[i * 4u + 1u], c = g_particles[i * 4u + 2u], d = g_particles[i * 4u + 3u];
  int e = int(d.z);
  gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
  v_uv = vec2(0.0); v_look = vec4(0.0); v_emitter = 0;
  if (b.w <= 0.0 || a.w >= b.w || e < 0 || e >= int(p_screen.w)) return;
  vec3 to_eye = p_eye.xyz - a.xyz;
  float dist = length(to_eye);
  if (e_draw[e].x > 0.0 && dist > e_draw[e].x) return;
  float t = clamp(a.w / min(b.w, 1e8), 0.0, 1.0);
  float size = c.x * mix(e_grow[e].x, e_grow[e].y, t);
  float alpha = c.y;
  // D492 (p_sun_color.w +2048): a snowflake's alpha rises with its distance as measured (0.108 within 2 m to 0.292 at 20
  // to 30 m, the emitter's alpha the median's at 10 m).
  if (mod(floor(p_sun_color.w / 2048.0), 2.0) > 0.5 && abs(e_look[e].w - 4.0) < 0.5 && e_spawn[e].x > 1.5 &&
      e_spawn[e].x < 2.5)
    alpha *= (0.108 + 0.184 * smoothstep(1.0, 25.0, dist)) / 0.2;
  // D540 (p_snow_fog.w +8; the owner: "the snow particles still look transparent"): a falling flake's own alpha 1, not
  // the measured 0.05 near to 0.15 far (Snow Sprite Alpha 0.5 x the ramp): its core opaque (draw_ps.glsl); fainter only
  // by its share of a pixel and the counts' thinning below.
  if (mod(floor(p_snow_fog.w * 0.125), 2.0) > 0.5 && abs(e_look[e].w - 4.0) < 0.5 && e_spawn[e].x > 1.5 &&
      e_spawn[e].x < 2.5)
    alpha = 1.0;
  // D511 (p_snow_fog.w +2; the owner: "Snow still looks see-through transparent and bright"): a flake shown by its
  // distance as the reference data's counts on the screen say (renderer.cpp: about 29 to 36 a cubic metre within 4.2 m,
  // 15 to 13.5 at 6 to 8.4 m, 0.4 past 9.6 m to 30 m), the near box's 36 and the far box's 0.45 a cubic metre thinned
  // to it by each flake's own number, faded in over a twentieth of the share so none pops.
  bool snow_count = mod(floor(p_snow_fog.w * 0.5), 2.0) > 0.5 && abs(e_look[e].w - 4.0) < 0.5 && e_spawn[e].x > 1.5 &&
                    e_spawn[e].x < 2.5;
  if (snow_count) {
    float rho = dist < 4.2 ? mix(29.0, 36.0, dist / 4.2)
              : dist < 6.0 ? mix(36.0, 15.0, (dist - 4.2) / 1.8)
              : dist < 8.4 ? mix(15.0, 13.5, (dist - 6.0) / 2.4)
              : dist < 9.6 ? mix(13.5, 0.4, (dist - 8.4) / 1.2) : (dist <= 30.0 ? 0.4 : 0.0);
    float far_t = smoothstep(8.4, 9.6, dist);
    bool near_box = e_bubble[e].x < 12.0;
    float share = near_box ? rho * (1.0 - far_t) / 36.0 : (dist <= 30.0 ? 0.4 * far_t : 0.0) / 0.45;
    float h2 = float(pt_hash(uint(c.w) * 2246822519u + 3u) >> 8) / 16777216.0;
#ifndef OLD_SNOW_ZERO_SHARE
    // D648: none at all where the snow has no share (the soft edge let one in eighty through, faint).
    alpha *= share > 0.0 ? clamp((share - h2) / 0.05 + 0.5, 0.0, 1.0) : 0.0;
#else
    alpha *= clamp((share - h2) / 0.05 + 0.5, 0.0, 1.0);
#endif
    if (alpha <= 1e-4) return;
  }
  bool bolt = e_spawn2[e].w > 2.5;
  if (bolt) { float k = pt_bolt_curve(t); alpha *= k * k * k; }
  if (e_grow[e].z > 0.0) alpha *= clamp(t / e_grow[e].z, 0.0, 1.0);
  if (e_grow[e].w > 0.0) alpha *= clamp((1.0 - t) / e_grow[e].w, 0.0, 1.0);
  vec2 q = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1))[corner];
  vec3 side, along;
  float half_w = 0.5 * size * e_draw[e].z, half_l;
  float speed = length(b.xyz);
  bool newer = e_spawn[e].x > 1.5;
  float look = newer ? e_fade[e].w : 0.0;
  if (newer) {
    float h = float(pt_hash(uint(c.w) * 2654435761u + 7u) >> 8) / 16777216.0;
    if (h >= e_motion[e].x) return;
    if (e_fade[e].y > 0.0) alpha *= smoothstep(e_fade[e].x, e_fade[e].y, dist);
    if (alpha <= 1e-4) return;
  }
  if (look > 0.5 && look < 2.5) {  // lying flat, turned by its own number
    float r = fract(c.w * 0.618034) * 6.2831853;
    side = vec3(cos(r), 0.0, sin(r));
    along = vec3(-sin(r), 0.0, cos(r));
    half_l = half_w;
  } else if (e_shape[e].w > 0.0 && speed > 1e-4) {
    along = b.xyz / speed;
    vec3 s = cross(along, to_eye);
    side = length(s) > 1e-6 ? normalize(s) : p_right.xyz;
    half_l = 0.5 * size * (e_shape[e].x + clamp(speed / e_shape[e].w, 0.0, 1.0) * d.y);
    // D511: the measured stretch, its width plus 0.020 s of its speed (a blizzard's 2.5 cm + 0.02 x 6.6 m/s: 16 cm).
    if (snow_count) half_l = 0.5 * (2.0 * half_w + 0.020 * speed);
    // D538 (p_snow_fog.w +4): the same measured stretch with the measured look, the counts as they are. D492's 1 + 1 to
    // 12 sizes at 7 m/s drew some flakes 13 times as long as wide: long streaks that showed only against the sky.
    if (mod(floor(p_snow_fog.w * 0.25), 2.0) > 0.5 && abs(e_look[e].w - 4.0) < 0.5 && e_spawn[e].x > 1.5 &&
        e_spawn[e].x < 2.5)
      half_l = 0.5 * (2.0 * half_w + 0.020 * speed);
  } else {
    side = p_right.xyz; along = p_up.xyz; half_l = half_w;
  }
  // D483 (p_sun_color.w +256; the owner: "The sprite crown of the impact splash looks either rotated 90-degrees to the
  // right, or in a direction other than splashing away from the direction of impact"): a crown (a landing's flipbook,
  // spawn shape 3) stands on the surface it hit: its up the world's up (the ground's and the deck's normal), turned to
  // the eye only about that axis, its foot a quarter of its height under the surface; mirrored left to right at
  // random, never turned. Seen from steeply above it fades out (its spot and ring stay): a crown is not seen side on
  // from there.
  bool crown_up = newer && e_spawn[e].x > 2.5 && e_spawn[e].x < 3.5 && e_look[e].z > 1.5 && e_shape[e].w <= 0.0 &&
                  mod(floor(p_sun_color.w / 256.0), 2.0) > 0.5;
  if (crown_up) {
    along = vec3(0.0, 1.0, 0.0);
    vec3 s = cross(along, to_eye);
    side = length(s) > 1e-4 * max(dist, 1e-3) ? normalize(s) : p_right.xyz;
    if (fract(c.w * 0.381966) > 0.5) side = -side;
    alpha *= smoothstep(0.2, 0.5, length(s) / max(dist, 1e-3));
    if (alpha <= 1e-4) return;
  }
  vec3 centre = bolt ? a.xyz + along * half_l : a.xyz;  // a bolt hangs from its point
  if (crown_up) centre += along * (0.5 * half_l);  // (D483: its foot a quarter of its height under the surface)
  mat4 vp = mat4(p_view_proj[0], p_view_proj[1], p_view_proj[2], p_view_proj[3]);
  if (newer && look < 0.5) {
    // (A pixel's width here: how far the view's up moves a point on the screen.)
    vec4 c0 = vp * vec4(centre, 1.0), c1 = vp * vec4(centre + p_up.xyz, 1.0);
    float px_m = abs(c1.y / max(c1.w, 1e-4) - c0.y / max(c0.w, 1e-4)) * 0.5 * p_screen.y;
    // (A streak at least a pixel wide, as faint as the square root of its share of it: a drop's 4 mm is a fraction of
    // a pixel past a few metres, and its coverage alone left the rain unseen, though a real one shows bright on a
    // camera's frame; a flake or droplet at least 1.2 pixels across, by its share of the area.)
    bool streak = e_shape[e].w > 0.0 && speed > 1e-4;
    // (D443: a splash's crown, a flipbook, at least 1.6 pixels of a 1080-line view each side, as many more on a taller
    // view: the same share of the view at 1080p and 1440p, seen at play's distances; as faint as the square root of
    // its share of that area. The measured 3 to 12 cm alone was a few pixels for a tenth of a second, unseen.)
    bool crown = !streak && e_look[e].z > 1.5;
    // (D454: a crisp splash (a landing's, e_bubble.w 2), crown or droplet, one floor: half a pixel wide, as faint as
    // the square root of its share, so the crowns and their droplets keep their relative size at every distance.)
    bool crisp = e_spawn[e].x > 2.5 && e_spawn[e].x < 3.5 && e_bubble[e].w > 1.5;
    float least = (streak || crisp ? 0.5 : crown ? max(0.6, 1.6 * p_screen.y / 1080.0) : 0.6) / max(px_m, 1e-4);
    if (half_w < least) {
      // (D511: a snowflake under a pixel wide as faint as its share of it, as the reference data rasterises one: its
      // light on the screen kept, not raised by the square root.)
      alpha *= snow_count ? half_w / least
             : streak || crisp ? sqrt(half_w / least) : crown ? half_w / least : (half_w * half_w) / (least * least);
      if (!streak) half_l = least;
      half_w = least;
    }
  }
  // D459: a crown that throws its own droplets (a landing's, e_bubble.w 3) on a quad twice its size: they fly out
  // round it (draw_ps.glsl).
  bool own_drops = e_spawn[e].x > 2.5 && e_spawn[e].x < 3.5 && e_bubble[e].w > 2.5 && e_look[e].z > 1.5;
  if (own_drops) half_w *= 2.0, half_l *= 2.0;
  // D472 (p_sun_color.w +8; the owner: "Lightning should also be in-world, not screen-space"): a bolt turned to the eye
  // about its own world axis at each of its ends (an axial billboard: its side across both its way down and the way
  // to the eye from that end), so a 750 m bolt near the eye keeps its width along it and never swings with the view.
  bool bolt_world = bolt && mod(floor(p_sun_color.w * 0.125), 2.0) > 0.5;
  if (bolt_world) {
    vec3 end_at = centre + along * (q.y * half_l);
    vec3 s = cross(along, p_eye.xyz - end_at);
    if (length(s) > 1e-6) side = normalize(s);
  }
  vec3 w = centre + side * (q.x * half_w) + along * (q.y * half_l);
  gl_Position = vp * vec4(w, 1.0);
  // D469 (p_sun_color.w +2; the owner, of drips seen looking down at the carrier's deck: "the run-offs look on-screen
  // from this angle"): a streak drawn between its two ends as the view shows them (each projected), as wide in pixels
  // as its width at its middle, and seen end on (its ends nearer each other on the screen than it is wide) a round
  // drop: falling things looked down on shorten toward the point below the eye. (Before: a quad in the world along the
  // velocity, turned to the eye; its near end, close by, spread over the view.)
  if (mod(floor(p_sun_color.w * 0.5), 2.0) > 0.5 && e_shape[e].w > 0.0 && speed > 1e-4 && look < 0.5 && !bolt) {
    vec4 ch = vp * vec4(centre + along * half_l, 1.0), ct = vp * vec4(centre - along * half_l, 1.0);
    vec4 cc = vp * vec4(centre, 1.0), cu = vp * vec4(centre + p_up.xyz, 1.0);
    if (ch.w > 0.05 && ct.w > 0.05 && cc.w > 0.05) {
      vec2 half_px = 0.5 * p_screen.xy;
      vec2 h = ch.xy / ch.w * half_px, tl = ct.xy / ct.w * half_px;
      float px_per_m = length(cu.xy / max(cu.w, 1e-4) * half_px - cc.xy / cc.w * half_px);
      float hw = half_w * px_per_m;
      vec2 dvec = h - tl;
      float len = length(dvec);
      vec2 dir = len > 1e-3 ? dvec / len : vec2(0.0, 1.0);
      vec2 perp = vec2(-dir.y, dir.x);
      bool round_drop = 0.5 * len < hw;
      vec4 base = round_drop ? cc : (q.y > 0.0 ? ch : ct);
      vec2 off = perp * (q.x * hw) + (round_drop ? dir * (q.y * hw) : vec2(0.0));
      gl_Position = base + vec4(off / half_px * base.w, 0.0, 0.0);
      w = centre + along * (round_drop ? 0.0 : q.y * half_l);
    }
  }
  float frames = e_look[e].z;
  float cell = frames > 0.0 ? min(floor(t * frames), frames - 1.0) : float(uint(c.w) % uint(max(e_look[e].x * e_look[e].y, 1.0)));
  v_uv = q * 0.5 + 0.5;
  v_uv.y = 1.0 - v_uv.y;
  v_look = vec4(alpha, dist, cell, look);
  if (own_drops) v_look.z = cell + 0.5 * fract(c.w * 0.618034);  // (D459: its own number in the fraction)
  // (D435: the new shapes' depth against the scene's the view's own, along its axis, not the eye's distance: a wet spot
  // lies 2 cm over the ground, and off the view's middle the distance is the longer by a good share.)
  if (newer) v_look.y = gl_Position.w;
  v_emitter = e;
  v_world = vec4(w, t);
  if (bolt) v_look.z = c.w;  // its own random number
  // (D472: its depth against the scene's each pixel's own, along the view's axis, as the newer shapes': a hill or a
  // roof in front hides the part of it behind, and its foot goes into the ground. Before: one distance, to its top.)
  if (bolt_world) v_look.y = gl_Position.w;
}
