// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/cloud_ps.glsl: BF1943 NativeXRenderer sky.cpp's kCloudPS (with lib/sky/cloud.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).

void main() {
  // The layer is marched at its own scale (Beachhead's), the eye and the distances taken into it: in the world it is
  // smaller by misc.z, and looks the same from the ground.
  float world_scale = max(misc.z, 1e-3);
  // D295: the world's light probe (world_light.w; Sky::ProbeWorldLight draws 8 x 8 texels so): each texel a place on
  // the sea round the eye (a grid 4 km of the world across, 500 m apart), and how much of the direct light the clouds
  // let through to it (r, along the light as the shadow map takes it, no lower than 7 degrees) and from straight over
  // it (g): 16 steps through the layer each way, the light's own measure as kShadowBlurPS has it.
  if (CV_MAPS && world_light.w > 0.5) {
    vec2 cell = clamp(floor(gl_FragCoord.xy), vec2(0.0), vec2(7.0));
    vec3 at = eye.xyz / world_scale;
    vec3 q = vec3(at.x, 0.0, at.z) + vec3(cell.x - 3.5, 0.0, cell.y - 3.5) * (500.0 / world_scale);
    vec3 l0 = normalize(sun_color.w > 0.5 ? moon_dir.xyz : sun_dir.xyz);
    vec3 l2 = normalize(vec3(l0.x, max(l0.y, 0.12), l0.z));
    float top = cloud.z + cloud.w + 400.0, low = max(cloud.z - 400.0, 0.0);
    float sod = 0.0, vod = 0.0;
    float ds = (top - low) / l2.y / 16.0, dv = (top - low) / 16.0;
    light_fine = 1.0;  // (the heaps too, as the shadow map has them)
    for (int i = 0; i < 16; ++i) {
      float f = float(i) + 0.5;
      vec3 ps = q + l2 * ((low - q.y) / l2.y + f * ds);
      vec3 pv = vec3(q.x, low + f * dv, q.z);
      sod += cloud_density(ps, at, true) * ds;
      vod += cloud_density(pv, at, true) * dv;
    }
    light_fine = 0.0;
    out_color = vec4(exp(-sod * 0.012 * l2.y), exp(-vod * 0.012), 0.0, 1.0);
    out_where = vec4(0.0);
    return;
  }
  // D269: the cloud at the eye (bolt.w's 8; Sky::ProbeCloudAtEye draws one pixel so): its density there and 25 m
  // round it (seven places, the mean), over the clouds' own strength, for the buffeting of a plane in cloud.
  if (CV_MAPS && (int(bolt.w + 0.5) & 8) != 0) {
    vec3 at = eye.xyz / world_scale;
    float sum = cloud_density(at, at, false);
    for (int i = 0; i < 6; ++i) {
      vec3 o = vec3(i == 0 ? 1.0 : i == 1 ? -1.0 : 0.0, i == 2 ? 1.0 : i == 3 ? -1.0 : 0.0, i == 4 ? 1.0 : i == 5 ? -1.0 : 0.0);
      sum += cloud_density(at + o * (25.0 / world_scale), at, false);
    }
    out_color = vec4(clamp(sum / (7.0 * max(drift.w, 1e-3)), 0.0, 1.0), 0.0, 0.0, 1.0);
    out_where = vec4(0.0);
    return;
  }
  // D275: the clouds' shadow map (bolt.w's 16; Sky::DrawCloudShadow): each texel a ray from the layer's top down
  // toward the ground, against the light (no lower than 7 degrees, so the map stays finite at dawn and dusk): where
  // the cloud begins along it (m from the top), its mean density from there to where it ends, and all of it (after
  // three-geospatial's beer shadow maps, Takram, MIT: front depth, mean extinction, optical depth). 24 steps through
  // the shape and its heaps.
  if (CV_MAPS && (int(bolt.w + 0.5) & 16) != 0) {
    vec3 at = eye.xyz / world_scale;
    vec3 l0 = normalize(sun_color.w > 0.5 ? moon_dir.xyz : sun_dir.xyz);
    vec3 l2 = normalize(vec3(l0.x, max(l0.y, 0.12), l0.z));
    float deep = cloud.w + 400.0;
    vec2 xz = shadow_map.xy + (v_uv - 0.5) * shadow_map.z;
    vec3 p0 = vec3(xz.x, cloud.z + deep, xz.y);
    float len = deep / l2.y, sdt = len / 24.0;
    float sod = 0.0, front = -1.0, back = 0.0;
    light_fine = 1.0;
    for (int i = 0; i < 24; ++i) {
      float t = (float(i) + 0.5) * sdt;
      float d = cloud_density(p0 - l2 * t, at, true);
      if (d > 0.002) {
        if (front < 0.0) front = t - 0.5 * sdt;
        back = t + 0.5 * sdt;
        sod += d * sdt;
      }
    }
    light_fine = 0.0;
    out_color = vec4(front < 0.0 ? 1e5 : front, sod / max(back - front, sdt), sod, 1.0);
    out_where = vec4(0.0);
    return;
  }
//@ext sky.cloud_ps.1 begin
  // The texel this fragment marches and its place in the view (0 to 1).
  ivec2 texel = ivec2(gl_FragCoord.xy);
  vec2 uv = v_uv;
//@ext end
  // D291: the sky-light cube's clouds (Sky::DrawSkyCubeClouds, sky_cube.x): each texel a direction of one of the cube's
  // faces (its place in the faces laid side by side), marched from the eye as the view's are, more coarsely (fewer
  // steps, two steps toward the light and the shadow map beyond), each texel's start in its step fixed, not moved
  // from frame to frame (a face is marched again only every few frames: its grain would flicker).
  bool cube = CV_CUBE && sky_cube.x > 0.5;
  vec3 rd = cube ? CubeRay(gl_FragCoord.xy, sky_cube.y) : Ray(uv);
  vec3 cam = eye.xyz / world_scale;
  out_color = vec4(0.0, 0.0, 0.0, 1.0);
  out_where = vec4(0.0);
  float t0, t1;
  bool under = cam.y < cloud.z;
  if ((under && rd.y < -0.02) || !cloud_shell(cam, rd, t0, t1)) return;
  t1 = min(t1, 60000.0);
  float thickness = cloud.w, base_altitude = cloud.z;
  float len_low = t1 - t0;
  if (len_low < 1.0) return;
//@ext sky.cloud_ps.3
  // Long grazing paths get more steps.
  int n = clamp(int(len_low / 150.0), steps, steps * 3);
#ifndef SKY_CUBE_STEPS
#define SKY_CUBE_STEPS 32
#endif
  if (cube) n = clamp(int(len_low / 400.0), SKY_CUBE_STEPS / 2, SKY_CUBE_STEPS);  // (D291)
  float dt = len_low / float(n);
  float near_d = max(cloud_density(cam, cam, true), cloud_density(cam + rd * 40.0, cam, true));
  float inside = smoothstep(0.0, 0.08, near_d);
  float extinction = mix(outside_extinction, interior_extinction, inside);
#ifndef OLD_CLOUD_BODY
  // (D653: fair-weather cloud thinner to the view: at 0.16 a metre of the layer a cloud was opaque within some ten
  // metres of the world, so every edge was cut out and every crumb whole. A storm's as it was.)
  extinction = mix(mix(BODY_EXTINCTION, BODY_EXTINCTION * 2.0, inside), extinction, clamp(storm_b.x, 0.0, 1.0));
#endif
  uint wakes = CV_WAKES && wake_n.x > 0.5 ? wake_mask(cam, rd, world_scale) : 0u;  // D234
  // D307 (the user, 7 Dec 2026: "flying up to the clouds makes the clouds render weirdly"): from near the base, in the
  // layer and over it, a ray's way through the layer runs on to the march's end (60,000 of its units, 20 km at the
  // default size), so its even steps were 300 to 420 units long, and clouds a few hundred units off were cut into slices
  // a step deep (one step at the cloud's density is all but opaque): torn into strips along the steps' shells, the
  // frames' dithered starts never blending them whole. There the steps grow with the distance instead: ALOFT_STEP_NEAR
  // units at the least, ALOFT_STEP_GROW of the way gone, never longer than the even step. Under the layer (the eye more
  // than ALOFT_BELOW units under the base) as before. NXR_SKY_DEFINES=OLD_CLOUD_ALOFT: as before everywhere.
#ifndef ALOFT_BELOW
#define ALOFT_BELOW 450.0
#endif
#ifndef ALOFT_STEP_NEAR
#define ALOFT_STEP_NEAR 30.0
#endif
#ifndef ALOFT_STEP_GROW
#define ALOFT_STEP_GROW 0.03
#endif
#ifndef OLD_CLOUD_ALOFT
  bool aloft = !cube && cam.y > base_altitude - ALOFT_BELOW;
#else
  bool aloft = false;
#endif
  float first_step = aloft ? min(dt, max(ALOFT_STEP_NEAR, t0 * ALOFT_STEP_GROW)) : dt;
  // Each pixel's march starts elsewhere within a step, another place each frame (the golden ratio spreads a pixel's
  // starts evenly over the step): the frames blended (the resolve) smooth the grain away.
//@ext sky.cloud_ps.9 begin
  float t = t0 + (inside > 0.01 ? min(dt, 12.0) * 0.5 : first_step * fract(ign(vec2(texel) + 0.5) + 0.618034 * misc.x));
//@ext end
  float night_amount = sun_color.w;
  bool moon_key = night_amount > 0.5;
  vec3 ls = normalize(moon_key ? moon_dir.xyz : sun_dir.xyz);
  vec3 key_col = moon_key ? moon_light.rgb * 4.5 : sun_color.rgb * sun_dir.w;
  float cos_t = dot(rd, ls);
  vec3 ambient_top = mix(fog_color.rgb, mid_color.rgb, 0.6);
  // D622: the multiple scattering's three phases (below), the ray's own: the same at every sample, worked out once here
  // (they were for each sample in the cloud, six pow()s each).
  float ms_phase[3];
  {
    float oc = 1.0;
    for (int o = 0; o < 3; o++) {
      ms_phase[o] = mix(hg(cos_t, 0.6 * oc), hg(cos_t, -0.25 * oc), 0.3) * 10.0 + 0.5;
      oc *= 0.5;
    }
  }
#if !defined(OLD_CLOUD_STRIPES) && !defined(OLD_CLOUD_LIGHT) && !defined(OLD_SHADE)
  float slant = CloudLightSlant(ls);  // (D652)
#endif
#if !defined(NO_AURORA) && !defined(NO_AURORA_GLOW)
  vec3 aurora_on_clouds = wind_fog_b.w > 0.0 ? aurora_cloud_light(rd, night_amount) : vec3(0.0);  // D665
#endif
  vec3 scatter = vec3(0.0);
  float trans = 1.0, w_all = 0.0, w_t = 0.0, w_tt = 0.0, t_first = -1.0;
  for (int i = 0; i < n * 4 + 16 + (aloft ? 128 : 0); i++) {
    if (t > t1) break;
    vec3 p = cam + rd * t;
    float ray_step = inside > 0.01 && t < 192.0 ? min(dt, 12.0) : aloft ? min(dt, max(ALOFT_STEP_NEAR, t * ALOFT_STEP_GROW)) : dt;  // (D307)
    // (D234: no finer steps near a wake. Steps of 12 m there, all or nothing, drew the reach's edge as a seam, and even
    // eased in by how near the ray passes, clouds marched that finely stood in ribs like contour lines among the soft
    // ones round them (runs wk2 to wk6). The hole is wider now than the march's steps and their start is dithered
    // each frame, so the frames blended find it.)
    column_out = true;  // (D293: this sample's column, for the rain cloud's foot)
    float d = wakes != 0u ? wake_density(p, cam, wakes, world_scale) : cloud_density(p, cam, false);  // (D234)
    column_out = false;
    float col_h = column_h, col_rain = column_rain;
    if (d > 0.002) {
      float rel = altitude(p, cam) - base_altitude;
      // The light's way toward the sun or the moon: five steps of 80 m through the uneroded density.
      // D274 (the user, 30 Nov 2026, of the reference again: "Our clouds still seem so smooth compared to the defined
      // shadows and sparse fluff"): the light's way went through the plain shape, without the heaps or the detail, at
      // 80 m a step: a heap could not shade the one behind it, so a cloud's body was one even tone with a bright rim.
      // Its steps now start short (25, 45, 80, 140, 190 m: to 480 m as before 400) and its nearest three see the
      // heaps, the nearest two the detail too (a coarse level of it); and the cloud is nearly half again as dark to its own light (0.065 for
      // 0.045), so the shade between the lumps is a shade. NXR_SKY_DEFINES=OLD_SHADE: as before D274.
      float od = 0.0, prev = 0.0;
      // D292 (the upgrade list's fifth step, 2 Dec 2026: "cloud light cache"): past the nearest steps (CLOUD_LIGHT_NEAR,
      // 2: 25 and 70 m, which see the lumps and their detail), what lies toward the light is read from the clouds' light
      // cache, one look up, where the far steps (150, 290 and 480 m) and the shadow map were four. Out of its reach,
      // and in the band where it gives way, those as before (far_w their share). NXR_SKY_DEFINES=OLD_CLOUD_LIGHT: none
      // of the cache (nor is it made).
      float far_w = 1.0, od_far = 0.0, od_cache = 0.0;
#if !defined(OLD_CLOUD_SUNLIGHT) && !defined(OLD_SHADE) && CLOUD_LIGHT_NEAR >= 2
      float d25 = d, d70 = d;
#endif
      if (cube) {  // D291: the cube's: the first 480 m in two steps of the plain shape
        od = (cloud_density(p + ls * 120.0, cam, true) + cloud_density(p + ls * 360.0, cam, true)) * 240.0;
      } else {
#ifndef OLD_SHADE
#ifndef OLD_CLOUD_LIGHT
      if ((int(cloud_light.x + 0.5) & 1) != 0)
        far_w = 1.0 - CloudLightRead(p, ls, light_step_at(CLOUD_LIGHT_NEAR) + CLOUD_LIGHT_BIAS, od_cache);
#ifndef OLD_CLOUD_STRIPES
      if (far_w < 1.0 && slant > 0.0) {  // D652: no stripes under a low sun
        float at0 = light_step_at(CLOUD_LIGHT_NEAR) + CLOUD_LIGHT_BIAS, gap;
        float jit = fract(ign(vec2(texel) + 0.5 + 5.588238 * float(i & 63)) + 0.618034 * misc.x);
        float next = CloudLightNext(p, ls, at0, jit, gap);
        vec3 l2 = normalize(vec3(ls.x, max(ls.y, 0.12), ls.z));
        light_fine = 1.0;  // (as the cache is made)
        for (int g = 0; g < 2; ++g)
          next += cloud_density(p + l2 * (at0 + gap * 0.5 * (float(g) + fract(jit + 0.5 * float(g)))), cam, true) * gap * 0.5;
        light_fine = 0.0;
        od_cache = mix(od_cache, next, slant);
      }
#endif
#endif
      for (int j = 1; j <= CLOUD_LIGHT_NEAR; j++) {
        float dj = light_step_at(j);
        light_fine = j <= 2 ? 2.0 : j == 3 ? 1.0 : 0.0;
        float dd = cloud_density(p + ls * dj, cam, true);
#if !defined(OLD_CLOUD_SUNLIGHT) && !defined(OLD_SHADE) && CLOUD_LIGHT_NEAR >= 2
        if (j == 1) d25 = dd;
        if (j == 2) d70 = dd;
#endif
        od += dd * (dj - prev);
        if (j == CLOUD_LIGHT_NEAR) od_cache += dd * CLOUD_LIGHT_BIAS;  // (the cache read that much further on)
        prev = dj;
      }
      if (far_w > 0.0) {
        for (int j = CLOUD_LIGHT_NEAR + 1; j <= light_steps; j++) {
          float dj = light_step_at(j);
          light_fine = j <= 2 ? 2.0 : j == 3 ? 1.0 : 0.0;
          od_far += cloud_density(p + ls * dj, cam, true) * (dj - prev);
          prev = dj;
        }
      }
      light_fine = 0.0;
#else
      for (int j = 1; j <= light_steps; j++) {
        float dj = 80.0 * float(j);
        od += cloud_density(p + ls * dj, cam, true) * (dj - prev);
        prev = dj;
      }
#endif
      }
      // The eroded density a short way toward the light: where it drops, this billow faces the light. (D291: the
      // cube's texels are degrees wide: no billow shows in one, and it is not read for them.)
#if !defined(OLD_CLOUD_SUNLIGHT) && !defined(OLD_SHADE) && CLOUD_LIGHT_NEAR >= 2
      // D651: the density 50 m toward the light, between the two samples just taken at 25 and 70 m (they have the heaps
      // and the detail too, only from coarser levels of the noise, which keep its mean), in place of a third full read.
      float d_sun = cube ? d : mix(d25, d70, (50.0 - 25.0) / (70.0 - 25.0));
#else
      float d_sun = cube ? d : cloud_density(p + ls * 50.0, cam, false);
#endif
      float facing = clamp(0.5 + (d - d_sun) / max(d, 0.12) * 0.5, 0.0, 1.0);
      // D275: the cloud beyond those 480 m, from the shadow map: what lies between there and the layer's top along
      // the light's way (the map's mean density over as much of that as is past where its cloud begins, no more
      // than all it holds). So a tall cloud's foot is in its own top's shade, and a cloud in another's. None beyond
      // the map's edge (it fades out over its last 4%). NXR_SKY_DEFINES=NO_CLOUD_SHADOW: without.
#ifndef NO_CLOUD_SHADOW
      if (shadow_map.w > 0.5 && far_w > 0.0) {  // (D292: not where the light cache has it all)
        vec3 l2 = normalize(vec3(ls.x, max(ls.y, 0.12), ls.z));
        float to_top = (base_altitude + thickness + 400.0 - altitude(p, cam)) / l2.y;
        vec2 suv = ((p + l2 * to_top).xz - shadow_map.xy) / shadow_map.z + 0.5;
        vec2 edge = min(suv, 1.0 - suv);
        float in_map = smoothstep(0.0, 0.04, min(edge.x, edge.y));
        if (in_map > 0.0) {
          vec4 sm = textureLod(cloudShadowTex, suv, 0.0);
          od_far += min(sm.b, sm.g * max(to_top - 480.0 - sm.r, 0.0)) * in_map;
        }
      }
#endif
      od += od_far * far_w + od_cache * (1.0 - far_w);  // (D292)
#ifndef OLD_SHADE
      float od_l = od * 0.065;
#else
      float od_l = od * 0.09 * 0.5;
#endif
      float powder = 1.0 - exp(-od_l * 2.0);
      float h = clamp(rel / thickness, 0.0, 1.0);
      // (D272: the feet darker again, 0.34, now that the ground's light, D270, is on them: the sunlit heaps stand
      // out from the shaded ones.)
      // D273 (the user, 30 Nov 2026: "Tune clouds more"; the reference's clouds are white where the sun is on them and
      // blue-grey in their shade, ours one tone, at a low sun all of them the horizon's pink): a cloud's shaded side is
      // lit by the sky above it, not by the haze at the horizon: its ambient from the sky's upper colours (the zenith's
      // and the middle's), a little of the fog's toward the top. NXR_SKY_DEFINES=OLD_LIGHT: as before D273.
#if !defined(OLD_CLOUDS) && !defined(OLD_LOOK) && !defined(OLD_LIGHT)
      vec3 sky_shade = mix(mid_color.rgb, zenith_color.rgb, 0.55);
      vec3 amb = mix(sky_shade * 0.5 + fog_color.rgb * 0.08, sky_shade * 0.85 + fog_color.rgb * 0.25, h * h) * 1.1;
#elif !defined(OLD_CLOUDS) && !defined(OLD_LOOK)
      vec3 amb = mix(fog_color.rgb * 0.34, ambient_top, h * h) * 1.1;
#else
      vec3 amb = mix(fog_color.rgb * 0.45, ambient_top, h * h) * 1.1;  // (Beachhead: 0.16 and 0.75; seen from the ground the bases were heavy)
#endif
      // Multiple scattering in three octaves: each sees less extinction and a flatter phase.
      float ms = 0.0, oa = 1.0, ob = 1.0;
      for (int o = 0; o < 3; o++) {
        ms += ob * exp(-od_l * oa) * ms_phase[o];
        oa *= 0.4;
        ob *= 0.5;
      }
#if !defined(OLD_CLOUDS) && !defined(OLD_LOOK)
      float surface = mix(0.4, 1.55, facing);  // (D272: a billow's lit side against its shaded one)
#else
      float surface = mix(0.5, 1.35, facing);
#endif
#if !defined(OLD_CLOUDS) && !defined(OLD_LOOK) && !defined(OLD_LIGHT)
      vec3 sun_part = key_col * ms * mix(1.0, powder, 0.45) * 0.95 * surface;  // (D273: 0.8 before)
#else
      vec3 sun_part = key_col * ms * mix(1.0, powder, 0.45) * 0.8 * surface;
#endif
      vec3 light = sun_part + amb + moon_light.rgb * (0.4 + 0.6 * h);
#if !defined(NO_AURORA) && !defined(NO_AURORA_GLOW)
      light += (0.35 + 0.4 * h) * aurora_on_clouds;  // chosen
#endif
      // D270: the light the ground sends back up (after three-geospatial's ground bounce, Takram, MIT; theirs marches
      // down to the ground, this takes the height in the layer for it): the sun on the sea and the land between the
      // clouds' shadows (less of it the more the sky is covered) and the sky's own, a third of it returned, on the
      // clouds' feet: none from half way up. The bases of fair-weather clouds are less heavy and take the hour's
      // colour. Before the storm's darkening, which takes it with the rest. NXR_SKY_DEFINES=OLD_CLOUDS: none.
#ifndef OLD_CLOUDS
      {
        float foot = 1.0 - smoothstep(0.0, 0.5, h);
        // (D297: the sky's cover as seen, the deck's too: from 55% set the cumulus give their cover to it.)
        vec3 ground = key_col * max(ls.y, 0.0) * (1.0 - 0.75 * max(cloud.x, cloud_deck.x)) + fog_color.rgb * 0.5;
        light += ground * (0.3 * 0.28) * foot * foot;
      }
#endif
      // Thin wisps warm white, dense cores blue-grey.
      float dn = smoothstep(0.15, 1.0, d / max(drift.w, 1e-3));
#if !defined(OLD_CLOUDS) && !defined(OLD_LOOK) && !defined(OLD_LIGHT)
      // (D273: the blue-grey of a dense core on its shade only; the sun's own light on it stays the sun's colour: the
      // tint over both greyed the lit sides of the thick clouds, the very ones that should be brightest.)
//@ext sky.cloud_ps.5 begin
      light = sun_part * mix(vec3(1.0), vec3(1.0, 0.97, 0.91), 0.8 * (1.0 - dn)) +
              (light - sun_part) * mix(vec3(1.0), mix(vec3(1.0, 0.97, 0.91), vec3(0.6, 0.66, 0.76), dn), 0.8);
//@ext end
#else
//@ext sky.cloud_ps.6 begin
      light *= mix(vec3(1.0), mix(vec3(1.0, 0.97, 0.91), vec3(0.6, 0.66, 0.76), dn), 0.8);
//@ext end
#endif
      // D223: the storm's clouds dark, nearly black, blue-grey (the user, 19 Nov 2026: "Storm clouds should look dark,
      // almost black/blue/grey"): where the storm is strong (its strength there, 0.35 to 0.85), the denser the darker,
      // down to about a third of the light, the bases the darkest.
      float st = storm_look(p.xz * world_scale, storm_a, storm_b);  // (D226: the bands' look)
      float dark = smoothstep(0.35, 0.85, st) * (0.45 + 0.55 * dn) * (1.0 - 0.35 * h);
      // (D234: dark under and inside, where the deck hides the sun; its sunlit top white, as a hurricane is from above:
      // darkened through its whole depth it was a grey disc sunk in the white cloud round it, run st_form1.)
      dark *= smoothstep(15.0, 150.0, od);
//@ext sky.cloud_ps.7 begin
      vec3 keep = mix(vec3(1.0), vec3(0.2, 0.235, 0.3), dark * 0.85);
//@ext end
#ifndef OLD_RAIN_BASE
      // D293 (the user, 3 Dec 2026: "Storm/rain clouds should also have darker/blacker shading on their lower portions
      // to make them distinct from higher and other clouds that aren't stormy"): a raining column (cloud_density: the
      // storm's cloud, and with rain in the weather the deepest columns) is dark at its foot, slate to nearly black,
      // the light of its whole depth held back over it; the darker the denser, the lowest third of it darkest (seen
      // from below, the foot's thin cloud lets the next third through), none from 85% of the way up, so its tops stay
      // lit; beside it a shallower fair cumulus keeps its own grey foot. The darker of this and the storm's own
      // darkening (D223) is taken. NXR_SKY_DEFINES=OLD_RAIN_BASE: without; NXR_RAIN_BASE_DARK, NXR_RAIN_BASE_AB.
      if (col_rain > 0.0 && col_h >= 0.0) {
        float foot_dark = col_rain * (1.0 - smoothstep(0.3, 0.85, col_h)) * (0.8 + 0.2 * dn);
        keep = min(keep, mix(vec3(1.0), vec3(0.05, 0.058, 0.072), foot_dark * rain_cloud.y));
      }
#endif
      light *= keep;
      // The lightning: a light inside the layer, in the bolt's colour (D223: "Lightning should light up clouds with its
      // color, and illuminate them from inside"): a wide glow and a bright core round where it flashes, stronger in the
      // denser cloud, which it fills. After the storm's darkening, so the dark clouds light up.
      if (CV_FLASH && flash.w > 0.0) {
        vec3 dp = p - flash.xyz / world_scale;
        float r2 = dot(dp, dp);
        // (Softer and wider than first tried: a bright core 240 across lit a ball the flat base and top of an even deck
        // cut into a rounded box, run stypeb1. The cloud's own density now shapes it: its billows lit, its thin parts
        // less.)
        float glow = 14.0 / (1.0 + r2 / (900.0 * 900.0)) + 20.0 * exp(-r2 / (520.0 * 520.0));
//@ext sky.cloud_ps.8 begin
        light += vec3(0.64, 0.7, 1.0) * flash.w * glow * (0.25 + 1.1 * dn);
//@ext end
      }
      float a = exp(-d * extinction * ray_step);
      float w = trans * (1.0 - a);
      scatter += light * w;
      w_all += w;
      w_t += w * t;
      w_tt += w * t * t * 1e-6;
      if (t_first < 0.0) t_first = max(t - ray_step, t0);
      trans *= a;
      if (trans < 0.01) break;
    }
    t += ray_step;
  }
  // Far clouds fade into the haze.
  float t_eff = w_t / max(w_all, 1e-4);
  float haze = 1.0 - exp(-t_eff / (max_distance * 0.45));
  scatter = mix(scatter, fog_color.rgb * (1.0 - trans), haze);
  // Toward the horizon the far clouds thin out into the haze (they stood on it as a dark band: run sky10).
  // (Only from under the layer: in it and over it the clouds are all around and below.)
  // (D307: whole from 150 units under the base, from ALOFT_BELOW under it on: from the base's last 150 units a cloud
  // just over the base a kilometre off lies under 4 degrees up, and from 20 m under it a third of it was thinned away.)
#ifndef OLD_CLOUD_ALOFT
  float low = mix(smoothstep(0.0, 0.07, rd.y), 1.0, smoothstep(cloud.z - ALOFT_BELOW, cloud.z - 150.0, cam.y));
#else
  float low = mix(smoothstep(0.0, 0.07, rd.y), 1.0, smoothstep(cloud.z - 150.0, cloud.z, cam.y));
#endif
  out_color = vec4(scatter * low, mix(1.0, trans, low));
  if (wake_n.y > 0.5 && wakes != 0u) out_color.r += 0.4;  // (D234, NXR_WAKE_DEBUG=1: the rays that pass near a wake)
  // D292 (NXR_CLOUD_LIGHT_AB, a developer's): whether the light cache is read now, in the top left corner: green it
  // is, red the march's own steps.
  if ((int(cloud_light.x + 0.5) & 2) != 0 && !cube && texel.x < 8 && texel.y < 8)
    out_color = vec4((int(cloud_light.x + 0.5) & 1) != 0 ? vec3(0.0, 4.0, 0.0) : vec3(4.0, 0.0, 0.0), 0.0);
  // D293 (NXR_RAIN_BASE_AB, a developer's): whether the rain cloud's dark foot is on now: blue it is, yellow not.
  if (rain_cloud.z > 0.5 && !cube && texel.x >= 8 && texel.x < 16 && texel.y < 8)
    out_color = vec4(rain_cloud.z > 1.5 ? vec3(0.0, 0.0, 4.0) : vec3(4.0, 4.0, 0.0), 0.0);
  // D297 (NXR_CLOUD_TYPES_AB, a developer's): whether the cloud types are on now: cyan they are, magenta not.
  if (cloud_kinds.z > 0.5 && !cube && texel.x >= 56 && texel.x < 64 && texel.y < 8)
    out_color = vec4(cloud_kinds.z > 1.5 ? vec3(0.0, 4.0, 4.0) : vec3(4.0, 0.0, 4.0), 0.0);
  // Where the cloud lies along the ray, in the world's kilometres: its mean distance, half its extent (a slab's, from
  // its spread) and its beginning; each times how much cloud there is, so that blending them stays right.
  float mean_km = t_eff * 1e-3;
  float half_km = sqrt(max(w_tt / max(w_all, 1e-4) - mean_km * mean_km, 0.0)) * 1.73 + dt * 0.5e-3;
  out_where = vec4(mean_km * world_scale, half_km * world_scale, 1.0, max(t_first, 0.0) * 1e-3 * world_scale) * w_all;
}
