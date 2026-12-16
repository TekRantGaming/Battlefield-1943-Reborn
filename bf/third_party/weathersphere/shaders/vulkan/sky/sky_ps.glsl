// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/sky_ps.glsl: BF1943 NativeXRenderer sky.cpp's kSkyPS (with vulkan/sky/sky_ps.head.glsl, lib/sky/sky.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

void main() {
  if (phys.z > 2.5 && phys.z < 3.5) {
    out_color = vec4(air_many_table(v_uv), 1.0);
    return;
  }
  if (phys.z > 1.5 && phys.z < 2.5) {
    out_color = vec4(air_through_table(v_uv), 1.0);
    return;
  }
  if (phys.z > 0.5) {
    vec2 f = clamp((v_uv * kSkyTable - 0.5) / (kSkyTable - 1.0), 0.0, 1.0);
    float y = f.y * f.y, c = sqrt(max(1.0 - y * y, 0.0)), round_sun = f.x * 3.14159265;
    vec2 sh = sun_flat();
    vec2 h = cos(round_sun) * sh + sin(round_sun) * vec2(-sh.y, sh.x);
    vec3 to = normalize(vec3(h.x * c, y, h.y * c));
#ifndef OLD_AIR
    // (D288: by day only. Under the sun 4 degrees up the tables' sky turns purple, the ozone taking the green of the
    // light that grazes the air and the red kept, three colours standing for the spectrum (runs cl_g_1810new,
    // cl_g_18new: a purple sky from horizon to horizon however much it was raised), or, left as it is, falls to a
    // thousandth of noon's and is black under the night's palette, darker than the night (run cl_h_18nogain). The old
    // march, whose constant for the light scattered again keeps a blue-grey dusk, takes over by 2 degrees down.)
    if (phys.z > 3.5) {
      vec3 s = normalize(sun_dir.xyz);
      float by_day = smoothstep(-2.0, 4.0, degrees(asin(clamp(s.y, -1.0, 1.0))));
      vec3 c = by_day > 0.0 ? air_sky(to, s) : vec3(0.0);
      if (by_day < 1.0) c = mix(phys_sky(to, s), c, by_day);
#ifndef OLD_SUNSET
      c = dusk_green(c, s.y);
#endif
      out_color = vec4(c, 1.0);
      return;
    }
#endif
    out_color = vec4(phys_sky(to, normalize(sun_dir.xyz)), 1.0);
    return;
  }
  // D291: the sky-light cube's faces (Sky::ComposeSkyCube, sky_cube.x): the sky as this pass draws it, each texel's
  // direction from its place in the six faces side by side, its clouds the cube's own march (cloudTex then), without
  // the sun's disc and the stars.
  bool cube = sky_cube.x > 0.5;
  vec3 rd;
  vec4 clouds;
  if (cube) {
    rd = CubeRay(gl_FragCoord.xy, sky_cube.y);
    clouds = texelFetch(cloudTex, ivec2(gl_FragCoord.xy), 0);
    g_star_keep = 0.0;
  } else {
  float depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
  int debug = int(view.w + 0.5);
  if (debug == 2) {  // everything painted: green where the depth holds nothing, red elsewhere
    out_color = vec4((depth > 1e-6 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)) * view.z, 1.0);
    return;
  }
  if (depth > 1e-6) discard;
  if (debug == 1) {  // the sky's pixels in one flat colour
    out_color = vec4(vec3(1.0, 0.0, 1.0) * view.z, 1.0);
    return;
  }
  vec2 uv = gl_FragCoord.xy / view.xy;
  if (debug == 3) {  // the noise volumes' slices: the shape's four channels, then the detail's
    vec3 q = vec3(uv.x * 5.0, uv.y * 2.0, 0.37);
    int band = int(uv.x * 5.0);
    vec4 s = textureLod(shapeDebugTex, q, 0.0);
    float v = band == 0 ? s.r : band == 1 ? s.g : band == 2 ? s.b : band == 3 ? s.a : textureLod(detailDebugTex, q, 0.0).r;
    out_color = vec4(vec3(v) * view.z, 1.0);
    return;
  }
  rd = Ray(uv);
  clouds = textureLod(cloudTex, uv, 0.0);
  }
  if (phys.x > 1.5) {
    vec2 flat_rd = rd.xz;
    flat_rd = dot(flat_rd, flat_rd) > 1e-10 ? normalize(flat_rd) : sun_flat();
    vec2 f = vec2(acos(clamp(dot(flat_rd, sun_flat()), -1.0, 1.0)) / 3.14159265, sqrt(clamp(rd.y, 0.0, 1.0)));
    g_phys_day = textureLod(skyTableTex, (f * (kSkyTable - 1.0) + 0.5) / kSkyTable, 0.0).rgb;
  }
  // D280 (the user, 30 Nov 2026: "Why is the sun silhouette so clearly seen through a cloud? the cloud should be able
  // to cover/block the sun"): the disc is six times the sky's brightest and was only multiplied by what the cloud
  // lets through, so a twelfth left of it was still a white disc; and the far clouds' fade into the haze (D238, just
  // below) mixed the whole sky back in, disc and all: a fifth of it at a sun 12 degrees up, more the lower, through
  // any cloud however thick. The disc and its tight glow now take the square of what the cloud lets through before
  // anything else (its cube in all: a veil shows a dimmed sun, a cumulus none), and the haze's fade brings back the
  // sky without them. NXR_SKY_DEFINES=OLD_SUN_THROUGH: as before.
#ifndef OLD_SUN_THROUGH
  g_sun_keep = clouds.a * clouds.a;
#endif
  if (cube) g_sun_keep = 0.0;
  vec3 sky = sky_color(rd);
  vec3 open_sky = g_open_sky;
  // D307: under the horizon where nothing is drawn (past the sea's own draws, which end a few kilometres out) the sky
  // gave its horizon's haze. From the ground that is a sliver at the horizon; from a plane it is most of the view under
  // it, and a white field stood past a hard rim of drawn sea, behind the clouds below. There, from 2 degrees down (5.7
  // whole), the sea as a mirror: the sky it reflects by the Fresnel term of water (Schlick, 0.02 head on) over a dark
  // body; the haze over it is the fog pass's, by its distance. NXR_SKY_DEFINES=OLD_FAR_SEA: the haze, as before.
#ifndef OLD_FAR_SEA
  if (!cube && rd.y < -0.035) {
    float s = -rd.y, f = 0.02 + 0.98 * pow(1.0 - s, 5.0);
    float keep = g_sun_keep;
    vec3 day = g_phys_day;
    g_sun_keep = 0.0;  // (no disc in the mirror: the game's sea draws its own glitter where it is drawn)
    if (phys.x > 1.5) {  // (the table's sky the mirrored way: at rd it read the horizon's row)
      vec2 flat_rd = dot(rd.xz, rd.xz) > 1e-10 ? normalize(rd.xz) : sun_flat();
      vec2 tf = vec2(acos(clamp(dot(flat_rd, sun_flat()), -1.0, 1.0)) / 3.14159265, sqrt(clamp(s, 0.0, 1.0)));
      g_phys_day = textureLod(skyTableTex, (tf * (kSkyTable - 1.0) + 0.5) / kSkyTable, 0.0).rgb;
    }
    vec3 mirrored = sky_color(vec3(rd.x, s, rd.z));
    g_sun_keep = keep, g_phys_day = day;
    vec3 body = mix(zenith_color.rgb, fog_color.rgb, 0.5) * 0.12;
    sky = mix(sky, mirrored * f + body * (1.0 - f), smoothstep(0.035, 0.1, s));
  }
#endif
  vec3 seen = sky * clouds.a + clouds.rgb;
  // D238: the far clouds in the haze (the user, 24 Nov 2026: "get rid of the grey wall at the horizon"): the cloud
  // deck tens of kilometres off, low over the horizon, stood there as a flat grey sheet over the sea. Taken as at
  // 1.5 km up, a cloud fades into the sky behind it by its distance (a tenth gone at 3 km up the sky, half at 20 km,
  // all of it at the horizon).
  // (D293: by the base's true distance in the world, its height over the fading's 9 km, as 1,500 of the layer's units
  // over 30,000 were at the old scale's 0.3; and the overcast's patches below at the base. NXR_SKY_DEFINES=
  // OLD_CLOUD_SCALE: as before.)
#ifndef OLD_CLOUD_SCALE
  float base_seen = cloud.z * max(misc.z, 1e-3) / 0.3, base_layer = cloud.z;
#else
  float base_seen = 1500.0, base_layer = 1500.0;
#endif
  // D307 (the user, 7 Dec 2026: "The horizon draws overtop the clouds"): the fade takes the clouds to lie at the base
  // seen from the ground. From near the base, in the layer and over it, the clouds a few degrees over the horizon are a
  // few hundred metres off, not tens of kilometres, and the fade laid the horizon's white haze over them as a flat band
  // (at 430 m under a 450 m base, half of a cloud 3 degrees up). Its distance now shrinks with the eye's height from
  // half way to the base (as before under that) to none at the base and over it, where the march's own fade into the
  // haze by the cloud's distance (kCloudPS, `haze`) is all. NXR_SKY_DEFINES=OLD_CLOUD_ALOFT: as before.
#ifndef OLD_CLOUD_ALOFT
  {
    float base_world = cloud.z * max(misc.z, 1e-3);
    base_seen *= clamp((base_world - eye.y) / max(0.5 * base_world, 1.0), 0.0, 1.0);
  }
#endif
  // D655 (the user, 16 Dec 2026: "The cirrus is drawing in front of the low clouds."): `sky` has the cirrus and the
  // middle clouds in it, so the fade laid them back over the low clouds (40% at 6 degrees up under a 450 m base). What
  // the low cloud hides now fades into the open sky alone; what shows past it stays as it is.
  // NXR_SKY_DEFINES=OLD_CLOUD_FADE: as before.
#ifndef OLD_CLOUD_FADE
  if (rd.y > 0.0) seen = mix(sky * clouds.a + open_sky * (1.0 - clouds.a), seen, exp(-base_seen / max(rd.y, 1e-3) / 30000.0));
#else
  if (rd.y > 0.0) seen = mix(sky, seen, exp(-base_seen / max(rd.y, 1e-3) / 30000.0));
#endif
  // Under the weather's whole cover the deck is one flat grey seen from below ("Sky box does this when the camera
  // looks up to the sky", 14 Nov 2026: nothing but a grey field): lighter and darker patches are laid over it, as an
  // overcast's base has, drifting with the clouds.
  float heavy = clamp((drift.w - 1.0) / 0.8, 0.0, 1.0);
  if (heavy > 0.0 && rd.y > 0.02) {
    vec2 hit = rd.xz / rd.y * base_layer + drift.xy;
    float patches = texture(weatherTex, hit / 14000.0).r * 0.6 + texture(weatherTex, hit / 3700.0 + 0.37).g * 0.4;
    seen *= mix(1.0, 0.66 + 0.68 * patches, heavy * smoothstep(0.02, 0.3, rd.y));
  }
  // (D291: the cube under the horizon darker toward straight down, as D190's small cube of the sea's was.)
  if (cube && rd.y < 0.0) seen *= 1.0 + 0.4 * rd.y;
  seen *= view.z;
  // D283: the sky dithered (the user, 30 Nov 2026: "Aerial perspective, sun lens flare and dithering"; three-geospatial
  // has a dithering effect for the same): the sky's slow gradients, at dusk and at night above all, end in 8 bits a
  // colour and show as bands. A grain of about one of those steps (two of a fixed pattern's values, so its spread is
  // a triangle's: no pattern of its own shows), by the pixel, laid on before the game's own post-processing takes the
  // view. OFF unless NXR_SKY_DEFINES=SKY_DITHER_ON (its size in steps: "SKY_DITHER 2.0", 1 as it stands): measured
  // on the night sky and the day's (runs cl_s_night, cl_s_day against the same without), the picture's neighbouring
  // pixels differ as often without it as with it: the clouds' own grain and the game's post-processing leave no
  // bands for it to break up. Kept for a view that shows them (a wider gamut, a cleaner sky).
#ifdef SKY_DITHER_ON
  {
    vec2 px = gl_FragCoord.xy;
    float n = fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715)))) +
              fract(52.9829189 * fract(dot(px + vec2(47.0, 17.0), vec2(0.00583715, 0.06711056)))) - 1.0;
    // (Only on a colour that is a plain number, and by a part of it held to 0..64: the first form, on any colour,
    // lost the GPU on the AMD driver some 25 s into most runs (runs cl_b_*: 6 of 8 with it, none of 6 without): a
    // colour that is not a number, or has no end, is left as it was before this.)
    bool plain = !any(isnan(seen)) && !any(isinf(seen)) && all(greaterThanEqual(seen, vec3(0.0)));
    if (plain) {
      vec3 part = min(seen, vec3(64.0));
      seen += n * (SKY_DITHER / 255.0) * (0.25 + part / (0.25 + part));
      seen = max(seen, vec3(0.0));
    }
  }
#endif
  out_color = vec4(seen, 1.0);
}
