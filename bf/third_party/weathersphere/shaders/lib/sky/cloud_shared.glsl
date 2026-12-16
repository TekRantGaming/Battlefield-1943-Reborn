// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// lib/sky/cloud_shared.glsl: BF1943 NativeXRenderer sky.cpp's kCloudShared:
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).


const float PI = 3.14159265;
const float PLANET_R = 6360000.0;
// (D272: the shape 4.5 km to its tile, 9 km before: the clouds are what this noise makes of the cover, and at 9 km
// its billows, and so the clouds, were masses of several kilometres whatever the cover map held; three-geospatial's
// is 3.3 km. NXR_SKY_DEFINES=OLD_LOOK or OLD_CLOUDS: 9 km.)
#if !defined(OLD_CLOUDS) && !defined(OLD_LOOK)
const float shape_scale = 4500.0;
#else
const float shape_scale = 9000.0;
#endif
const float detail_scale = 1400.0;
const float weather_scale = 40000.0;
const float max_distance = 30000.0;
const float interior_extinction = 0.60;
const float outside_extinction = 0.16;
const int steps = 48;
const int light_steps = 5;

vec2 sphere_hits(vec3 ro, vec3 rd, float r) {
  vec3 c = vec3(ro.x, -PLANET_R, ro.z);
  vec3 oc = ro - c;
  float b = dot(oc, rd);
  float q = dot(oc, oc) - r * r;
  float h = b * b - q;
  if (h < 0.0) return vec2(-1.0);
  h = sqrt(h);
  return vec2(-b - h, -b + h);
}
float altitude(vec3 p, vec3 cam) { return length(p - vec3(cam.x, -PLANET_R, cam.z)) - PLANET_R; }
float remap(float v, float lo, float hi, float a, float b) { return a + (clamp(v, lo, hi) - lo) / max(hi - lo, 1e-5) * (b - a); }
float height_gradient(float h, float ctype) {
  float stratus = smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(0.15, 0.3, h));
  float cumulus = smoothstep(0.0, 0.04, h) * (1.0 - smoothstep(0.35, 0.9, h));
  float cb = smoothstep(0.0, 0.1, h) * (1.0 - smoothstep(0.85, 1.0, h));
  return ctype < 0.5 ? mix(stratus, cumulus, ctype * 2.0) : mix(cumulus, cb, ctype * 2.0 - 1.0);
}
// The fair-weather deck in three altitude bands, each with its own pattern: clouds above and below each other.
float layer_amount(float cov, float thick) {
  return smoothstep(900.0, 1200.0, thick) * (1.0 - smoothstep(1600.0, 2200.0, thick)) * (1.0 - smoothstep(0.7, 0.95, cov));
}
// D294: the cover set (cloud.x, with the weather's) to the amount of cloud the density's threshold is cut at. With
// D293's big, low clouds 50% from the deck was a grey deck with a few gaps; measured all round, the upper sky was nine
// tenths cloud at 50% set (and was before D293 too). The setting is to mean about "this share of the sky is cloud as
// seen from the ground": the same to 30%, less cloud through the middle (a smooth dip, none again from COVER_TO,
// overcast as before), never decreasing. Sky::CoverAmount
// is its copy for the C++ (the fluid's storm). NXR_SKY_DEFINES=OLD_COVER_MAP: the setting as the amount, as before;
// COVER_DIP, COVER_FROM, COVER_TO (a developer's, for tuning).
#ifndef COVER_DIP
#define COVER_DIP 0.12
#endif
#ifndef COVER_FROM
#define COVER_FROM 0.3
#endif
#ifndef COVER_TO
#define COVER_TO 0.75
#endif
float cover_amount(float set) {
#ifdef OLD_COVER_MAP
  return set;
#else
  float t = clamp((set - COVER_FROM) / (COVER_TO - COVER_FROM), 0.0, 1.0), b = t * (1.0 - t);
  return clamp(set - COVER_DIP * 16.0 * b * b, 0.0, 1.0);
#endif
}
// D268: the clouds' turbulence (after three-geospatial's, Takram, MIT): a field of swirls (the weather map's b and a,
// 7.2 km to a tile: swirls of 2.4 km, 1.2 km, 600 and 300 m) by which the places the clouds' shape and detail are read at are
// pushed about, so what the smooth, large noises and the storm's carried cloud draw is stirred into billows. Read
// further along with the height (0.8 m a metre), so what it stirs leans and turns up through the layer and no
// column is pushed one way through its whole depth (a displacement alike at every height keeps walls upright: the
// storm's bands had curtains for sides); and it churns slowly on the clouds' clock. -1 to 1 each way.
const float turb_scale = 7200.0;
vec2 cloud_turbulence(vec2 wp, float alt, float evolve) {
  return textureLod(weatherTex, wp / turb_scale + alt * vec2(0.00011, -0.00007) + evolve * vec2(0.0021, 0.0013), 0.0).ba * 2.0 - 1.0;
}
// D274: how much of the cloud a sample of the light's way sees (set by the march before each: 0 the plain shape, as
// before; 1 the heaps too, D272's second read; 2 the detail as well, a level coarser).
float light_fine = 0.0;
// D293: what a sample learns of its column, for the rain cloud's dark foot (the march sets column_out for its own
// sample and reads these after): how far up the column it is (0 its foot, 1 its top; -1 out of it) and how much the
// column rains (0 to 1).
bool column_out = false;
float column_h = -1.0, column_rain = 0.0;
// D297: the broken deck (stratocumulus; the upgrade list's sixth step, "cloud type layers with height profiles and
// wind shear"): a wide, shallow sheet of its own (cloud_deck: its cover, base and depth), broken into cells by the
// weather map's cell noise (its r, read at 6 km of the world to a tile, apart from the cumulus's) where that is over
// the level the cover asks for (Sky::WeatherLevel: the share of the map over a level, so the cover is the share of the
// sheet that is cloud), the holes' walls rounded off toward the sheet's lumpy top and flat foot, worn at its edges by
// the detail as the cumulus are. One weather read where a sample is in its height and in a hole; a shape read and the
// detail in it. Its density to the clouds' (the larger), so all that reads them (the march, its light, the light cache,
// the shadow map, the sky-light cube, the world's light, the eye's buffeting) has it. Brief: Schneider 2015/2017, a
// cloud type by its own height profile; ours drawn as a profile, not a table.
float deck_density(vec2 wp, float alt, float evolve, bool cheap) {
  float dh = (alt - cloud_deck.y) / max(cloud_deck.z, 1.0);
  if (dh < 0.0 || dh > 1.0) return 0.0;
  // (6 km of the world to a tile: at 10 km a cover of 80% left one or two holes a kilometre or more across in sight,
  // and none elsewhere, run d290_b_c1400.)
  float cells = textureLod(weatherTex, wp / 18000.0 + vec2(0.29, 0.71), 0.0).r;
  float level = cloud_deck.w;
  if (cells < level - 0.08) return 0.0;  // (in a hole, whatever the lumps: they move its edge by 0.05 at the most)
  vec4 s = textureLod(shapeTex, vec3(wp.x, alt + evolve * 40.0, wp.y) / 2600.0 + vec3(0.41, 0.17, 0.83), 1.0);
  // (Its foot in rolls a few hundred metres across, the same cell noise read finer: a smooth underside read as a
  // painted ceiling, run d290_a_deck80.)
  float rolls = textureLod(weatherTex, wp / 7000.0 + vec2(0.53, 0.19), 0.0).r;
  float top = 0.6 + 0.4 * s.r, foot = 0.04 + 0.32 * (1.0 - smoothstep(0.3, 0.55, rolls)) * s.g;
  float prof = smoothstep(foot, foot + 0.12, dh) * (1.0 - smoothstep(top - 0.35, top, dh));
  // (Its holes' edges 0.05 of the noise wide, about a tenth of where its values lie: 0.1 wide, they were a soft blur
  // and the deck let through far more than its cover, run d290_a_c1400.)
  float c = smoothstep(level - 0.015, level + 0.035, cells + (s.b - 0.5) * 0.06 - (1.0 - prof) * 0.08) * prof;
  if (c > 0.0 && (!cheap || light_fine > 1.5)) {
#if !defined(OLD_CLOUD_SCALE) && !defined(DETAIL_LAYER)
    float fine_scale = 420.0 * clamp(0.3 / max(misc.z, 1e-3), 0.4, 1.0);
#else
    const float fine_scale = 420.0;
#endif
    vec3 d = textureLod(detailTex, vec3(wp.x, alt, wp.y) / fine_scale + evolve * 0.01, cheap ? 2.0 : 0.0).rgb;
    c = clamp(remap(c, (d.r * 0.5 + d.g * 0.3 + d.b * 0.2) * 0.6, 1.0, 0.0, 1.0) * 1.6, 0.0, 1.0);
  }
  return c;
}
// D624: the clouds' march's variants (Sky::CloudVariant): each switch true here (the whole program, and every other
// pass that reads the clouds), false in a variant where the frame's constants leave its part out for every texel.
// (Not the storm field's: its block compiled out moves the march's rounding, some hundreds of texels a frame on
// NVIDIA, though it runs for none of them.)
#ifndef CV_MASS
#define CV_MASS true
#endif
#ifndef CV_HURRICANE
#define CV_HURRICANE true
#endif
#ifndef CV_RAIN_CELL
#define CV_RAIN_CELL true
#endif
#ifndef CV_WAKES
#define CV_WAKES true
#endif
#ifndef CV_FLASH
#define CV_FLASH true
#endif
#ifndef CV_MAPS
#define CV_MAPS true
#endif
#ifndef CV_CUBE
#define CV_CUBE true
#endif
// D653 (the user, 16 Dec 2026, of the reference data's clouds: "Our clouds should match that look", and then "We just
// don't want to loose to much detail, as I think our clouds looked a bit more realistic"): fair-weather cloud keeps its
// heaps and lumps, but where little cloud is (the shape over the cover, before the heaps are carved from it) it thins
// out: worn and sharpened alike everywhere, its edges broke into crumbs, each as solid as the cloud. The strength of that
// field, times BODY_GAIN, fades what is left of it, as the reference data's does; the heaps are carved a little less
// deep (BODY_CARVE for 0.5), and its cloud is less dense to the view (BODY_EXTINCTION for 0.16, cloud_ps). In a storm
// as before. Numbers chosen by eye against the reference data's pictures. NXR_SKY_DEFINES=OLD_CLOUD_BODY: as before.
#ifndef BODY_GAIN
#define BODY_GAIN 2.0
#endif
#ifndef BODY_CARVE
#define BODY_CARVE 0.3
#endif
#ifndef BODY_EXTINCTION
#define BODY_EXTINCTION 0.07
#endif
float cloud_density(vec3 p, vec3 cam, bool cheap) {
  float coverage = cover_amount(cloud.x), cloud_type = cloud.y, base_altitude = cloud.z, thickness = cloud.w;  // (D294)
  float evolve = drift.z;
  vec2 wp = p.xz + drift.xy;
  float alt = altitude(p, cam);
  if (column_out) column_h = -1.0, column_rain = 0.0;  // (D293)
  if (alt - base_altitude > thickness + 400.0) return 0.0;
  // D297: the wind's shear: the higher, the further downwind everything the clouds are read from, so their tops lean
  // with the wind (the clouds drift toward -(2, 1), drift.xy: so the read moves the other way). Every reader takes it
  // here, so the shade, the light cache and the shadow map lean with them. 0 (cloud_kinds.x) leaves the field upright,
  // exactly as before. NXR_SKY_DEFINES=OLD_CLOUD_TYPES: without.
#ifndef OLD_CLOUD_TYPES
  wp += vec2(0.894427, 0.447214) * (cloud_kinds.x * max(alt - base_altitude, 0.0));
#endif
  float lay = layer_amount(coverage, thickness) * (1.0 - smoothstep(0.15, 0.4, cloud_type));
  float band_h = mix(thickness, thickness / 3.0, lay);
  float band = lay > 0.01 ? clamp(floor((alt - base_altitude) / band_h), 0.0, 2.0) : 0.0;
  wp += band * vec2(7300.0, 4100.0);
  vec2 wm = texture(weatherTex, wp / weather_scale).rg;
  float cover = clamp(coverage * mix(0.6 + wm.r * 0.8, (0.2 + wm.r * 1.6) * 0.66, lay), 0.0, 1.0);
  // D208: the storm's cloud where it is: a whole deck under its strength, its layers merged into one. D226: by its
  // look (storm.h storm_look: a hurricane's dense core, its bands and their gaps), and none in a hurricane's eye.
  vec2 storm_p = p.xz * max(misc.z, 1e-3);
  float storm = storm_look(storm_p, storm_a, storm_b);
  // D229: the storm made of the sky's own clouds (renderer.cpp StepStormClouds): where the fluid's air has carried them
  // from (its flow map, storm_c.z rain shields across round the storm's centre, nothing at its edges), the weather map
  // and the shape read there, so the clouds coming in are pulled round into the storm; its two phases blended (b's
  // share flow_w). Its convection, times the storm's strength, in place of the drawn shape.
  vec2 flow_a = vec2(0.0), flow_b = vec2(0.0);
  float flow_w = 0.0;
  bool flowing = false;
  vec2 turb = vec2(0.0);
  bool turb_read = false;
  if (storm_c.x > 0.5) {
    vec2 suv = (storm_p - storm_a.xy) / (storm_a.w * storm_c.z) + 0.5;
    float in_field = 1.0 - smoothstep(0.4, 0.48, max(abs(suv.x - 0.5), abs(suv.y - 0.5)));
    // D268 (the user, 30 Nov 2026, a picture of it: "Some weird funnel strands are showing up"): the cloud the storm's
    // air carries (D234) is a smooth field on the ground's plan, wound into bands; read straight down through the
    // layer, a band was that field's contour stood up: long, even tubes with smooth sides and curtains for walls. It
    // is read where the turbulence has stirred it from (to 220 of the layer's metres, another way at each height), so a
    // band's side billows in and out and overhangs. NXR_SKY_DEFINES=OLD_CLOUDS: as before D268.
#ifndef OLD_CLOUDS
    if (in_field > 0.0 && alt >= base_altitude - 200.0) {
      turb = cloud_turbulence(wp, alt, evolve), turb_read = true;
      suv += turb * (220.0 * max(misc.z, 1e-3) / (storm_a.w * storm_c.z));
    }
#endif
    vec4 flow = textureLod(stormCloudTex, clamp(suv, 0.0, 1.0), 0.0) * (in_field * storm_a.w / (1000.0 * max(misc.z, 1e-3)));
    flow_a = flow.xy, flow_b = flow.zw, flow_w = 1.0 - storm_c.y;
    flowing = in_field > 0.0;
    // (The weather map as carried, the lowest band's, baked by the fluid with both phases blended: one read here
    // instead of two at the flowed places in every sample of the march.)
    vec4 conv = textureLod(stormConvTex, clamp(suv, 0.0, 1.0), 0.0);
    if (band < 0.5) {
      wm = mix(wm, conv.gb, in_field);
      cover = clamp(coverage * mix(0.6 + wm.r * 0.8, (0.2 + wm.r * 1.6) * 0.66, lay), 0.0, 1.0);
    }
    storm = clamp(conv.r, 0.0, 1.0) * in_field * storm_b.x;
  }
  // D232: the clouds' mass as particles (cloud_mass.h; a developer's first slice): how many of its tracers are here
  // makes the sky's own clouds here more or less (the weather map's cover, the lowest band's): at rest (a half) as
  // they are, gathered they thicken and tower, drawn away they thin and clear. Nothing changes outside its grid.
  // The storm is the clouds it has gathered ("Can we have the storm just build FROM the clouds, instead of it being
  // it's own thing?"): with the mass, its drawn look (D226) and the fluid's convection (D229) are not laid over the
  // sky; where the mass is well over what the sky has at rest, that is the storm's cloud (a whole deck, towering),
  // and its eye is where the tracers do not go, not a drawn one.
  float in_mass = 0.0;
  if (CV_MASS && mass_w.w > 0.5) {
    vec2 muv = (storm_p - mass_w.xy) * mass_w.z;
    vec2 medge = min(muv, 1.0 - muv);
    in_mass = smoothstep(0.0, 0.06, min(medge.x, medge.y));
    if (in_mass > 0.0) {
      float mass = clamp(textureLod(cloudMassTex, muv, 0.0).r, 0.0, 1.0);
      if (band < 0.5) {
        wm.r = mix(wm.r, clamp(wm.r * (0.25 + 1.5 * mass) + (mass - 0.5) * 0.5, 0.0, 1.0), in_mass);
        cover = clamp(coverage * mix(0.6 + wm.r * 0.8, (0.2 + wm.r * 1.6) * 0.66, lay), 0.0, 1.0);
      }
      float gathered = smoothstep(0.74, 0.98, mass);
      // (A hurricane's gathered cloud in spiral bands, as its drawn look has them (storm.h storm_look): the mass alone
      // is an even disc, and from above or outside an even disc is a drum, not a storm turning.)
      if (storm_b.z > 1.5 && storm_b.z < 2.5) {
        vec2 sd = storm_p - storm_a.xy;
        float sr = length(sd), swall = 1.25 * storm_a.z;
        float sband = 0.5 + 0.5 * cos(2.0 * atan(sd.y, sd.x + 1e-4) - 5.5 * log(max(sr, swall) / swall) - storm_b.y);
        float score = 1.0 - smoothstep(0.30 * storm_a.w, 0.46 * storm_a.w, sr);
        gathered *= max(score, mix(0.42, 1.0, smoothstep(0.20, 0.95, sband)));
      }
      storm = mix(storm, gathered, in_mass);
    }
  }
  cover = mix(cover, 1.0, 0.92 * storm);
  // (taken off the density at its end; D229: with the fluid, as far as its eye has opened)
  // (D234, the user, 23 Nov 2026: "The eye of the hurricane looks covered. It should be a clear hole to the sky": a
  // thirtieth of the density left there was still a whole layer's depth of cloud, opaque from above and below. None.)
  float eye_clear = 1.0 - storm_eye(storm_p, storm_a, storm_b) * (storm_c.x > 0.5 ? storm_c.w : 1.0) * (1.0 - in_mass);
  lay *= 1.0 - storm;
  // D211: in the storm's bands the low clouds tower (cumulonimbus: the tallest kind, the whole layer's depth).
  float storm_type = smoothstep(0.2, 0.7, storm);
  float local_type = clamp(cloud_type + (wm.g - 0.5) * 0.8 + (wm.r - 0.5) * 0.6, 0.0, 1.0);
  // D287 (the user, 1 Dec 2026: "The cloud pattern at a low percentage should be more procedural I think. It's too
  // uniform. We're also missing varying individual cloud heights too"): under a light cover the weather map moved the
  // cover by two fifths either way and no more, so the sky was the shape noise cut at one level everywhere: puffs of
  // one size at one spacing, their tops at one height. In fair weather:
  //  - the weather map's own patches (1.2 to 5 km) count for far more: where it is low the sky is left nearly bare
  //    (the cover there a third of itself), where it is high the clouds gather (to 1.6 times), and whole
  //    fields stand a little taller or lower by its other channel;
  //  - one more read of it, far finer (9 km to its tile: a cloud or two to a patch): this cloud larger or smaller
  //    than its neighbour (the cover 0.75 to 1.25 of itself) and, by its other channel, taller or lower: a tuft less
  //    than half as tall as the layer's clouds were, a tower one and three quarters (no taller than the layer and
  //    300 m).
  // All on one flat base (D271). Less of the gathering the more of the sky is covered (none from 65%), none of
  // either in a storm. NXR_SKY_DEFINES=OLD_FIELD: without.
  // (First with a second, coarser read for the gathering, 108 km to its tile, and the cover from a quarter: under 15%
  // the sky was left with a few thin wisps, and the march cost 0.66 ms for 0.47, runs cl_z_15new, cl_z_15old.)
  float grow = 1.0;
#ifndef OLD_FIELD
  {
    float fair = (1.0 - storm_type) * (1.0 - lay);
    if (fair > 0.0) {
      vec2 near_p = textureLod(weatherTex, wp / 9000.0 + vec2(0.13, 0.52), 0.0).rg;
      // (D294: by the cover as set, as seen from the ground, not the amount it is cut at: gone by 65% of the sky.)
#ifndef OLD_COVER_MAP
      float sparse = fair * (1.0 - smoothstep(0.3, 0.65, cloud.x));
#else
      float sparse = fair * (1.0 - smoothstep(0.3, 0.65, coverage));
#endif
      // (To over twice, 0.3 + 1.9: at 30% the gathered clouds ran together into flat sheets, runs cl_a_30new, cl_a_30low.)
      cover = clamp(cover * mix(1.0, 0.35 + 1.25 * smoothstep(0.2, 0.6, wm.r), sparse) * mix(1.0, 0.75 + 0.5 * near_p.r, fair), 0.0, 1.0);
      grow = mix(1.0, mix(0.42, 1.75, smoothstep(0.25, 0.8, near_p.g)) * mix(0.8, 1.25, wm.g), fair);
      local_type = clamp(local_type + (grow - 1.0) * 0.3, 0.0, 1.0);
    }
  }
#endif
  // D297: rain cloud as a type of its own (the user, 3 Dec 2026: "Storm/rain clouds should also have darker/blacker
  // shading on their lower portions to make them distinct from higher and other clouds that aren't stormy"): rain cells
  // where the weather map's g (its smooth patches, read apart from the cumulus's: 1 to 2 km of the world across) is
  // over the level the rain's share asks for (cloud_kinds.y; Sky::WeatherLevel): there the cover closes
  // in, the clouds are of the tallest kind, the whole layer's depth and more, and they rain (their dark foot, below);
  // beside them the fair cumulus are as they were. None in the storm's own cloud (it rains by its strength).
#ifndef OLD_CLOUD_TYPES
  float rain_cell = 0.0;
  if (CV_RAIN_CELL && cloud_kinds.y < 1.5) {
    // (Read at 4 km of the world to a tile: at the cumulus's 13 km a cell was some 7 km across, one or none in sight,
    // run d290_a_rain.)
    float rf = textureLod(weatherTex, wp / 12000.0 + vec2(0.71, 0.37), 0.0).g;
    rain_cell = smoothstep(cloud_kinds.y - 0.035, cloud_kinds.y + 0.035, rf) * (1.0 - storm_type);
    cover = mix(cover, max(cover, 0.8), rain_cell);
    local_type = mix(local_type, 1.0, rain_cell);
    grow = mix(grow, 1.7, rain_cell);
  }
#endif
  // (D234: a hurricane's clouds round its eye on the deck's foot too. The storm's cloud is cleared in the eye a little
  // further out than the eye clears the sky's own, so a ring of the ordinary low clouds, on their own base 400 m under
  // the storm's, hung under the deck round the eye, sunlit down it: from outside a bright lump under the storm's middle
  // (the user, 23 Nov 2026: "The underside of the center of the storm protrudes like a nipple"; runs rp_a, d234v3).)
  float round_eye = CV_HURRICANE && storm_b.z > 1.5 && storm_b.z < 2.5
      ? 1.0 - smoothstep(1.2, 1.8, length(storm_p - storm_a.xy) / max(storm_a.z, 1.0)) : 0.0;
  local_type = mix(local_type, 1.0, max(storm_type, round_eye));
  // D271 (the user, 30 Nov 2026: "those clouds look indented upward, or almost curved like an umbrella"): the base
  // rose with the cloud's kind, by up to 400 m for the tallest, and the kind is tallest in the middle of a mass of
  // cloud and in a storm's bands: so the middle of every underside stood higher than its rim, a vault seen from below,
  // and a storm's deck hung down at its edges. Clouds form at one height, whatever grows over it: one flat base for
  // all (its slow wander of 150 m either way, below, kept). NXR_SKY_DEFINES=OLD_CLOUDS: the rise.
#ifdef OLD_CLOUDS
  float base_rise = local_type * local_type * 400.0;
#else
  float base_rise = 0.0;
#endif
  float local_base = base_altitude + base_rise;
  local_base += (vnoise(wp / 3200.0 + 17.0) - 0.5) * mix(300.0, 0.0, lay);
  float local_thick = min(thickness * mix(0.3, 1.0, smoothstep(0.3, 0.9, local_type)) * grow, thickness + 300.0);  // (D287: grow)
  // A hurricane is low and wide (the user, 23 Nov 2026: "The storm is too tall, which results in it looking like a
  // giant cylinder vs a swirling hurricane"): a level-sized storm a kilometre or two across filled the layer's whole
  // depth, 2.8 km, taller than it was wide. Its cloud is no deeper than three tenths of its rain shield's radius at
  // the eye's wall, and under half of that at its edge: a disc that rises to the wall, as the real one's deck does.
  float hurricane = CV_HURRICANE && storm_b.z > 1.5 && storm_b.z < 2.5 ? 1.0 : 0.0;
  if (hurricane > 0.5 && (storm > 0.0 || round_eye > 0.0)) {  // (D234: round its eye as well: no taller than the wall)
    float flat_h = clamp(0.30 * storm_a.w / max(misc.z, 1e-3), 220.0, thickness);
    flat_h *= mix(1.0, 0.45, smoothstep(0.25, 0.95, length(storm_p - storm_a.xy) / max(storm_a.w, 1.0)));
    local_thick = mix(local_thick, min(local_thick, flat_h), max(storm_type, round_eye));
  }
//@ext sky.cloud_shared.1
    local_base += lay * (band * band_h - base_rise + vnoise(wp / 2600.0 + 31.0) * 90.0);
    local_thick = mix(local_thick, band_h * 0.66 * mix(0.45, 1.0, vnoise(wp / 4200.0 + 41.0)), lay);
//@ext sky.cloud_shared.2
  // How deep inside a cloud mass this column is, from the shape noise at the base: small puffs stay shallow.
//@ext sky.cloud_shared.3 begin
  // The column's early-out. Below, the read at the column's foot can only shorten it (times 0.32 to 1), and over a
  // hurricane's deck the turrets lengthen it by 8% at the most, so a sample under the foot, or over 1.08 times the
  // depth the column has here, is out of it whatever that read gives. Such a sample skips the foot's reads, the
  // column's depth and its rain: h stays -1 (out), and column_h and column_rain keep what the function's start set
  // (-1 and 0). A sample that may be in the column goes on exactly as without the test. (1.09 for 1.08: a margin
  // for rounding, so no sample that is in its column is ever skipped.)
  float h = -1.0;
  float over_foot = alt - local_base;
  if (over_foot >= 0.0 && over_foot <= local_thick * 1.09) {
//@ext end
    vec4 fs = textureLod(shapeTex, vec3(wp.x + flow_a.x, local_base + evolve * 40.0, wp.y + flow_a.y) / shape_scale, 2.0);
    if (flowing)  // (D229)
      fs = mix(fs, textureLod(shapeTex, vec3(wp.x + flow_b.x, local_base + evolve * 40.0, wp.y + flow_b.y) / shape_scale, 2.0),
               flow_w);
    float foot = clamp((fs.r - (1.0 - cover)) / max(cover, 1e-3), 0.0, 1.0);
    local_thick *= mix(0.32, 1.0, pow(foot, mix(0.6, 0.95, lay)));
    // (D234: a hurricane's deck heaped, not a plateau: under a whole cover every column reached the cap and its top was
    // one flat grey shelf from above, run st_form1. Its columns' heights by the shape at their foot and by how much of
    // the storm's cloud the air has gathered there, so its bands stand up out of the deck.)
    if (hurricane > 0.5 && storm > 0.0) {
      local_thick *= mix(1.0, clamp(0.2 + 0.95 * fs.r, 0.3, 1.0) * mix(0.55, 1.0, smoothstep(0.3, 0.9, storm)), storm_type);
      // (Turrets on it: under a whole cover every sample up to the column's top is cloud, so the deck's top is its
      // columns' heights, and by the shape at 9000 those change slowly: round the eye, where the storm is whole, it was
      // one smooth lit surface from above, a disc of icing (runs st_eye1, d234v). Their heights by the shape at a
      // quarter of that scale too.)
      float turret = textureLod(shapeTex, vec3(wp.x + flow_a.x, local_base * 0.5, wp.y + flow_a.y) / 2200.0, 1.0).r;
      local_thick *= mix(1.0, mix(0.6, 1.08, smoothstep(0.25, 0.8, turret)), storm_type);
    }
//@ext sky.cloud_shared.4 begin
    h = over_foot / local_thick;  // (over_foot: alt - local_base, the early-out's, above)
//@ext end
#ifndef OLD_RAIN_BASE
    // D293: which columns rain. How wet the air is here: the rain's state (rain_cloud.x) or the storm's strength here,
    // whichever is more (the storm's edge a drizzle, its body, where it rains on the ground from 0.55, heavy rain). Where it is wet, the deepest columns rain
    // first (from nine tenths of the layer's depth at a drizzle down to two fifths at heavy rain): a shallow cumulus
    // beside them stays a fair one. Where the storm is strong, all its cloud (a hurricane's deck is shallow).
    if (column_out) {
      float deep = local_thick / max(thickness, 1.0);
      // (D297: the rain's own state now rains from its cells, not from the deepest columns everywhere: the storm's edge
      // still by depth. cloud_kinds.w, NXR_SKY_DEFINES=OLD_CLOUD_TYPES: as D293.)
#ifndef OLD_CLOUD_TYPES
      float wet = cloud_kinds.w > 0.5 ? max(rain_cloud.x, smoothstep(0.15, 0.5, storm)) : smoothstep(0.15, 0.5, storm);
#else
      float wet = max(rain_cloud.x, smoothstep(0.15, 0.5, storm));
#endif
      float from = mix(0.9, 0.4, wet);
      column_rain = max(smoothstep(0.0, 0.1, wet) * smoothstep(from - 0.08, from + 0.08, deep), smoothstep(0.3, 0.6, storm));
#ifndef OLD_CLOUD_TYPES
      column_rain = max(column_rain, rain_cell * smoothstep(0.35, 0.55, deep));
#endif
      column_h = h;
    }
#endif
//@ext sky.cloud_shared.5 begin
    // Only a sample inside its column (h from 0 to 1) tells of the column: one over the column's top, though under the
    // early-out's bound, has none here, as one past the bound has none (the rain map reads its columns at one height).
    if (column_out && !(h >= 0.0 && h <= 1.0)) column_h = -1.0, column_rain = 0.0;
  }
//@ext end
  float low = 0.0;
//@ext sky.cloud_shared.6
  if (h >= 0.0 && h <= 1.0) {
//@ext sky.cloud_shared.7
    vec3 sp = vec3(wp.x, p.y + evolve * 40.0, wp.y) / shape_scale;
    // D268: the shape and the detail read where the turbulence has stirred them from: in fair weather round the
    // clouds' feet (to 150 m at the base, none from 45% of the way up: the bases wisp and curl, the tops keep their
    // domes), in the storm's bands through their whole depth (to 230 m), where the shape alone, 9 km to its tile, hardly
    // changes across a band. (No further: where the push changes by more than a metre a metre it folds the noise over
    // itself; these amounts are under that bound for the field's four octaves.)
    vec3 stir = vec3(0.0);
#ifndef OLD_CLOUDS
    {
      if (!turb_read) turb = cloud_turbulence(wp, alt, evolve);
      float amount = mix(150.0 * (1.0 - smoothstep(0.05, 0.45, h)), 230.0, storm_type);
      stir = vec3(turb.x, (turb.x - turb.y) * 0.4, turb.y) * amount;
      sp += stir / shape_scale;
    }
#endif
    vec4 s = textureLod(shapeTex, sp + vec3(flow_a.x / shape_scale, 0.0, flow_a.y / shape_scale + evolve * 0.002), 0.0);
    // (D229: the two phases' shapes blended, their contrast kept: an even blend of two noises is flatter than either.)
    if (flowing) {
      vec4 sb = textureLod(shapeTex, sp + vec3(flow_b.x / shape_scale, 0.0, flow_b.y / shape_scale + evolve * 0.002), 0.0);
      float keep = inversesqrt(flow_w * flow_w + (1.0 - flow_w) * (1.0 - flow_w));
      s = clamp((mix(s, sb, flow_w) - 0.5) * keep + 0.5, 0.0, 1.0);
    }
    float wfbm = s.g * 0.625 + s.b * 0.25 + s.a * 0.125;
    float base = remap(s.r, wfbm - 1.0, 1.0, 0.0, 1.0);
#ifndef OLD_CLOUD_BODY
    float uncarved = base;  // (D653)
    float carve = mix(BODY_CARVE, 0.5, storm_type);
#else
    const float carve = 0.5;
#endif
    // D272 (the user, 30 Nov 2026, with a picture of three-geospatial's clouds: heaped, cauliflower cumulus, where ours
    // were large smooth blobs): between the shape's billows (a kilometre, at 4.5 km to its tile) and the detail's
    // there was nothing. The same volume read again twice as fine carves a cloud into heaps of some 500 m, more toward
    // the top (the feet stay whole and flat), a level coarser for the light's samples. NXR_SKY_DEFINES=OLD_LOOK:
    // without D272.
#if !defined(OLD_CLOUDS) && !defined(OLD_LOOK)
#ifdef MID_IN_LIGHT
    {
#else
    if (!cheap || light_fine > 0.5) {  // (D274: for the light's nearest samples too: the heaps shade one another)
#endif
      vec2 fl = mix(flow_a, flow_b, flow_w) / shape_scale;
      float mid = textureLod(shapeTex, (sp + vec3(fl.x, 0.0, fl.y)) * 2.0 + vec3(0.37, 0.11, 0.73), cheap ? 1.0 : 0.0).r;
      base = remap(base, (1.0 - mid) * (0.26 + carve * smoothstep(0.08, 0.6, h)), 1.0, 0.0, 1.0);
    }
#endif
#ifndef OLD_CLOUD_BODY
    float carved = base;  // (D653: what the profile below takes is taken from the uncarved field too)
#endif
//@ext sky.cloud_shared.8 begin
    float dome = smoothstep(0.0, 0.05, h) * sqrt(max(1.0 - pow(h, 1.7), 0.0)) * mix(1.0, 0.8, smoothstep(0.55, 1.0, h));
    base *= mix(height_gradient(h, local_type), dome, lay);
//@ext end
    float c = remap(base, 1.0 - cover, 1.0, 0.0, 1.0);
    c = clamp(c * (1.0 + 0.3 * lay), 0.0, 1.0);
    // (D268: the storm's fill, below, wants the detail too, wherever it fills.)
#ifndef OLD_CLOUDS
    // (By the shape's billows alone, a smooth noise: its finer cells, wfbm, have creases at their borders.)
    float fill_in = smoothstep(0.3, 0.7, storm + (s.r - 0.5) * 0.9 * (1.0 - smoothstep(0.55, 0.95, storm)));
#else
    float fill_in = smoothstep(0.3, 0.7, storm);
#endif
    float erode = 0.0;
    bool detailed = !cheap || light_fine > 1.5;
    if ((c > 0.0 || fill_in > 0.0) && detailed) {
      vec2 dw = wp + mix(flow_a, flow_b, flow_w);  // (D229)
      // (D268: in the storm's fill from the detail's third level: soft lumps through the deck, not its cells'
      // borders; the clouds' own edges outside the fill keep the finest.)
      // (D272: the detail 560 m to its tile, 1.4 km before: its cells are the heaps' own lumps, 35 to 140 m.)
#if !defined(OLD_CLOUDS) && !defined(OLD_LOOK)
#ifndef OLD_SHADE
      // (D293: its lumps kept their size in the world, 126 m to a tile as at the old scale's 0.3, as the clouds grow:
      // scaled up with them, a big cloud's rims and wisps were a small one's seen nearer, smooth for its size.
      // NXR_SKY_DEFINES=DETAIL_LAYER: in the layer's units as before.)
#if !defined(OLD_CLOUD_SCALE) && !defined(DETAIL_LAYER)
      float fine_scale = 420.0 * clamp(0.3 / max(misc.z, 1e-3), 0.4, 1.0);
#else
      const float fine_scale = 420.0;  // (D274: 560 in D272)
#endif
#else
      const float fine_scale = 560.0;
#endif
#else
      const float fine_scale = detail_scale;
#endif
      vec3 d = textureLod(detailTex, (vec3(dw.x, p.y, dw.y) + stir) / fine_scale + evolve * 0.01, max(2.0 * fill_in, cheap ? 2.0 : 0.0)).rgb;
      // (D273: more of the detail's finer cells, and the edges worn further, 0.82 for 0.7, outside a storm: the heaps'
      // rims break into small lumps and wisps. NXR_SKY_DEFINES=OLD_LIGHT: as before.)
#if !defined(OLD_CLOUDS) && !defined(OLD_LOOK) && !defined(OLD_LIGHT)
      float dfbm = d.r * 0.5 + d.g * 0.3 + d.b * 0.2;
      float wear = mix(0.82, 0.7, storm_type);
#else
      float dfbm = d.r * 0.625 + d.g * 0.25 + d.b * 0.125;
      float wear = 0.7;
#endif
      erode = mix(dfbm, 1.0 - dfbm, clamp(h * 4.0, 0.0, 1.0));
      c = remap(c, erode * wear * (1.0 - 0.25 * lay), 1.0, 0.0, 1.0);
    }
    if (detailed) c = clamp(c * mix(2.2, 1.0, lay), 0.0, 1.0);  // crisp silhouettes in fair weather
#ifndef OLD_CLOUD_BODY
    c *= mix(clamp(remap(uncarved * (base / max(carved, 1e-4)), 1.0 - cover, 1.0, 0.0, 1.0) * BODY_GAIN, 0.0, 1.0), 1.0, max(storm_type, lay));  // D653
#endif
    // D217: under the storm a whole deck, its noise only its underside's texture (at 75% between the bands the cover
    // alone left broken cumulus and blue sky, run stormsky1): filled in from 30% of its strength, whole by 70%.
    // Seen from outside (the user, 23 Nov 2026: "Yes, fix its look"; runs cstorm4_in, cstorm4_out): filled so through
    // 8 to 80% of the layer's whole depth wherever the storm was over 0.3, it stood as a pale slab with straight sides
    // and a flat top. The fill is the storm's deck, the lowest fifth or so of the layer; it reaches higher only toward
    // the storm's core, as far up as the shape noise has it there (a heaped top, not a lid), and thins out to its
    // top. Over it the cloud is the tall kind's own shape and erosion, as anywhere. From below it is the same deck.
    float core = smoothstep(0.55, 0.95, storm);
    // (A hurricane's deck, already low: filled through most of its own depth.)
    float fill_top = mix(mix(0.22, 0.62, hurricane), 0.86, core * (0.45 + 0.55 * s.r));
    // D268: the fill was the carried field alone, even through whole columns: a band's edge that field's smooth
    // contour, its underside one flat sheet. Its edge is the field broken by the cloud's own shape (its billows,
    // s.r), less toward the storm's core where the deck is whole; its underside hangs lower
    // and higher from place to place (to a fifth of the column's depth: pouches, not a ceiling); and the fill itself is
    // worn by the detail as the clouds are, so its sides and its underside are cloud and not a slab's faces.
#ifndef OLD_CLOUDS
    // (By the shape's own billows, s.r, stirred as they are: two more noises for it cost a twentieth of a
    // millisecond in a storm and showed no more.)
    float under = 0.2 * (1.0 - s.r) * (1.0 - 0.6 * core);
    float fill = fill_in * smoothstep(0.0, 0.08, h - under) * (1.0 - smoothstep(fill_top * 0.62, fill_top, h));
    float filled = 0.55 + 0.45 * base;
    if (!cheap) filled = clamp(remap(filled, erode * 0.45, 1.0, 0.0, 1.0) * 2.0, 0.0, 1.0);
    c = mix(c, max(c, filled), fill);
#else
    float fill = fill_in * smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(fill_top * 0.62, fill_top, h));
    c = mix(c, max(c, 0.55 + 0.45 * base), fill);
#endif
    low = max(c, 0.0);
  }
  // D211: the volutus, a roll cloud along the storm's gust front (the user: "Cloud generation should match photoreal
  // topical clouds too, including volutus clouds"): a long horizontal tube low in the layer just outside the rain
  // shield, its cross-section 450 of the layer's units round, broken here and there along its length and eroded at its
  // edges, while the storm comes in (storm_b.w). A thunderstorm's only (D234): round a hurricane it was a whole ring
  // at the rain shield's edge, seen from above a smooth white arc drawn round the storm (runs st_eye1, st_form1); a
  // roll cloud is a gust front's, and a hurricane's edge is its outer bands.
  if (storm_b.w > 0.0 && storm_b.z > 0.5 && storm_b.z < 1.5) {
    float ws = max(misc.z, 1e-3);
    vec2 rel = p.xz * ws - storm_a.xy;
    float ring = (storm_a.w * 1.05) / ws;
    // D268: that tube was a smooth cylinder, its noise only a 0.55 to 1 shading of it, and its breaks, placed by the
    // angle round the storm, jumped where that angle wraps (a seam across it). Now it is cloud as the others are: the
    // tube only its envelope, wandering in and out, up and down and thicker and thinner along the front; the shape
    // noise carves its billows from it and the detail erodes its edges; all placed by the point on the ring, so no
    // seam. NXR_SKY_DEFINES=OLD_CLOUDS: the old tube.
#ifdef OLD_CLOUDS
    vec2 q = vec2(length(rel) / ws - ring, (alt - base_altitude - 380.0) * 1.3) / 450.0;
    float tube = 1.0 - smoothstep(0.45, 1.0, length(q));
    if (tube > 0.0) {
      float along = atan(rel.y, rel.x) * ring;
      float breaks = smoothstep(0.25, 0.55, vnoise(vec2(along / 2600.0, 3.7)));
      vec4 s = textureLod(shapeTex, vec3(p.x, p.y * 2.0, p.z) / 3000.0, 0.0);
      float roll = tube * breaks * (0.55 + 0.45 * s.r);
      if (!cheap) {
        vec3 d = textureLod(detailTex, p / detail_scale, 0.0).rgb;
        roll = remap(roll, (d.r * 0.625 + d.g * 0.25 + d.b * 0.125) * 0.5, 1.0, 0.0, 1.0);
      }
      low = max(low, clamp(roll * 1.6, 0.0, 1.0) * storm_b.w);
    }
#else
    float r = length(rel) / ws;
    // (The point on the ring, in metres: every along-the-front noise is read there, continuous all the way round.)
    vec2 on_ring = rel / max(length(rel), 1e-3) * ring;
    float wander = vnoise(on_ring / 5200.0 + vec2(1.3, 8.1)) - 0.5;
    float girth = mix(0.55, 1.2, vnoise(on_ring / 3100.0 + vec2(7.1, 2.9)));
    // (Wider than tall, as a roll cloud is; its axis 300 m over the cloud base, swaying with the wander.)
    vec2 q = vec2(r - ring - wander * 1100.0, (alt - base_altitude - 300.0 - wander * 240.0) * 1.5) / (480.0 * girth);
    float tube = 1.0 - smoothstep(0.25, 1.0, length(q));
    float breaks = smoothstep(0.28, 0.6, vnoise(on_ring / 2600.0 + vec2(3.7, 0.4)));
    if (tube * breaks > 0.0) {
      vec4 rs = textureLod(shapeTex, vec3(wp.x, p.y + evolve * 40.0, wp.y) / 2200.0, 0.0);
      float rfbm = rs.g * 0.625 + rs.b * 0.25 + rs.a * 0.125;
      float roll = remap(remap(rs.r, rfbm - 1.0, 1.0, 0.0, 1.0) * tube * breaks, 0.3, 1.0, 0.0, 1.0);
      if (roll > 0.0 && !cheap) {
        vec3 d = textureLod(detailTex, vec3(wp.x, p.y, wp.y) / detail_scale + evolve * 0.01, 0.0).rgb;
        roll = remap(roll, (d.r * 0.625 + d.g * 0.25 + d.b * 0.125) * 0.6, 1.0, 0.0, 1.0);
        roll = clamp(roll * 2.0, 0.0, 1.0);
      }
      low = max(low, roll * storm_b.w);
    }
#endif
  }
#ifndef OLD_CLOUD_TYPES
  if (cloud_deck.x > 0.0) low = max(low, deck_density(wp, alt, evolve, cheap) * (1.0 - storm_type));  // D297
#endif
  // D226: none in a hurricane's eye. (Taken off the cover instead, the cover near nothing there, the GPU was lost
  // on the AMD driver as the level loaded, runs hurrup_b, hurrup_b2; bisected, runs bisect_a and bisect_b.)
  return low * drift.w * (1.0 + 0.9 * storm) * eye_clear;
}
