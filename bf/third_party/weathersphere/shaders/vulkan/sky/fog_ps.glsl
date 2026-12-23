// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/fog_ps.glsl: BF1943 NativeXRenderer sky.cpp's kFogPS (with vulkan/sky/fog_ps.head.glsl, lib/sky/fog.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).

// D2212 (perf-ally-1219): the pass's flags (bolt.w, the program's) read once in a macro, so that a variant of the pass
// (sky.cpp FogVariantDefines) can give them as the constant they are for its frames: what they turn off is compiled
// out and what they leave on needs no test (the same work for every pixel otherwise, the same result).
#ifndef FOG_FLAGS
#define FOG_FLAGS int(bolt.w + 0.5)
#endif

// D290: the air's volume (kFroxelCS) along this pixel up to the view depth w (m): r, g how much of the haze's and the
// horizon's haze's light reaching the eye from there was scattered in cloud shade (0 to 1; 0 without the volume).
vec2 FroxelShade(float w) {
  if (frox.x < 0.5) return vec2(0.0);
  float s = sqrt(clamp(w / max(frox.y, 1.0), 0.0, 1.0)) * frox.z;  // (the slices before w)
  float z = clamp((s - 0.5) / frox.z, 0.5 / frox.z, 1.0 - 0.5 / frox.z);  // (each slice holds the sums to its far end)
  vec2 v = textureLod(froxelTex, vec3(gl_FragCoord.xy / view.xy, z), 0.0).rg;
  if (any(isnan(v)) || any(isinf(v))) return vec2(0.0);
  return clamp(v, 0.0, 1.0) * clamp(s, 0.0, 1.0);
}
// D290: the sun the clouds let through at the view depth w along this pixel (1 without the volume).
float FroxelSun(float w) {
  if (frox.x < 0.5) return 1.0;
  float z = clamp(sqrt(clamp(w / max(frox.y, 1.0), 0.0, 1.0)), 0.5 / frox.z, 1.0 - 0.5 / frox.z);
  float v = textureLod(froxelTex, vec3(gl_FragCoord.xy / view.xy, z), 0.0).b;
  return isnan(v) || isinf(v) ? 1.0 : clamp(v, 0.0, 1.0);
}
// D296: the air's light (rgb, before the exposure) between the eye and the view depth w along this pixel, and what
// shows through it (a), from the air's volume (to its reach: w past it reads its last slice). Each slice holds the sums
// to its far end; in front of the first slice's far end, from none.
vec4 AirAt(float w) {
  float s = sqrt(clamp(w / max(frox.y, 1.0), 0.0, 1.0)) * frox.z;
  float z = clamp((s - 0.5) / frox.z, 0.5 / frox.z, 1.0 - 0.5 / frox.z);
  vec4 v = textureLod(airTex, vec3(gl_FragCoord.xy / view.xy, z), 0.0);
  if (any(isnan(v)) || any(isinf(v))) return vec4(0.0, 0.0, 0.0, 1.0);
  float f = clamp(s, 0.0, 1.0);
  return vec4(max(v.rgb, vec3(0.0)) * f, mix(1.0, clamp(v.a, 0.0, 1.0), f));
}
// D296: the air's optical depth (each colour) along rd from `from` to `to` metres, the eye at eye_h over the sea: the
// molecules' and the haze's, as the volume has them (past its reach).
vec3 AirDepth(float eye_h, float dy, float from, float to) {
  if (to <= from) return vec3(0.0);
  float h0 = eye_h + dy * from;
  return vec3(5.802e-6, 13.558e-6, 33.1e-6) * haze_depth(1.0, 8000.0, h0, dy, to - from) +
         vec3(haze_depth(max(air_a.y, 0.0), max(air_a.z, 1.0), h0, dy, to - from));
}
// D290: how much of a haze's light (`base` its colour, `glow` the sun's glow added to it toward the sun) is the sun's
// own, and so is not there where the air is in a cloud's shadow: FROX_SIDE of its brightness (in the sun's colour)
// across the sun, more toward it (a forward phase: 0.7 across, 1.7 straight at it), and the glow. The rest is
// the sky's light, which the shade leaves. At most 85% of the haze's light.
#ifndef FROX_SIDE
#define FROX_SIDE 0.5
#endif
vec3 SunInHaze(vec3 base, vec3 glow, float cos_t) {
  const vec3 kLum = vec3(0.2126, 0.7152, 0.0722);
  vec3 sun_c = sun_color.rgb / max(dot(sun_color.rgb, kLum), 0.05);
  float phase = 0.7 + 1.0 * pow(max(cos_t, 0.0), 3.0);
  vec3 own = FROX_SIDE * dot(base, kLum) * sun_c * phase * clamp(sun_dir.w, 0.0, 1.0) * (1.0 - sun_color.w) + glow;
  return min(own, (base + glow) * 0.85);
}
// The drop that lands in the 32 cm square of the ground around xz now: xy where (metres), z how far through its
// second or so it is (0 to 1), w whether there is one (the more rain, the more squares have one).
//@ext sky.fog_ps.1
vec4 Drop(vec2 xz, float amount, float tsec) {
  vec2 id = floor(xz / 0.32);
#ifndef OLD_RAIN_HASH
  // D303: hashed by the cell round 512 (164 m: rings show within 45 m, so no two alike are seen) and by the drop's turn
  // round 256: the turn grew with the rain's clock to 6,800, and 2 km from the world's middle the cell to 6,000, and
  // h21 of either times 456 keeps a quarter or less of a fraction: the rings' places and which cells splash fell into
  // a few values. (OLD_RAIN_HASH: as before.)
  vec2 hid = mod(id, 512.0);
#else
  vec2 hid = id;
#endif
  float h = h21(hid), hh = h21(hid + 19.7);
  float rate = 1.1 + 0.8 * hh;
#ifndef OLD_PRECIP_FALL
  // D305: each cell's pace in steps of 256 drops an hour, so that when the rain's clock wraps at the hour the turn goes
  // back by whole 256s (hashed round 256: the same drop) and its ring goes on where it was; it jumped once an hour.
  rate = floor(rate * 14.0625 + 0.5) / 14.0625;
#endif
  float clock = tsec * rate + h * 7.0;
  float turn = floor(clock);
#ifndef OLD_RAIN_HASH
  float hturn = mod(turn, 256.0);
#else
  float hturn = turn;
#endif
  vec2 centre = id + 0.3 + 0.4 * vec2(h21(hid + hturn), h21(hid - hturn));
  return vec4(centre * 0.32, fract(clock), step(1.0 - amount * 0.6, h21(hid + hturn * 3.1)));
}
// D302: the snow. The light a white, rough surface facing N sends to the eye (before the exposure: times view.z here):
// the sky's from the sky-light cube's blurriest level that way (D291; the palette without it), the sun's by its angle
// as much as it reaches the place (sunlit, the game's shadow map) and the clouds leave it (D295), and the moon's. Snow
// reflects most of what falls on it (SNOW_ALBEDO): in the shade it is the sky's blue, in the sun its colour.
#ifndef SNOW_ALBEDO
#define SNOW_ALBEDO 0.85
#endif
#ifndef SNOW_SUN
#define SNOW_SUN 1.0
#endif
#ifndef SNOW_SKY
#define SNOW_SKY 1.0
#endif
#ifndef SNOW_SCENE
#define SNOW_SCENE 2.6
#endif
#ifndef SNOW_TINT
#define SNOW_TINT 0.1
#endif
// (The sky's light half greyed: snow's many scatterings whiten what it sends back, and the sky's blue alone with the
// sun's warmth made it lavender, run d295_b_deck.)
vec3 SnowSky(vec3 N) {
  vec3 c = mix(horizon_color.rgb, zenith_color.rgb, sqrt(clamp(N.y, 0.0, 1.0))) * view.z;
  if (sky_cube.z > 0.5) {
    vec3 q = textureLod(skyCubeTex, N, 3.0).rgb;
    if (!any(isnan(q)) && !any(isinf(q))) c = max(q, vec3(0.0));
  }
  return mix(c, vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), 0.5);
}
vec3 SnowLight(vec3 N, float sunlit) {
  vec3 ls = normalize(sun_dir.xyz), lm = normalize(moon_dir.xyz);
  float direct = clamp(world_light.x, 0.0, 1.0);
  vec3 sun = sun_color.rgb * sun_dir.w * (1.0 - sun_color.w) * max(dot(N, ls), 0.0) * sunlit * direct * SNOW_SUN;
  vec3 moon = moon_light.rgb * 3.0 * max(dot(N, lm), 0.0) * sunlit;
  return SNOW_ALBEDO * (SnowSky(N) * SNOW_SKY + (sun + moon) * view.z);
}
vec4 TexBSpline(sampler2D tex, vec2 uv);  // (D442, below)
// D494 (precip_c.x's 256): the lying snow from AtmosphereKit's CC0 snow textures (surface-weather.md 3.2, 3.4, 4.6,
// 4.7): its cover edge, normals and wind-swept drifts.
bool SnowKitTextures() { return mod(floor(precip_c.x / 256.0), 2.0) > 0.5; }
// D499 (precip_c.x's 1024; the owner chose "Brighter, then go on"): full cover read grey, about 0.7 of the horizon sky
// under an overcast where a white lying under a uniform sky reads about as bright as the sky above it or brighter
// (the owner's photos: near white). Why (SNOW_DBG3, run ro53): the scene's light round the pixel (SNOW_SCENE x the
// ground's light) was the brighter term almost everywhere and was held at 0.95 whatever the exposure, so in a bright
// overcast the snow was capped under the light it stands in; our own sky's term (the sky cube along the normal at a
// small mip) is not the hemisphere's light and fell under the sky as drawn. Not a bug of albedo twice, sRGB or the
// scatter's alpha. Now: the sky's light as the hemisphere gives it (the cube cosine-weighted over five ways) x the
// snow's albedo as a floor, and the cap the brighter of 0.95 and 1.15 x that (it rises only with the sky's light, so
// the snow never glows at night). And the kit's 5 m tiles read through a second look turned 37 degrees at 1.37 x the
// scale (the repeating dots in the close-up), the ground's grain through a thin layer at most 0.35 and broken by noise.
bool SnowBrighter() { return mod(floor(precip_c.x / 1024.0), 2.0) > 0.5; }
// The sky's light on a face up, cosine-weighted (straight up and four ways 50 degrees down from it), its luminance.
float SnowSkyHemi() {
  const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
  float s = dot(SnowSky(vec3(0.0, 1.0, 0.0)), kL) * 0.4;
  s += 0.15 * (dot(SnowSky(normalize(vec3(0.77, 0.64, 0.0))), kL) + dot(SnowSky(normalize(vec3(-0.77, 0.64, 0.0))), kL) +
               dot(SnowSky(normalize(vec3(0.0, 0.64, 0.77))), kL) + dot(SnowSky(normalize(vec3(0.0, 0.64, -0.77))), kL));
  return max(s, 0.0);
}
// D500 (precip_c.x's 2048; the owner: "Brighter, then go on", full cover "near the photos": clean, bright snow under
// an overcast, no clipping, no glow at night). What held the full cover dull and dotted (a debug view of the snow's stages, runs ro58: the
// snow's stages in strips through the same tonemap): its brightness was the brighter of our light and 2.6 x the scene
// round the pixel (five places 6 pixels apart), so it followed the ground's own texture under it (the dots, and the dark
// blotches where the ground is darker), at about 0.4 of the sky as seen (the sky 1.36, the snow 0.56 in the pass's
// units, level, in a blizzard); and the hollows' and the lee's factors (D302's, not the kit's) took the cover itself
// down, so with the kit's noise the full cover stayed partial in patches (snow_c 0.18 at its tenth percentile at 160 s
// looking down). Now: the snow lit by its sky as the eye sees it (a white, rough surface under an even sky sends back
// its albedo times that sky): the sky's light over the hemisphere (the cube, five ways) seen through the falling snow's
// own veil overhead (the veil's light, the haze greyed as the fog pass draws the snowfall, by how thick it is up to the
// cloud base), its colour that light's, nothing of the ground under it; and the cover the kit's alone (the lie times the
// slope's share, less the kit's noise and scatter), the hollows and the lee left to the snow's thickness.
#ifndef SNOW_FALL_EXT_ABOVE
#define SNOW_FALL_EXT_ABOVE 0.0025
#endif
bool SnowEven() { return mod(floor(precip_c.x / 2048.0), 2.0) > 0.5; }
// The light an up-facing snow at p sees from above (the pass's units, before the albedo): the sky's hemisphere through
// the snowfall's veil overhead. `haze` the fog's colour as this pass has it, `snowing` the snowfall here.
vec3 SnowSkyAbove(vec3 p, vec3 haze, float snowing) {
  const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
  vec3 hemi = 0.4 * SnowSky(vec3(0.0, 1.0, 0.0)) +
              0.15 * (SnowSky(normalize(vec3(0.77, 0.64, 0.0))) + SnowSky(normalize(vec3(-0.77, 0.64, 0.0))) +
                      SnowSky(normalize(vec3(0.0, 0.64, 0.77))) + SnowSky(normalize(vec3(0.0, 0.64, -0.77))));
  float base = cloud.z * max(misc.z, 1e-3);
  float up = clamp(base - (p.y - eye_world.w), 0.0, 4000.0);
  float t_up = exp(-SNOW_FALL_EXT_ABOVE * max(snowing, 0.0) * up);
  // (The haze's light is before the exposure, as the fog's `light` is: times view.z here, as SnowSky's is. Without it
  // the veil's light was a third of the sky's, the snow a dull grey: run ro60, 0.43 against the sky's 1.36.)
  vec3 veil = mix(haze, vec3(dot(haze, kL)), 0.6) * vec3(0.99, 1.02, 1.07) * view.z;
  vec3 c = mix(veil, max(hemi, vec3(0.0)), t_up);
  return any(isnan(c)) || any(isinf(c)) ? vec3(0.0) : c;
}
// D501 (precip_c.x's 4096; the owner: "keep the shading trick like the original game it comes from, but just make it
// look like it's 3D"): the lying snow's parallax through the snow's trail field (SnowTrail; AtmosphereKit
// surface-weather.md 3.3 and 3.4, as the original does it): the view marched down through the field from its resting
// top, 12 cm of snow at an interaction of 0.8, in the original's steps (min(max(depth x 100, 1) x 3, 64) of 0.75 /
// (steps - 1) in height, each min(...) x depth x 1.5 x cover^2 along the view over the ground / (its facing + 0.08)),
// the hit taken between the two last samples; every snow lookup after it at the place found. Only where a print is in
// the field (snow_f.w), within 30 m (faded from 20) and where a texel of it is wider than a pixel's footprint.
bool SnowMarch() { return mod(floor(precip_c.x / 4096.0), 2.0) > 0.5; }
// D504: the surface weather's mask marks the vehicles' bodies at 0.8 in its alpha while snow lies; no lying snow there
// (the cover map's 0.5 m texels, read on a moving tank's own faces, drew blocky white patches over its hull and tracks).
// D642 (precip_c.x's 1048576; the owner: "keep snow build-up off of the carrier deck, and just give it a light
// splattering instead"): where the surface mask's alpha is 0.2 the snow is a light broken speckle, no build-up.
// SNOW_DECK: how white its specks are (0 to 1).
#ifndef SNOW_DECK
#define SNOW_DECK 0.8
#endif
bool SnowDeckLight() { return mod(floor(precip_c.x / 1048576.0), 2.0) > 0.5; }
bool SnowOffVehicles() { return mod(floor(precip_c.x / 8192.0), 2.0) > 0.5; }
// D508 (precip_c.x's 16384): the snow on the tops of what stands (a fence's rail, a sandbag wall, a tank's track) found
// softly: the blocker map's four texels round the point, each as close as its top lies to the point's height, blended
// by where the point lies between them, the lookup pushed by the world's noise up to 0.35 m (as D498's shelter map).
// Without: the nearest of five texels' tops, texel by texel (white 0.5 m blocks and stairs on the far fences).
bool SnowTopsSoft() { return mod(floor(precip_c.x / 16384.0), 2.0) > 0.5; }
// D526 (precip_c.x's 32768; the owner: "Grass looks neon green, not painted white."): the mask's white grass (b) kept
// however high over the heightmap's ground it stands. The test below that leaves out a plant's mark on the ground
// (within 6 to 15 cm, 2 to 4 cm more a metre off) took whole blades for the ground past a few metres, so D447 and
// D448 never reached them; the foliage's dusting (r) keeps it.
bool SnowGrassBlades() { return mod(floor(precip_c.x / 32768.0), 2.0) > 0.5; }
// D535 (precip_c.x's 262144): the ground's haze where the snow thins. D428 draws the terrain's grass layer white,
// times the terrain's colour map (lime to yellow), so where the snow lies thin by rocks and on slopes the bare ground
// shows a bright yellow band. D447's ground test took only lime on ground facing up; with this, ground that is yellow to
// lime (any facing) where snow lies goes to the same grey, no brighter than the lying snow.
bool GroundHaze() { return mod(floor(precip_c.x / 262144.0), 2.0) > 0.5; }
// D543 (precip_c.x's 524288, a variant): D535's ground taken toward the lying snow's own lit colour (D428's albedo), by
// the snow's cover there, in place of grey, and held at the snow's brightness, not under it.
bool GroundHazeWhite() { return mod(floor(precip_c.x / 524288.0), 2.0) > 0.5; }
// D534 (precip_c.x's 131072): D448 two ways: white grass darker than the lying snow under the same light lifted toward
// it, as what is brighter is eased down.
bool GrassLift() { return mod(floor(precip_c.x / 131072.0), 2.0) > 0.5; }
#ifndef SNOW_TRAIL_DEPTH
#define SNOW_TRAIL_DEPTH 0.12
#endif
#ifndef SNOW_TRAIL_INTERACTION
#define SNOW_TRAIL_INTERACTION 0.8
#endif
float SnowTrailAt(vec2 xz) {
  if (snow_f.w < 0.5 || textureSize(snowTrailTex, 0).x <= 1) return 0.749;
  vec2 uv = (xz / max(snow_f.z, 1e-4) - snow_f.xy) / snow_f.w;
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || any(isnan(uv))) return 0.749;
  return textureLod(snowTrailTex, uv, 0.0).r;
}
// The offset (world x, z) from P to the snow's visible surface along the view `rd`; `hit` the field's height there.
vec2 SnowTrailMarch(vec3 p, vec3 rd, vec3 n, float cover_g, float fade, out float hit) {
  hit = SnowTrailAt(p.xz);
  float cov = clamp(cover_g * 1.85, 0.0, 1.0) * fade;
  if (cov <= 0.0 || hit >= 0.749) return vec2(0.0);
  const float steps = min(max(SNOW_TRAIL_DEPTH * 100.0, 1.0) * 3.0, 64.0);
  float dh = 0.75 / (steps - 1.0);
  vec2 st = dh * SNOW_TRAIL_INTERACTION * SNOW_TRAIL_DEPTH * 1.5 * cov * cov * rd.xz / (clamp(dot(-rd, n), 0.0, 1.0) + 0.08);
  float ray = 0.749, f = hit, ray0 = ray, f0 = f;
  vec2 q = p.xz, q0 = q;
  for (int i = 0; i < 64; ++i) {
    if (float(i) >= steps) break;
    if (f >= ray) {
      float a = f - ray, b = f0 - ray0;
      float w = a / max(a - b, 1e-5);
      hit = mix(f, f0, w);
      return mix(q, q0, w) - p.xz;
    }
    ray0 = ray, f0 = f, q0 = q;
    ray -= dh, q += st;
    f = SnowTrailAt(q);
  }
  hit = f;
  return q - p.xz;
}
// The kit's triplanar look (4.6): the xy and zy faces blended by |n.x|, then the xz by |n.y|, a tile every `tile` m,
// its mip by what a pixel spans there; the ground (n.y near 1) reads the xz alone, slopes blend the side faces in so
// the texture is not stretched down them.
vec4 SnowTri(sampler2D tex, vec3 p, vec3 n, float tile, float foot) {
  float sz = float(textureSize(tex, 0).x);
  float lod = max(log2(max(foot, 1e-5) * sz / tile), 0.0);
  vec4 top = textureLod(tex, p.xz / tile, lod);
  float wy = clamp((abs(n.y) - 0.55) / 0.4, 0.0, 1.0);
  if (wy > 0.999) return top;
  vec4 side = mix(textureLod(tex, p.zy / tile + 0.31, lod), textureLod(tex, p.xy / tile + 0.67, lod), abs(n.z) / max(abs(n.x) + abs(n.z), 1e-4));
  return mix(side, top, wy);
}
// A kit tile read twice when D499 is on: as it is and turned 37 degrees at 1.37 x the scale, averaged (no repeat).
vec4 SnowTri2(sampler2D tex, vec3 p, vec3 n, float tile, float foot) {
  vec4 a = SnowTri(tex, p, n, tile, foot);
  if (!SnowBrighter()) return a;
  vec3 q = vec3(0.7986 * p.x - 0.6018 * p.z, p.y, 0.6018 * p.x + 0.7986 * p.z) + vec3(17.3, 0.0, 5.9);
  return 0.5 * (a + SnowTri(tex, q, n, tile * 1.37, foot));
}
// D495: the snow's shelter map at xz (r the cover since the place was last under cover, g that cover's top); false
// past it.
// D498 (precip_c.x's 512; the owner: "Let's make sure we prevent visual bugs like this."): the map read softly. Its
// texel looked up through the world's noise (pushed up to 0.35 m: its edges dithered, no 0.5 m stairs) and its four
// texels blended; and where the map says the place is under cover now (b over 0.5 s) it is left to the fog pass's own
// look at the cover from the point itself. (The map looks from the terrain's height: on an airfield's pad or a deck
// over the terrain it found the pad itself over the ground and took the snow off a stepped square of open ground,
// run ro53.) Without: the nearest texel, as D495 first had it.
bool SnowShelterSoft() { return mod(floor(precip_c.x / 512.0), 2.0) > 0.5; }
bool SnowShelterAt(vec2 xz, out vec2 rg) {
  rg = vec2(1.0, -1e4);
  if (snow_d.w < 0.5 || textureSize(snowShelterTex, 0).x <= 1) return false;
  if (!SnowShelterSoft()) {
    vec2 t = xz / max(snow_d.z, 0.01) - snow_d.xy;
    if (any(lessThan(t, vec2(1.0))) || any(greaterThan(t, vec2(snow_d.w - 1.0))) || any(isnan(t))) return false;
    rg = textureLod(snowShelterTex, t / snow_d.w, 0.0).rg;
    return !(any(isnan(rg)) || any(isinf(rg)));
  }
  vec2 tw = vec2(0.7986 * xz.x - 0.6018 * xz.y, 0.6018 * xz.x + 0.7986 * xz.y);  // (SoftCoverTurn's: 37 degrees off the axes)
  vec2 j = vec2(vnoise(tw / 1.1 + vec2(3.7, 0.4)), vnoise(tw / 1.1 + vec2(8.2, 5.9))) - 0.5;
  vec2 t = (xz + j * 0.7) / max(snow_d.z, 0.01) - snow_d.xy - 0.5;
  if (any(lessThan(t, vec2(1.0))) || any(greaterThan(t, vec2(snow_d.w - 2.0))) || any(isnan(t))) return false;
  ivec2 i0 = ivec2(floor(t));
  vec2 f = t - vec2(i0);
  vec4 a = texelFetch(snowShelterTex, i0, 0), b1 = texelFetch(snowShelterTex, i0 + ivec2(1, 0), 0);
  vec4 c = texelFetch(snowShelterTex, i0 + ivec2(0, 1), 0), d = texelFetch(snowShelterTex, i0 + ivec2(1, 1), 0);
  vec4 s = mix(mix(a, b1, f.x), mix(c, d, f.x), f.y);
  if (any(isnan(s)) || any(isinf(s)) || s.b > 0.5) return false;
  rg = vec2(s.r, max(max(a.g, b1.g), max(c.g, d.g)));
  return true;
}
// D302: the snow cover the rain map holds at a place (its a), 0 outside it.
float SnowMapAt(vec2 xz) {
  vec2 n = vec2(textureSize(rainMapTex, 0));
  vec2 uv = (xz / max(rain_map.z, 1.0) - rain_map.xy) / max(n, vec2(1.0));
  vec2 e = min(uv, 1.0 - uv);
  float inside = smoothstep(0.0, 0.1, min(e.x, e.y));
  if (inside <= 0.0) return 0.0;
  float a = (FOG_FLAGS & 262144) != 0 ? TexBSpline(rainMapTex, clamp(uv, vec2(0.0), vec2(1.0))).a
                                              : textureLod(rainMapTex, clamp(uv, vec2(0.0), vec2(1.0)), 0.0).a;
  return clamp(a, 0.0, 1.0) * inside;
}
// D302: the world's point a pixel of the view holds (the view's depth there).
vec3 SnowPoint(vec2 px) {  // (px a pixel's middle, as gl_FragCoord)
  vec2 q = clamp(px, vec2(0.5), view.xy - 0.5);
  return eye_world.xyz + ViewRay(q) * (fog_b.x / max(texelFetch(depthTex, ivec2(q), 0).r, 1e-7));
}
// D302: how high over p the nearest thing between it and the light is, along the game's shadow map's light (its
// first cascade that holds p), in metres; 1e9 where nothing is (or no map). Covered()'s look up, kept as a height.
// (D304: the sun's shadow alone; CoverHeight below is the rain's and the snow's cover.)
float ShadowCoverHeight(vec3 p) {
  if (rain.y < 0.5) return 1e9;
  for (int i = 0; i < 3; ++i) {
    vec4 rx = cover_m[i * 3], ry = cover_m[i * 3 + 1], rz = cover_m[i * 3 + 2];
    vec2 at = vec2(dot(rx.xyz, p) + rx.w, dot(ry.xyz, p) + ry.w);
    if (abs(at.x) < 0.48 && abs(at.y) < 0.48) {
      float stored = textureLod(coverTex, vec3(at + 0.5, float(i)), 0.0).r;
      float len = max(length(rz.xyz), 1e-6);
      float d = dot(rz.xyz, p) + rz.w;
      if (d <= stored + 0.4 * len) return 1e9;
      return (d - stored) / len * abs(rz.y) / len;
    }
  }
  return 1e9;
}
// D304: how high over p the top of what covers it from the rain and the snow is (the blocker map's, where it reaches
// p: what stands over it along their way, 40 cm higher at the least), in metres; past the map the sun's shadow's as
// before; 1e9 where nothing is.
float CoverHeight(vec3 p) {
  float top;
  if (BlockTop(p, top)) return top > p.y + 0.4 ? top - p.y : 1e9;
  return ShadowCoverHeight(p);
}
// D433: the wet ground's gloss (the user, 12 Dec 2026, of a storm: "The ground wetness gets dark, but it's missing the
// gloss"), in puddles (the user, the same day, of the gloss over all the wet ground: "Let's have wet ground be sparse
// puddles of varying sizes where it's flat or the slope is less than a certain percentage. The puddle edges should be
// rounded, not sharp ... Right now, the entire terrain gets glossy, which gives it a fake plastic look"). This pass sees
// only the finished picture, so the water is laid on it here, not by the game's materials:
//  - where: WetPuddle, a mask on the world's x and z (its own value noise, two octaves turned apart, 3 m and 1.25 m,
//    and a 13 m one that gathers them into wetter and drier stretches; the CC0 puddle breakup noise, data/puddles,
//    for their edges' finer breakup; with the heightmap's hollows, where it has them), so the puddles stay where they
//    lie as the eye moves; nothing from the view's depth or the terrain's triangles; over a threshold that falls as
//    the ground is
//    soaked (soaked times open, D298): a few small ones in light rain, larger ones that join in a storm, shrinking
//    again as it dries; only where the ground is under WET_PUDDLE_SLOPE of slope (6%: a road's 2% crossfall still holds
//    water in its ruts, by some 5 to 8% it runs off, and the heightmap's facing is a few metres' mean, so the small
//    hollows on such a slope that would hold some are not seen), and not on what is green (grass); its edge a smooth
//    falloff over some 10 cm (rounded: the mask is smooth, its finest part weak), ringed by some 20 to 30 cm of
//    fully darkened ground (the damp soaked into it round the water);
//  - in the water: its colour toward water's measured (0.0208, 0.0186, 0.0162) by 0.35 of it, a near-mirror (a clear
//    coat of reflectance WET_GLOSS_F0 at normal incidence and roughness WET_GLOSS_ROUGH, 0.04, the original's measured
//    "specular 0.5" and roughness), level, rippled (WetRipple: the CC0 flipbook's rain rings, data/puddles, a tile
//    every 2.5 m at 30 frames a second, by the rain; its wind waves a tile every 1.6 m, by the wind); what it
//    mirrors: what stands round it (a short march through the view's depth) or the sky that way (the sky-light cube, or the palette without
//    it; the planar reflection where that is on and the ground lies near the sea's level), by Fresnel (Schlick); the
//    sun and the moon as glints (GGX with the height-correlated Smith term, the light widened by the disc's size), as
//    far as the game's shadow map (four looks round the place, softened), the view's depth toward the light (two
//    staggered looks, softened: a stepped edge to the sun's path at dusk, run wg_dusk) and the clouds leave them;
//  - out of it: the darkening alone (D298, D315). WET_SHEEN (0: none) would add that much of a broad, rough sheen
//    (roughness WET_SHEEN_ROUGH, no glints, no march: the sky alone, blurred), rougher on a coarse grain and on what is
//    green, none on what has no surface for a film (a tree's crown), WET_GLOSS_STEEP of it on what is steep: at 0.35
//    it laid a grey, milky wash over the wet sand and road and took the darkening back (runs wp2_light_true against
//    wp2_light_sheen0), the plastic look again; none looked the more real.
// What was looked at for the puddles' look (public pages only): Sebastien Lagarde's "Water drop" series on physically
// based wet surfaces (puddles as thick water: water's own reflectance and a flat facing; drying slower than the film
// round them), and the common practice of puddle masks from a height map or painted colour (Ben Cloward's GDC 2019
// talk on Anthem's shading, as described in a UE4 wet material breakdown; Bart Wronski's Digital Dragons 2014 slides
// on wet surfaces and rain ripples); and the measured puddle formula AtmosphereKit's surface weather documents (its
// docs/surface-weather.md 3.1: puddles where the facing is within some 18 degrees of up, under a sharp threshold of
// its breakup noise; its textures, CC0, are the two in data/puddles), kept to the owner's own asks above it: softer
// edges, sparser, of varying sizes, a slope's limit in percent. No code from any of them.
// Switched by the fog pass's flag 1024 (Sky's wet_gloss, native_x_renderer_wet_gloss): without it all as before;
// NXR_SKY_DEFINES=OLD_WET_GLOSS leaves it out of the shader (the same SPIR-V as before it).
#ifndef WET_GLOSS_F0
#define WET_GLOSS_F0 0.04
#endif
#ifndef WET_GLOSS_ROUGH
#define WET_GLOSS_ROUGH 0.04
#endif
#ifndef WET_GLOSS_STEEP
#define WET_GLOSS_STEEP 0.8
#endif
#ifndef WET_GLOSS_MAX
#define WET_GLOSS_MAX 4.0
#endif
#ifndef WET_GLOSS_BUMP
#define WET_GLOSS_BUMP 0.12
#endif
#ifndef WET_GLOSS_FAR
#define WET_GLOSS_FAR 150.0
#endif
#ifndef WET_GLOSS_GRAIN
#define WET_GLOSS_GRAIN 0.15
#endif
#ifndef WET_GLOSS_LEAFY
#define WET_GLOSS_LEAFY 0.12
#endif
#ifndef WET_GLOSS_GLINT
#define WET_GLOSS_GLINT 0.1
#endif
#ifndef WET_GLOSS_STEPS
#define WET_GLOSS_STEPS 16
#endif
#ifndef WET_PUDDLE_SLOPE
#define WET_PUDDLE_SLOPE 0.06
#endif
#ifndef WET_SHEEN
#define WET_SHEEN 0.0
#endif
#ifndef WET_SHEEN_ROUGH
#define WET_SHEEN_ROUGH 0.6
#endif
#ifndef OLD_WET_GLOSS
// A light's glint off the coat: the radiance (exposed, as `e` is) of a light from l whose light on a white rough
// surface facing it would be e (SnowLight's measure: the albedo times e), the coat's GGX alpha squared a2.
vec3 WetGlint(vec3 n, vec3 v, vec3 l, vec3 e, float a2) {
  float nol = dot(n, l);
  float nov = dot(n, v);
  if (nol <= 0.0 || nov <= 0.0 || dot(e, e) <= 0.0) return vec3(0.0);
  vec3 h = normalize(l + v);
  float noh = clamp(dot(n, h), 0.0, 1.0), voh = clamp(dot(v, h), 0.0, 1.0);
  float dd = noh * noh * (a2 - 1.0) + 1.0;
  float d = a2 / (3.14159265 * dd * dd);
  float vis = 0.5 / max(nol * sqrt(nov * nov * (1.0 - a2) + a2) + nov * sqrt(nol * nol * (1.0 - a2) + a2), 1e-5);
  float f = WET_GLOSS_F0 + (1.0 - WET_GLOSS_F0) * pow(1.0 - voh, 5.0);
  return e * (3.14159265 * d * vis * f * nol);  // (e is the irradiance over pi)
}
// How much of the light from l reaches P past what the view holds: twelve steps toward it through the view's depth,
// from 0.3 m growing by a third each (some 30 m in all), the first `j` (0 to 1) of a step on; by how far the way passes
// behind what is drawn (none from 0.3 m behind it, up to two steps thick), the least on the way; 1 where it leaves the
// view. (The game's shadow map is drawn along its own light, which at dusk is far higher than our sky's sun: by it the
// ground in a house's long evening shadow was lit, and glinted, run wg_dusk2_true. Its steps decided whole, the
// shadow's edge on the ground came out in stairs, run wg_dusk.)
float WetGlintReach(vec3 P, vec3 l, mat3 to_clip, float j) {
  float step_len = 0.3;
  vec3 X = P + l * (0.1 + 0.3 * j);
  float vis = 1.0;
  for (int i = 0; i < 12; ++i) {
    X += l * step_len;
    vec3 c = to_clip * (X - eye_world.xyz);
    if (c.z <= 0.05) break;
    vec2 uv = (c.xy / c.z - to_ndc.zw) / to_ndc.xy;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
    float dq = texelFetch(depthTex, ivec2(uv * (view.xy - 1.0)), 0).r;
    float wq = dq > 1e-6 ? fog_b.x / dq : 1e9;
    float behind = c.z - wq, thick = max(2.0, step_len * 2.0);
    if (wq > 1.5) vis = min(vis, 1.0 - smoothstep(0.03, 0.3, behind) * (1.0 - smoothstep(thick, 1.5 * thick, behind)));
    if (vis <= 0.0) break;
    step_len *= 1.33;
  }
  return vis;
}
// The terrain under P, from its heightmap (central differences two texels apart, the four reads of one gather each:
// smooth across the heightmap's texels, so its facing does not show them, nor the terrain's triangles): its facing, how much P is on it (whole within 0.3 m, none from 0.9 m, as the snow's hollows) and how far its
// level there lies under the four round (a hollow: positive). False without the heightmap.
// D442: the ground's maps read smoothly (flag 262144, native_x_renderer_smooth_ground): coarse maps read bilinearly
// and then cut by a threshold drew straight edges and corners in the wetness, the puddles and the snow (the owner, 12
// Dec 2026: "make sure wetness and snow on ground doesn't show those weird blocky artifacts"). A bilinear field is
// linear within each texel, so any level line through it is a polygon on the texel grid. A cubic B-spline is smooth
// to its second difference: level lines through it are curves.
bool SmoothGround() { return (FOG_FLAGS & 262144) != 0; }
// The cubic B-spline's weights for a fraction f, for texels -1 .. +2, and their first and second derivatives.
void BSplineW(float f, out vec4 w, out vec4 d, out vec4 dd) {
  float g = 1.0 - f;
  w = vec4(g * g * g, 3.0 * f * f * f - 6.0 * f * f + 4.0, -3.0 * f * f * f + 3.0 * f * f + 3.0 * f + 1.0, f * f * f) / 6.0;
  d = vec4(-0.5 * g * g, 1.5 * f * f - 2.0 * f, -1.5 * f * f + f + 0.5, 0.5 * f * f);
  dd = vec4(g, 3.0 * f - 2.0, 1.0 - 3.0 * f, f);
}
// A filtered texture's cubic B-spline at uv (0 to 1) from four bilinear looks (the weights folded into where each
// look falls between two texels), at mip 0.
vec4 TexBSpline(sampler2D tex, vec2 uv) {
  vec2 n = vec2(textureSize(tex, 0));
  vec2 t = uv * n - 0.5, i = floor(t), f = t - i;
  vec4 wx, wy, d, dd;
  BSplineW(f.x, wx, d, dd);
  BSplineW(f.y, wy, d, dd);
  vec2 g0 = vec2(wx.x + wx.y, wy.x + wy.y), g1 = vec2(wx.z + wx.w, wy.z + wy.w);
  vec2 h0 = (i - 0.5 + vec2(wx.y, wy.y) / max(g0, vec2(1e-6))) / n, h1 = (i + 1.5 + vec2(wx.w, wy.w) / max(g1, vec2(1e-6))) / n;
  return g0.y * (g0.x * textureLod(tex, h0, 0.0) + g1.x * textureLod(tex, vec2(h1.x, h0.y), 0.0)) +
         g1.y * (g0.x * textureLod(tex, vec2(h0.x, h1.y), 0.0) + g1.x * textureLod(tex, h1, 0.0));
}
// The terrain's height (m), its slope (dh/dx, dh/dz) and its Laplacian (1/m) at xz by a cubic B-spline over the 4 x 4
// heightmap texels round it.
void TerrainSmooth(vec2 xz, out float h, out vec2 grad, out float lap) {
  vec2 g = (xz - terr_offset.xz) / terr_scale.xz;
  vec2 t = (g * terr_uv.xy + terr_uv.zw) * terr.x - 0.5;
  vec2 i = floor(t), f = t - i;
  vec4 wx, dx, ddx, wy, dy, ddy;
  BSplineW(f.x, wx, dx, ddx);
  BSplineW(f.y, wy, dy, ddy);
  float hv = 0.0, hx = 0.0, hy = 0.0, hxx = 0.0, hyy = 0.0;
  int last = int(terr.x) - 1;
  for (int b = 0; b < 4; ++b) {
    float rv = 0.0, rx = 0.0, rxx = 0.0;
    for (int a = 0; a < 4; ++a) {
      ivec2 q = clamp(ivec2(i) + ivec2(a - 1, b - 1), ivec2(0), ivec2(last));
      // (At the texel's middle, not texelFetch: the host's safe fetch takes 2D coordinates only.)
      float v = TerrainDecode(textureLod(heightTex, vec3((vec2(q) + 0.5) / terr.x, 0.0), 0.0).r);
      rv += wx[a] * v, rx += dx[a] * v, rxx += ddx[a] * v;
    }
    hv += wy[b] * rv, hx += wy[b] * rx, hxx += wy[b] * rxx, hy += dy[b] * rv, hyy += ddy[b] * rv;
  }
  // (Texels a metre: t grows by terr_uv * terr.x / terr_scale a metre.)
  vec2 k = terr_uv.xy * terr.x / terr_scale.xz;
  h = hv * terr_scale.y + terr_offset.y;
  grad = vec2(hx, hy) * k * terr_scale.y;
  lap = (hxx * k.x * k.x + hyy * k.y * k.y) * terr_scale.y;
}
// How much of p is under cover, softly: the blocker map's (or the shadow map's) cover looked up at eight places in a
// disc of 0.45 m round p, turned and pushed by the world's own noise (a 1.7 m and a 0.6 m field), so a dry place under
// a roof or by a fence has a soft, uneven edge some tens of centimetres wide, not the map's square texels.
float CoveredSoft(vec3 p) {
  if (!SmoothGround()) return Covered(p);
  vec2 warp = vec2(vnoise(p.xz / 1.7), vnoise(p.xz / 1.7 + vec2(7.3, 1.9))) - 0.5;
  warp += 0.5 * (vec2(vnoise(p.xz / 0.6 + vec2(3.1, 5.7)), vnoise(p.xz / 0.6 + vec2(9.4, 2.2))) - 0.5);
  vec3 c = p + vec3(warp.x, 0.0, warp.y) * 0.5;
  float a0 = vnoise(p.xz / 2.3 + vec2(1.7, 8.1)) * 6.2831853, sum = 0.0;
  for (int k = 0; k < 8; ++k) {
    float a = a0 + 2.3999632 * float(k), r = 0.45 * sqrt((float(k) + 0.5) / 8.0);
    sum += Covered(c + vec3(cos(a), 0.0, sin(a)) * r);
  }
  return smoothstep(0.1, 0.9, sum / 8.0);
}
// D445: the cover's edges soft by tens of centimetres on walls and under the snow (flag 524288,
// native_x_renderer_soft_cover). The blocker map is a grid of texels a few tens of centimetres across; one look at it
// per pixel cuts a wall's wetness, or the snow by a fence, along that grid (the owner, 12 Dec 2026, of runs pp_r4 and
// pp_blk3: light rectangles on the corrugated wall, angular green strips along the fence).
bool SoftCover() { return (FOG_FLAGS & 524288) != 0; }
// A domain turned 37 degrees off the world's axes (value noise's lattice would line its features up with x and z).
vec2 SoftCoverTurn(vec2 xz) { return vec2(0.7986 * xz.x - 0.6018 * xz.y, 0.6018 * xz.x + 0.7986 * xz.y); }
// How open a wall's face at P is to the rain, softly: the cover looked up in the air in front of the face (out along
// its level facing by 0.6 m, or a texel and a half, so no look falls in the wall's own footprint), at twelve places
// spread 1.2 m either way along the face and 0.4 m up and down, their spread pushed by the world's noise, and eased.
// Only the face's level direction is used (from the view's depth: on a wall, its plane), never its light.
float WallOpenSoft(vec3 P, vec3 facing, vec3 rd) {
  vec2 nh = facing.xz;
  if (dot(nh, nh) < 1e-4) nh = -rd.xz;
  nh = normalize(nh + vec2(1e-6));
  vec2 tg = vec2(-nh.y, nh.x);
  float out_by = max(0.6, 1.5 * block_b.z);
  vec2 w = SoftCoverTurn(P.xz) + vec2(0.0, 0.7 * P.y);
  float j = vnoise(w / 1.3 + vec2(3.3, 0.6)), jh = vnoise(w / 0.9 + vec2(8.1, 2.4));
  float sum = 0.0, wsum = 0.0;
  for (int k = 0; k < 12; ++k) {
    float s = ((float(k) + j) / 12.0 * 2.0 - 1.0) * 1.2;
    float h = (fract(float(k) * 0.618034 + jh) - 0.5) * 0.8;
    float wk = 1.0 - 0.6 * abs(s) / 1.2;  // (a tent: the near looks count more)
    vec3 q = P + vec3(nh.x, 0.0, nh.y) * out_by + vec3(tg.x, 0.0, tg.y) * s + vec3(0.0, 0.3 + h, 0.0);
    sum += wk * Covered(q), wsum += wk;
  }
  return 1.0 - smoothstep(0.15, 0.85, sum / max(wsum, 1e-4));
}
#ifndef SNOW_ROOF
#define SNOW_ROOF 6.0
#endif
// How much the snow at p (lifted off what it lies on) is kept off by cover, softly: as the D442 disc, but over
// twelve places in a 0.9 m disc, pushed by the world's noise in three sizes (1.7, 0.6 and 0.25 m, off the world's
// axes), and eased about a threshold the noise moves, so a sheltered strip's edge is uneven and some 30 to 60 cm wide.
// A place counts as kept off as D442's did (what stands over it, 0.9 m up or more and within the limit).
float SnowCoverSoftR(vec3 q0, float radius);
float SnowCoverSoft(vec3 q0) { return SnowCoverSoftR(q0, 0.9); }
float SnowCoverSoftR(vec3 q0, float radius) {
  vec2 t = SoftCoverTurn(q0.xz);
  vec2 warp = vec2(vnoise(t / 1.7), vnoise(t / 1.7 + vec2(7.3, 1.9))) - 0.5;
  warp += 0.5 * (vec2(vnoise(t / 0.6 + vec2(3.1, 5.7)), vnoise(t / 0.6 + vec2(9.4, 2.2))) - 0.5);
  warp += 0.3 * (vec2(vnoise(t / 0.25 + vec2(5.5, 1.1)), vnoise(t / 0.25 + vec2(2.6, 6.3))) - 0.5);
  vec3 q = q0 + vec3(warp.x, 0.0, warp.y) * 0.6;
  float a0 = vnoise(t / 2.3 + vec2(1.7, 8.1)) * 6.2831853, kept = 0.0;
  for (int k = 0; k < 12; ++k) {
    float a = a0 + 2.3999632 * float(k), r = radius * sqrt((float(k) + 0.5) / 12.0);
    vec3 qk = q + vec3(cos(a), 0.0, sin(a)) * r;
    // (D625: CoverHeight's own BlockTop and the limit's, one look: the same texel.)
    float tk;
    bool in_map = BlockTop(qk, tk);
    float rk = in_map ? (tk > qk.y + 0.4 ? tk - qk.y : 1e9) : ShadowCoverHeight(qk);
    float lk = in_map ? 1e8 : SNOW_ROOF;
    kept += rk > 0.9 && rk < lk ? 0.0 : 1.0;
  }
  float edge = 0.5 + 0.25 * (vnoise(t / 0.45 + vec2(4.4, 9.9)) - 0.5);
  return smoothstep(edge - 0.4, edge + 0.4, kept / 12.0);
}
// D447 to D450: the surface weather's mask at a pixel (the renderer's DrawSurfaceMask, pixel for pixel with the view's
// depth): r foliage the snow dusts, g roads it keeps off, b the grass drawn white in snow; 0 without it.
bool SurfaceFlag(int bit) { return (FOG_FLAGS & bit) != 0; }
vec4 SurfaceMaskAt(vec2 px) {
  ivec2 n = textureSize(surfaceMaskTex, 0);
  if (n.x <= 1) return vec4(0.0);
  return texelFetch(surfaceMaskTex, clamp(ivec2(px), ivec2(0), n - 1), 0);
}
// D450: how much of the ground within `radius` m of the pixel round P (seen `seen` m off, a pixel spanning `foot` m
// there) is road, smoothly: twelve looks at the mask in a disc on the screen of that many metres (a golden-angle
// spiral turned by the world's noise), each counted only as much as its depth lies within a road's width of P's (so a
// road behind a near thing does not reach round it).
float RoadNear(vec3 P, float seen, float foot, float radius) {
  float rp = clamp(radius / max(foot, 1e-4), 1.0, 48.0);
  float a0 = vnoise(SoftCoverTurn(P.xz) / 1.9 + vec2(2.2, 7.7)) * 6.2831853, sum = 0.0, wsum = 0.0;
  vec2 lim = view.xy - 1.0;
  // (D456: the mask's twelve looks first, and the depths only where one of them is road: away from the roads, most of
  // the snow, the result is 0 either way, with twelve looks a pixel instead of twenty-five. The same result.)
  vec2 qs[12];
  float gs[12], any_g = 0.0;
  for (int k = 0; k < 12; ++k) {
    float a = a0 + 2.3999632 * float(k), r = rp * sqrt((float(k) + 0.5) / 12.0);
    qs[k] = clamp(gl_FragCoord.xy + r * vec2(cos(a), sin(a)), vec2(0.5), lim);
    gs[k] = SurfaceMaskAt(qs[k]).g, any_g += gs[k];
  }
  if (any_g <= 0.0) return 0.0;
  float w0 = fog_b.x / max(texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r, 1e-7);
  for (int k = 0; k < 12; ++k) {
    float dq = texelFetch(depthTex, ivec2(qs[k]), 0).r;
    float wq = dq > 1e-6 ? fog_b.x / dq : 1e9;
    float wk = 1.0 - smoothstep(0.5 * radius, 1.5 * radius, abs(wq - w0));
    sum += wk * gs[k], wsum += wk;
  }
  return sum / max(wsum, 1e-4);
}
// D456: how much of the ground round the pixel is road, as a smooth blur of the mask over about `radius` m: the mask's
// mips (box-filtered, made each frame) read by a cubic B-spline (four bilinear looks a level) at the level whose texels
// are some 0.77 of the radius in pixels, two levels blended by the fraction between. A clean, soft ramp across the
// road's edge with no steps and no warp (D450's twelve looks in a disc turned by the world's noise drew each step of
// the result as a copy of the road's edge shifted by a turning offset: wavy, "melted" edges).
float MaskBSplineG(vec2 uv, int lod) {
  vec2 n = vec2(textureSize(surfaceMaskTex, lod));
  vec2 st = uv * n - 0.5, i = floor(st), f = st - i;
  vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
  vec2 w3 = f * f * f / 6.0, w2 = 1.0 - w0 - w1 - w3;
  vec2 s0 = w0 + w1, s1 = w2 + w3;
  vec2 c0 = (i - 0.5 + w1 / max(s0, 1e-6)) / n, c1 = (i + 1.5 + w3 / max(s1, 1e-6)) / n;
  float l = float(lod);
  return s0.y * (s0.x * textureLod(surfaceMaskTex, vec2(c0.x, c0.y), l).g + s1.x * textureLod(surfaceMaskTex, vec2(c1.x, c0.y), l).g) +
         s1.y * (s0.x * textureLod(surfaceMaskTex, vec2(c0.x, c1.y), l).g + s1.x * textureLod(surfaceMaskTex, vec2(c1.x, c1.y), l).g);
}
float RoadNearSmooth(float foot, float radius) {
  int levels = textureQueryLevels(surfaceMaskTex);
  vec2 uv = gl_FragCoord.xy / vec2(textureSize(surfaceMaskTex, 0));
  float rp = clamp(radius / max(foot, 1e-4), 1.0, 128.0);
  float lod = clamp(log2(rp * 0.77), 0.0, float(levels - 1));
  int l0 = int(floor(lod));
  float a = MaskBSplineG(uv, l0);
  return l0 + 1 < levels ? mix(a, MaskBSplineG(uv, l0 + 1), lod - float(l0)) : a;
}
// D668 (block_c.w's 1; the owner: "The snow should exist in-world, not as a screen-space effect, which makes carrier
// decks and road paths glitch in and out"): what the lying snow lies on is read from maps of the world, not from what
// the view happens to show: the roads from a map of the level seen from above, the tops from the blocker map, which
// keeps what is out of view.
bool SnowInWorld() { return mod(block_c.w, 2.0) > 0.5; }
bool SnowGrassSpeckle() { return mod(floor(block_c.w / 2.0), 2.0) > 0.5; }  // D669
// How much of the ground round P is road over about `radius` m, as RoadNearSmooth (the mips by a cubic B-spline), from
// the roads' map: the same from any eye, whatever stands before the road. Only on the ground (a bridge over a road is not it).
float RoadMapBSpline(vec2 uv, int lod) {
  vec2 n = vec2(textureSize(roadMapTex, lod));
  vec2 st = uv * n - 0.5, i = floor(st), f = st - i;
  vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
  vec2 w3 = f * f * f / 6.0, w2 = 1.0 - w0 - w1 - w3;
  vec2 s0 = w0 + w1, s1 = w2 + w3;
  vec2 c0 = (i - 0.5 + w1 / max(s0, 1e-6)) / n, c1 = (i + 1.5 + w3 / max(s1, 1e-6)) / n;
  float l = float(lod);
  return s0.y * (s0.x * textureLod(roadMapTex, c0, l).r + s1.x * textureLod(roadMapTex, vec2(c1.x, c0.y), l).r) +
         s1.y * (s0.x * textureLod(roadMapTex, vec2(c0.x, c1.y), l).r + s1.x * textureLod(roadMapTex, c1, l).r);
}
float TerrainHeightAtP(vec2 xz);
float RoadNearWorld(vec3 P, float seen, float foot, float radius) {
  int n = textureSize(roadMapTex, 0).x;
  if (n <= 1 || terr.z <= 0.5) return 0.0;
  vec2 uv = (P.xz - terr_offset.xz) / terr_scale.xz * terr_uv.xy + terr_uv.zw;
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
  float texel = terr_scale.x / max(terr_uv.x * float(n), 1e-6);  // (m)
  int levels = textureQueryLevels(roadMapTex);
  float lod = clamp(log2(max(radius, foot) * 0.77 / max(abs(texel), 1e-4)), 0.0, float(levels - 1));
  int l0 = int(floor(lod));
  float a = RoadMapBSpline(uv, l0);
  if (l0 + 1 < levels) a = mix(a, RoadMapBSpline(uv, l0 + 1), lod - float(l0));
  if (a <= 0.0) return 0.0;
  return a * (1.0 - smoothstep(1.0 + 0.03 * seen, 2.0 + 0.06 * seen, abs(P.y - TerrainHeightAtP(P.xz))));
}
// D446: the slope (xz) the drops' own rings give the water at xz (the owner: "the rings should form from the impact
// for each splash, so they match up"): each ring born where a puddle's splash was (RainRings: the nine cells round
// xz), at the clock now (precip_b.z, the particles' own, mod 4096 s); it spreads from nothing to its final diameter
// over its life, fading in over its first tenth and out over the rest (impact_splash's ripple rings): one crest and
// trough 1.2 cm wide, as wide as the pixel's footprint where that is more (and as much fainter: its slope's area kept).
vec2 ImpactRings(vec2 xz, float now, float foot) {
  ivec2 c0 = ivec2(floor(xz / 0.125));
  float w = max(0.012, foot);
  float amp = 0.5 * 0.012 / w;
  vec2 slope = vec2(0.0);
  for (int j = -1; j <= 1; ++j)
    for (int i = -1; i <= 1; ++i) {
      ivec2 c = (c0 + ivec2(i, j)) & ivec2(255);
      vec4 r = g_rain_rings[c.y * 256 + c.x];
      float life = fract(r.w), dia = floor(r.w) * 0.001;
      float age = now - r.z;
      if (age < 0.0) age += 4096.0;
      if (life <= 0.0 || age > life) continue;
      float f = age / life;
      vec2 d = xz - r.xy;
      float rr = length(d);
      float R = 0.5 * dia * mix(0.05, 1.0, f);
      float x = (rr - R) / w;
      if (abs(x) >= 1.0 || rr < 1e-4) continue;
      float a = amp * smoothstep(0.0, 0.1, f) * (1.0 - smoothstep(0.1, 1.0, f));
      slope += (d / rr) * sin(3.14159265 * x) * a;
    }
  return slope;
}
// (D625: the height where the pixel's place is, asked by the snow's facing, WetTerrain and the plants' gate: its last
// look kept, the same function of the same place.)
bool thp_has = false;
vec2 thp_at = vec2(0.0);
float thp_v = 0.0;
float TerrainHeightAtP(vec2 xz) {
  if (!(thp_has && all(equal(xz, thp_at)))) thp_v = TerrainHeightGather(xz), thp_at = xz, thp_has = true;
  return thp_v;
}
bool WetTerrainCalc(vec3 P, out vec3 nt, out float on_ground, out float hollow) {
  nt = vec3(0.0, 1.0, 0.0);
  on_ground = 0.0;
  hollow = 0.0;
  if (terr.z <= 0.5) return false;
  vec2 tex = terr_scale.xz / max(terr_uv.xy * terr.x, vec2(1e-6));
  vec2 e = 2.0 * abs(tex);
  if (SmoothGround()) {
    // D442: the facing and the hollows from the B-spline (no texel's edge in them); on the ground by the drawn height.
    float hs, lap;
    vec2 grad;
    TerrainSmooth(P.xz, hs, grad, lap);
    float h0 = TerrainHeightAtP(P.xz);
    vec3 n = normalize(vec3(-grad.x, 1.0, -grad.y));
    if (any(isnan(n)) || isnan(h0) || isnan(lap)) return false;
    nt = n;
    float seen_here = length(P - eye_world.xyz);  // (as SnowSmoothFacing: the coarse far terrain stands off the map)
    on_ground = 1.0 - smoothstep(1.0 + 0.03 * seen_here, 3.0 + 0.08 * seen_here, abs(P.y - h0));
    hollow = 0.25 * dot(e, e) * 0.5 * lap;  // (the four looks 2 texels out less the middle, as below: e^2 / 4 the Laplacian)
    return true;
  }
  float hx0 = TerrainHeightGather(P.xz - vec2(e.x, 0.0)), hx1 = TerrainHeightGather(P.xz + vec2(e.x, 0.0));
  float hz0 = TerrainHeightGather(P.xz - vec2(0.0, e.y)), hz1 = TerrainHeightGather(P.xz + vec2(0.0, e.y));
  float h0 = TerrainHeightAtP(P.xz);
  float avg = 0.25 * (hx0 + hx1 + hz0 + hz1);
  vec3 n = normalize(vec3(-(hx1 - hx0) / (2.0 * max(e.x, 1e-3)), 1.0, -(hz1 - hz0) / (2.0 * max(e.y, 1e-3))));
  if (any(isnan(n)) || isnan(avg) || isnan(h0)) return false;
  nt = n;
  on_ground = 1.0 - smoothstep(0.3, 0.9, abs(P.y - h0));
  hollow = avg - h0;
  return true;
}
// (D625: WetTerrain's last answer kept: the lying snow's facing, the surface weather's plants and lime, the puddles ask
// it at the same place.)
bool wt_has = false, wt_ok = false;
vec3 wt_at = vec3(0.0), wt_nt = vec3(0.0, 1.0, 0.0);
float wt_on = 0.0, wt_hol = 0.0;
bool WetTerrain(vec3 P, out vec3 nt, out float on_ground, out float hollow) {
  if (!(wt_has && all(equal(P, wt_at)))) {
    wt_ok = WetTerrainCalc(P, wt_nt, wt_on, wt_hol);
    wt_at = P, wt_has = true;
  }
  nt = wt_nt, on_ground = wt_on, hollow = wt_hol;
  return wt_ok;
}
// How green the picture is at px (its green over the brighter of its red and blue): grass and leaves, whose blades hold
// drops and no film.
float WetLeafy(vec3 c0) {
  float l0 = dot(c0, vec3(0.2126, 0.7152, 0.0722));
  return smoothstep(0.04, 0.2, (c0.g - max(c0.r, c0.b)) / max(l0 + 0.05, 0.05));
}
float WallRunoff(vec3 P, vec3 n, float wet, float rain, float tsec, float foot, float more);
// D436: water running down a wet wall or steep face (AtmosphereKit surface-weather.md 4.4 and 4.5, the measured
// drips and film, written from their numbers): the CC0 drip noise (data/particles: r a streak, a its timing) on the
// face's own plane, a tile every 1.5 m stretched twice down it, scrolled down (speed 64 x 0.005 a second of the tile);
// the face's facing only picks the plane, blended between the two (x and z) by its facing to the fourth (no seam where
// a curved face turns, and no facet of the view's depth shows: the facing is not lit by, only used to weigh); faces
// within 30 degrees of level have none. The film over it (0 to 0.8) where the streak runs, at the wetness wet.
// `foot` the metres a pixel spans there (the texture's mip by it: no sparkle far off).
float WallRunoff(vec3 P, vec3 n, float wet, float rain, float tsec, float foot) { return WallRunoff(P, n, wet, rain, tsec, foot, 0.0); }
// (D467: `more` 0 to 1 the run-off from an opening above: its streaks' multiplier up by as much as 0.45.)
float WallRunoff(vec3 P, vec3 n, float wet, float rain, float tsec, float foot, float more) {
  if (textureSize(dripTex, 0).x <= 1) return 0.0;
  float steep = clamp((1.0 - abs(n.y)) * 3.0 - 1.5, 0.0, 1.0);
  if (steep <= 0.0 || wet <= 0.05) return 0.0;
  const float kPorosity = 0.3, kTile = 1.5;
  float r = clamp(rain + 0.05, 0.0, 1.0);
  vec2 w = vec2(pow(abs(n.x), 4.0), pow(abs(n.z), 4.0));
  w /= max(w.x + w.y, 1e-4);
  float scroll = fract(tsec * 64.0 * 0.005);
  float lod = max(log2(foot * float(textureSize(dripTex, 0).x) / kTile), 0.0);
  float film = 0.0;
  for (int k = 0; k < 2; ++k) {
    float wk = k == 0 ? w.x : w.y;
    if (wk < 0.02) continue;
    vec2 uv = vec2(k == 0 ? P.z : P.x, -0.5 * P.y) / kTile;
    vec4 s1 = textureLod(dripTex, uv - vec2(0.0, scroll), lod);
    vec4 s2 = textureLod(dripTex, uv + vec2(r * 0.01 * (s1.r - 0.5), 0.0), lod);
    float drip = s2.r * ((0.2 - 0.6 * s1.a) * r + 0.9) - 1.0 + (0.5 + 0.04 * kPorosity) * steep * (1.0 + 0.45 * more);
    film += wk * clamp(clamp(wet * wet * max(drip, 0.0), 0.0, 1.0) * (25.0 - 22.0 * kPorosity), 0.0, 1.0) * 0.8;
  }
  return film;
}
// D467: how much a wall's pixel at P (facing n) lies under an opening the view shows (a window, a slit, a hole in a
// damaged wall): along the face up to 1.6 m over it, the open air seen through the face (what the view shows there
// well behind it), with the face solid again over that (a lintel: not the top of a wall against the sky or the far
// hills). 1 just under its sill, less further down; 0 none.
float OpeningAbove(vec3 P, vec3 n) {
  mat3 to_clip = inverse(transpose(mat3(inv0.xyz, inv1.xyz, inv2.xyz)));
  int first_open = -1;
  for (int k = 0; k < 6; ++k) {
    float h = 0.15 + 0.3 * float(k);
    vec3 c = to_clip * (P + n * 0.03 + vec3(0.0, h, 0.0) - eye_world.xyz);
    if (c.z <= 0.3) return 0.0;
    vec2 uv = (c.xy / c.z - to_ndc.zw) / to_ndc.xy;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
    float dq = texelFetch(depthTex, ivec2(uv * (view.xy - 1.0)), 0).r;
    float wq = dq > 1e-6 ? fog_b.x / dq : 1e9;
    bool open = wq > c.z + max(0.4, 0.05 * c.z);
    if (open && first_open < 0) {
      if (dq <= 1e-6) return 0.0;  // (the sky over it: a wall's top, no opening)
      first_open = k;
    } else if (!open && first_open >= 0) {
      if (abs(wq - c.z) > 0.3 + 0.03 * c.z) return 0.0;  // (something in front: not known)
      return 1.0 - 0.15 * float(first_open);  // (a lintel over the open air)
    } else if (!open && abs(wq - c.z) > 0.3 + 0.03 * c.z) {
      return 0.0;  // (something in front of the face: not known)
    }
  }
  return 0.0;
}
// D453: raindrops beaded on wet walls, windows and the sides of things (AtmosphereKit structure_weather's measured
// beads, written from its numbers): the CC0 drops' texture (data/lens) on the face's own plane as WallRunoff's, a tile
// of 3 x 0.7 m, twice the rain's amount of its drops shown, each on its own phase (alpha) at the drips' pace (64 x 0.005
// a second); their normal (intensity 4, rg) returned as how much each bead faces up (x, -1 to 1) and its body (y, 0 to
// 1). None on faces within 30 degrees of level, none past 30 m (its mip by what a pixel spans).
vec2 WallBeads(vec3 P, vec3 n, float rain, float tsec, float foot) {
  if (textureSize(beadTex, 0).x <= 1) return vec2(0.0);
  float steep = clamp((1.0 - abs(n.y)) * 3.0 - 1.5, 0.0, 1.0);
  float amount = clamp(rain * 2.0, 0.0, 1.0);
  if (steep <= 0.0 || amount <= 0.0) return vec2(0.0);
  const float kTile = 3.0 * 0.7;
  vec2 w = vec2(pow(abs(n.x), 4.0), pow(abs(n.z), 4.0));
  w /= max(w.x + w.y, 1e-4);
  float lod = max(log2(foot * float(textureSize(beadTex, 0).x) / kTile), 0.0);
  float pace = fract(tsec * 64.0 * 0.005);
  vec2 out_b = vec2(0.0);
  for (int k = 0; k < 2; ++k) {
    float wk = k == 0 ? w.x : w.y;
    if (wk < 0.02) continue;
    vec2 uv = vec2(k == 0 ? P.z : P.x, -P.y) / kTile;
    vec4 d = textureLod(beadTex, uv, lod);
    float life = fract(d.a - pace);
    float body = smoothstep(0.15, 0.6, d.b) * smoothstep(0.0, 0.04, life) * (1.0 - smoothstep(0.9 * amount, amount, life));
    out_b += wk * vec2(clamp(-(d.g * 2.0 - 1.0) * 4.0, -1.0, 1.0) * body, body);
  }
  return out_b * steep;
}
// D646 (precip_c.x's 2097152; the owner, of a rock's snow ending along its large flat faces: "Soften edges"): how much
// what P lies on faces up, blended over the faces within SNOW_EDGE_R of it: the view's depth's facing at 24 places
// round the pixel, each by how near it lies (nothing at the rim) and how little it turns from P's own face (a box's side
// is not its top's). The places' pattern never turns: eight turned by the world's noise drew each place's crossing of a
// face's edge as a hard curved shard (run tank647b).
bool SnowEdgesSoft() { return mod(floor(precip_c.x / 2097152.0), 2.0) > 0.5; }
#ifndef SNOW_EDGE_R
#define SNOW_EDGE_R 0.45
#endif
float SnowUpSoft(vec3 P, vec3 n0, vec3 rd, float seen) {
  vec2 px = gl_FragCoord.xy;
  float span = seen * length(normalize(ViewRay(px + vec2(0.0, 1.0))) - rd);
  float r_px = min(SNOW_EDGE_R / max(span, 1e-5), 0.12 * view.y);
  if (r_px < 2.0) return n0.y;
  // (The faces further apart further off, as D302's: the stored depth's steps.)
  float np = floor(clamp(seen / 15.0, 1.0, 4.0));
  float sum = 0.5 * n0.y, wsum = 0.5;
  for (int k = 0; k < 24; ++k) {
    float a = 2.3999632 * float(k), r2 = (float(k) + 0.7) / 24.0, r = r_px * sqrt(r2);
    vec2 q = floor(px + r * vec2(cos(a), sin(a))) + 0.5;
    if (any(lessThan(q, vec2(1.0))) || any(greaterThan(q, view.xy - 1.0 - np))) continue;
    vec3 c = SnowPoint(q), dx = SnowPoint(q + vec2(np, 0.0)) - c, dy = SnowPoint(q + vec2(0.0, np)) - c;
    float near_w = 1.0 - smoothstep(1.2 * SNOW_EDGE_R, 2.5 * SNOW_EDGE_R, length(c - P));
    if (near_w <= 0.0 || max(dot(dx, dx), dot(dy, dy)) > SNOW_EDGE_R * SNOW_EDGE_R) continue;
    vec3 n = cross(dx, dy);
    float l = length(n);
    if (!(l > 1e-9)) continue;
    n /= l;
    if (dot(n, rd) > 0.0) n = -n;
    float w = near_w * (1.0 - r2) * smoothstep(0.1, 0.55, dot(n, n0));
    sum += w * n.y, wsum += w;
  }
  return sum / wsum;
}
// D647 (precip_c.x's 4194304; the owner: "make it so that any build-up only happens on an upward face that doesn't
// directly have another face or mesh above it (i.e. tank treads)"): how open the air just over P is, 1 to 0.
//  - On models, the blocker map: what stands 0.35 to 1.5 m over P's own face at all of five places within 0.25 m (so a
//    slope is not its own cover, nor a wire or a roof's edge high over it): all that stands still but the vehicles and
//    the undergrowth. Not on the ground: its 0.5 m texels cleared the open ground beside crates and fences (run
//    tank647b), and what stands over the ground is D304's and D445's already.
//  - The view's depth, 8 cm to 1 m straight up from P, within 40 m: what is seen there, no further behind the line than
//    it could reach. On models anything but plants; on the ground only a vehicle (a soldier's legs would clear the snow
//    round his feet), its belly as far in as 2.5 m. (Not with D668: it came and went with what the view showed.)
bool SnowOpenTops() { return mod(floor(precip_c.x / 4194304.0), 2.0) > 0.5; }
float SnowOpenAbove(vec3 P, vec3 n, float seen, bool on_model) {
  vec2 t = SoftCoverTurn(P.xz);
  vec2 j = vec2(vnoise(t / 0.4 + vec2(2.1, 6.6)), vnoise(t / 0.4 + vec2(7.7, 0.9))) - 0.5;
  float over = 0.0, top;
  vec2 tilt = clamp(-n.xz / max(n.y, 0.35), vec2(-2.0), vec2(2.0));
  for (int k = 0; k < 5 && on_model; ++k) {
    vec2 o = j * 0.3 + (k == 0 ? vec2(0.0) : 0.25 * vec2(k == 1 ? 1.0 : k == 2 ? -1.0 : 0.0, k == 3 ? 1.0 : k == 4 ? -1.0 : 0.0));
    vec3 q = P + vec3(o.x, dot(tilt, o), o.y);
    if (BlockTop(q, top) && top > -1e8) over += 0.2 * smoothstep(0.35, 0.55, top - q.y) * (1.0 - smoothstep(1.2, 1.5, top - q.y));
  }
  over = smoothstep(0.75, 1.0, over);
  float near_by = 1.0 - smoothstep(30.0, 40.0, seen);
  if (near_by > 0.0 && over < 1.0 && !SnowInWorld()) {
    mat3 to_clip = inverse(transpose(mat3(inv0.xyz, inv1.xyz, inv2.xyz)));
    vec3 from = P + n * (0.02 + 0.001 * seen) + vec3(j.x, 0.0, j.y) * 0.12 - eye_world.xyz;
    float h = 0.08 + 0.002 * seen;
    for (int k = 0; k < 8; ++k, h *= 1.42) {
      vec3 c = to_clip * (from + vec3(0.0, h, 0.0));
      if (c.z <= 0.3) break;
      vec2 uv = (c.xy / c.z - to_ndc.zw) / to_ndc.xy;
      if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
      vec2 at = uv * (view.xy - 1.0);
      float in_front = c.z - fog_b.x / max(texelFetch(depthTex, ivec2(at), 0).r, 1e-7);
      if (in_front < 0.015 + 0.002 * seen || in_front > 2.5) continue;
      vec4 m = SurfaceMaskAt(floor(at) + 0.5);
      bool vehicle = abs(m.a - 0.8) < 0.1;
      if (vehicle || (on_model && in_front < 0.35 && m.r < 0.5 && m.b < 0.5)) {
        over = max(over, near_by);
        break;
      }
    }
  }
  return 1.0 - over;
}
// D438: the facing of what P lies on, always smooth (never the view's depth's, whose facets showed the terrain's
// triangles under the snow): the terrain's own (its heightmap two texels apart, WetTerrain) as much as P lies on it,
// or the top of what stands there in the blocker map (the nearest of its texel's and four neighbours' tops to P's
// height, its facing from the tops 1.5 m round) as much as P lies on that; `on` how much P lies on either (0 a wall,
// a side or an underside: no snow there). `up` the view's depth's facing's up (only to tell a roof from a wall beside
// it: a wall's pixels met a leaned column's top at their own height in steps, run pp_snow; never lit by).
vec3 SnowSmoothFacing(vec3 P, float up, out float on) {
  vec3 N = vec3(0.0, 1.0, 0.0), nt;
  float on_ground = 0.0, hollow;
  on = 0.0;
  // (A wall's foot by the ground is not the ground: the gate, whole to 53 degrees of the depth's facing, seldom bites
  // where the smooth facing lets snow lie (none past 49 degrees), so its facets do not show.)
  // (How far the drawn ground may lie off the heightmap grows with the distance: far off the game draws coarser
  // terrain, metres off it, and the snow left the far hills bare, run pp_tri.)
  if (WetTerrain(P, nt, on_ground, hollow)) {
    float h0 = TerrainHeightAtP(P.xz), d = abs(P.y - h0), seen_here = length(P - eye_world.xyz);
    // (D442: with the smooth maps, wider: the drawn terrain's coarse triangles stand off the heightmap by a metre or
    // more from some 30 m, and the snow was cut along their straight edges, run pp_blk2.)
    float lo = SmoothGround() ? 1.0 + 0.03 * seen_here : 0.3 + 0.02 * seen_here;
    float hi = SmoothGround() ? 3.0 + 0.08 * seen_here : 0.9 + 0.05 * seen_here;
    N = nt, on = (1.0 - smoothstep(lo, hi, d)) * smoothstep(0.35, 0.6, up);
  }
  if (on < 0.99) {
    float best = 1e9, top;
    float e = max(block_b.z, 0.05);
    float on_top;
    if (SnowTopsSoft() && mod(block_a.w, 2.0) > 0.5) {
      // D508: the four texels round the point (as BlockTop finds its texel, half a texel back), blended.
      vec2 tw = SoftCoverTurn(P.xz);
      vec2 j = (vec2(vnoise(tw / 1.1 + vec2(3.7, 0.4)), vnoise(tw / 1.1 + vec2(8.2, 5.9))) - 0.5) * 0.7;
      float n = block_b.w;
      vec2 m = vec2(P.x + j.x + block_a.x * (P.y - block_a.z), P.z + j.y + block_a.y * (P.y - block_a.z));
      vec2 t = (m - block_b.xy) / max(e, 1e-4) + 0.5 * n - 0.5;
      float near_top = 0.0;
      if (!(any(isnan(t)) || any(isinf(t)) || t.x < 1.0 || t.y < 1.0 || t.x >= n - 2.0 || t.y >= n - 2.0 ||
            P.y < block_c.x || P.y > block_c.x + block_c.y)) {
        ivec2 i0 = ivec2(floor(t));
        vec2 f = t - vec2(i0);
        vec4 c4;
        for (int k = 0; k < 4; ++k) {
          float z = texelFetch(blockTex, i0 + ivec2(k & 1, k >> 1), 0).r;
          c4[k] = z > 0.0 ? 1.0 - smoothstep(0.15, 0.4, abs(block_c.x + z * block_c.y - P.y)) : 0.0;
        }
        near_top = mix(mix(c4.x, c4.y, f.x), mix(c4.z, c4.w, f.x), f.y);
      }
      on_top = near_top * smoothstep(0.55, 0.8, up);
    } else {
      for (int k = 0; k < 5; ++k) {
        vec2 o = k == 0 ? vec2(0.0) : vec2(k == 1 ? e : k == 2 ? -e : 0.0, k == 3 ? e : k == 4 ? -e : 0.0);
        if (BlockTop(P + vec3(o.x, 0.0, o.y), top) && top > -1e8) best = min(best, abs(top - P.y));
      }
      on_top = (1.0 - smoothstep(0.15, 0.4, best)) * smoothstep(0.55, 0.8, up);
    }
    if (on_top > on) {
      float l, r, d, u;
      vec3 nr = vec3(0.0, 1.0, 0.0);
      if (BlockTop(P + vec3(-1.5, 0.0, 0.0), l) && BlockTop(P + vec3(1.5, 0.0, 0.0), r) &&
          BlockTop(P + vec3(0.0, 0.0, -1.5), d) && BlockTop(P + vec3(0.0, 0.0, 1.5), u) &&
          max(max(abs(l - P.y), abs(r - P.y)), max(abs(d - P.y), abs(u - P.y))) < 1.2)
        nr = normalize(vec3(l - r, 3.0, d - u));
      N = nr, on = on_top;
    }
  }
  return N;
}
// The puddles at P (seen `seen` m off, the ground's slope's facing `up`, at wetness `soak`): x how much P is in one
// (0 to 1, its edge a smooth falloff), y how damp the ground is round it (1 in and some 20 to 30 cm round it, toward 0
// past that). The mask's field is about 0.15 to 0.85: over 0.9 from half soaked (about 0.5% of flat ground in
// puddles), over 0.63 soaked through (about 20%: the larger ones joined), by the cube of how far between (the ground
// holds about 0.85 in a long light rain, D298's wetting and drying balanced at a rain of 0.3: some 6% in small
// puddles; only a downpour soaks it through).
vec2 WetPuddle(vec3 P, vec3 up, float seen, float soak, float hollow, float leafy) {
  if (soak <= 0.45) return vec2(0.0);
  vec2 x = P.xz;
  vec2 x1 = mat2(0.8776, 0.4794, -0.4794, 0.8776) * x;   // (turned 0.5 and 1.3 radians: no lattice lined up)
  vec2 x2 = mat2(0.2675, 0.9636, -0.9636, 0.2675) * x;
  // The breakup noise (about 0.13 to 0.59, its mean 0.33; a texel a metre), low the wetter, toward its mean far off,
  // where a pixel spans it; its mean without it.
  float fine = 0.57;
  if (textureSize(puddleNoiseTex, 0).x > 1)
    fine = mix(clamp((0.5 - (SmoothGround() ? TexBSpline(puddleNoiseTex, fract(x / 500.0)).r
                                             : textureLod(puddleNoiseTex, x / 500.0, 0.0).r)) / 0.3, 0.0, 1.0),
               0.57, smoothstep(30.0, 80.0, seen));
  float f = 0.62 * vnoise(x1 / 3.0) + 0.23 * vnoise(x2 / 1.25 + vec2(17.3, 3.1)) + 0.15 * fine;
  f += 0.4 * (vnoise(x / 13.0 + vec2(5.1, 2.7)) - 0.5);
  f += clamp(0.6 * hollow, -0.1, 0.15);
  float sk = smoothstep(0.45, 1.0, soak);
  float t = 0.9 - 0.27 * sk * sk * sk;
  float w = 0.012 + seen * 0.0002;  // (the edge: some 10 cm near, wider far off, as a pixel spans more)
  float tilt = sqrt(max(1.0 - up.y * up.y, 0.0)) / max(up.y, 1e-3);
  // (A band either side of the limit, 3 to 7.5% at 6%, so where the slope crosses it no edge is drawn.)
  float flat_here = (1.0 - smoothstep(0.5 * WET_PUDDLE_SLOPE, 1.25 * WET_PUDDLE_SLOPE, tilt)) * (1.0 - leafy);
  float p = smoothstep(t - w, t + w, f) * flat_here;
  float damp = smoothstep(t - 0.06, t, f) * flat_here;
  return vec2(p, damp);
}
// The water's ripples at xz (the slope to tilt its facing by), from the CC0 flipbook (data/puddles): its rain rings
// (rg, 0.5 flat) a tile every 2.5 m, at 30 frames a second on the rain's clock tsec, by the rain; its wind waves (ba)
// a tile every 1.6 m, by a tenth of the wind there (0 to 1); at mip `lod` of a 2.5 m tile's (the wind's a step
// finer). Within each frame's own texels (half a texel in from its edge at that mip: no seam from the next frame).
vec2 WetRipple(vec2 xz, float rain, float wind, float tsec, float lod) {
  if (textureSize(puddleRippleTex, 0).x <= 1) return vec2(0.0);
  float frame = floor(mod(tsec * 30.0, 32.0));
  vec2 cell = vec2(mod(frame, 8.0), floor(frame / 8.0));
  float edge = 0.5 * exp2(lod) / 128.0;
  vec2 ur = (cell + clamp(fract(xz / 2.5), vec2(edge), vec2(1.0 - edge))) / vec2(8.0, 4.0);
  vec2 s = (textureLod(puddleRippleTex, ur, lod).rg - 0.5) * rain;
  if (wind > 0.01) {
    float lw = min(lod + 0.64, 4.0);  // (2.5 / 1.6 the more texels a metre)
    float ew = 0.5 * exp2(lw) / 128.0;
    vec2 uw = (cell + clamp(fract(xz / 1.6), vec2(ew), vec2(1.0 - ew))) / vec2(8.0, 4.0);
    s += (textureLod(puddleRippleTex, uw, lw).ba - 0.5) * wind * 0.1;
  }
  return s;
}
// The water at P (seen at `seen` m along rd, its rough facing `facing`; in a puddle `puddle`, rained on `rain` at the
// rain's clock tsec; the terrain's facing nt as much as on_ground): rgb the light it reflects (exposed, before the fog
// in front of it) and a its Fresnel share of the sky (what of the ground's own light it holds back), at full wetness;
// `lit` the sun's and the moon's glints apart (the clouds' shade is laid on them after), off the puddles only.
vec4 WetGloss(vec3 P, vec3 rd, vec3 facing, float seen, float sea, float puddle, float rain, float tsec, vec3 nt,
              float on_ground, out vec3 lit) {
  lit = vec3(0.0);
  vec2 px = gl_FragCoord.xy;
  float np = floor(clamp(seen / 30.0, 1.0, 4.0));
  vec3 pl = SnowPoint(px - vec2(np, 0.0)), pr = SnowPoint(px + vec2(np, 0.0));
  vec3 pd = SnowPoint(px - vec2(0.0, np)), pu = SnowPoint(px + vec2(0.0, np));
  vec3 dx = length(pr - P) < length(P - pl) ? pr - P : P - pl;
  vec3 dy = length(pu - P) < length(P - pd) ? pu - P : P - pd;
  vec3 n = cross(dx, dy);
  n = dot(n, n) > 1e-12 ? normalize(n) : facing;
  if (dot(n, rd) > 0.0) n = -n;
  // How much the facing turns round the pixel: the four quarters' facings, each turned toward the eye; the shorter
  // their mean, the wider the spread (the angles' variance about twice 1 - |mean|, GGX's alpha squared about that
  // variance), added to the coat's alpha squared, at most 0.18 (a dull sheen).
  vec3 q0 = cross(pr - P, pu - P), q1 = cross(pu - P, pl - P), q2 = cross(pl - P, pd - P), q3 = cross(pd - P, pr - P);
  vec3 m = vec3(0.0);
  m += dot(q0, q0) > 1e-12 ? normalize(q0) * sign(-dot(q0, rd) + 1e-9) : n;
  m += dot(q1, q1) > 1e-12 ? normalize(q1) * sign(-dot(q1, rd) + 1e-9) : n;
  m += dot(q2, q2) > 1e-12 ? normalize(q2) * sign(-dot(q2, rd) + 1e-9) : n;
  m += dot(q3, q3) > 1e-12 ? normalize(q3) * sign(-dot(q3, rd) + 1e-9) : n;
  float spread = clamp(1.0 - length(m) * 0.25, 0.0, 1.0);
  // On the terrain, its heightmap's facing in place of the view's depth's: the depth holds the terrain's triangles,
  // each flat, and the moon's and the sun's glints lit whole triangles at once (pale facets over the ground at night,
  // run wg_night_true).
  if (on_ground > 0.0) {
    n = normalize(mix(n, nt, on_ground));
    spread *= 1.0 - on_ground;
  }
  // The ground's own relief under the sheen, from its picture: the scene's brightness a pixel on either way, its rise
  // over its level, tilts the facing by WET_GLOSS_BUMP a unit.
  vec2 g = vec2(0.0);
  const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
  vec3 c0 = texelFetch(sceneTex, ivec2(px), 0).rgb;
  float leafy = WetLeafy(c0);
  {
    vec2 lim = view.xy - 1.0;
    float l0 = dot(c0, kL);
    float lx = dot(texelFetch(sceneTex, ivec2(clamp(px + vec2(1.0, 0.0), vec2(0.0), lim)), 0).rgb, kL);
    float ly = dot(texelFetch(sceneTex, ivec2(clamp(px + vec2(0.0, 1.0), vec2(0.0), lim)), 0).rgb, kL);
    g = clamp(vec2(lx - l0, ly - l0) / max(l0 + 0.05, 0.05), vec2(-1.0), vec2(1.0));
    vec3 tx = dot(dx, dx) > 1e-12 ? normalize(dx) : vec3(0.0), ty = dot(dy, dy) > 1e-12 ? normalize(dy) : vec3(0.0);
    vec3 nb = n - WET_GLOSS_BUMP * (g.x * tx + g.y * ty);
    if (!any(isnan(nb)) && dot(nb, nb) > 1e-6) n = normalize(nb);
  }
  // The sheen's alpha squared: WET_SHEEN_ROUGH's, and rougher on a coarse grain, on what is green and where the facing
  // turns much round the pixel.
  float as = WET_SHEEN_ROUGH * WET_SHEEN_ROUGH;
  float a2s = clamp(as * as + min(2.0 * spread, 0.18) + WET_GLOSS_GRAIN * min(dot(g, g), 1.0) + WET_GLOSS_LEAFY * leafy, 1e-6, 1.0);
  // The water's facing: level, tilted by its ripples (where a pixel spans no more than 16 of the flipbook's texels,
  // some 30 cm: past that toward level, the ripples a roughness instead).
  float a = WET_GLOSS_ROUGH * WET_GLOSS_ROUGH;
  vec3 nw = vec3(0.0, 1.0, 0.0);
  float rip_lod = 9.0;
  float wind = 0.0;
  if (puddle > 0.0) {
    vec3 r1 = ViewRay(px + vec2(1.0, 0.0)), r0 = ViewRay(px);
    float foot = seen * length(r1 / length(r1) - r0 / length(r0)) / max(abs(rd.y), 0.15);
    rip_lod = log2(max(foot, 1e-4) / (2.5 / 128.0));
    wind = clamp(length(WindLocal(P).xy), 0.0, 1.0);
    if ((rain > 0.01 || wind > 0.01) && rip_lod < 4.5) {
      vec2 s = WetRipple(P.xz, rain, wind, tsec, clamp(rip_lod, 0.0, 4.0)) * (1.0 - smoothstep(3.0, 4.5, rip_lod));
      nw = normalize(vec3(s.x, 1.0, s.y));
    }
  }
  // The puddle's alpha squared: the water's own, rougher far off (where a pixel spans its ripples and the ground round
  // it) and where its ripples are too fine to draw.
  float a2p = a * a + 0.01 * smoothstep(15.0, WET_GLOSS_FAR, seen) +
              (0.01 * rain + 0.002 * wind) * smoothstep(3.0, 4.5, rip_lod);
  n = normalize(mix(n, nw, puddle));
  float a2 = mix(a2s, a2p, puddle);
  vec3 v = -rd;
  float nov = clamp(dot(n, v), 1e-4, 1.0);
  // The sky that way (the reflected way kept above the horizon: a facing turned from the eye reflects downward).
  vec3 r = reflect(rd, n);
  r.y = max(r.y, 0.01);
  r = normalize(r);
  vec3 sky_way = mix(horizon_color.rgb, zenith_color.rgb, sqrt(clamp(r.y, 0.0, 1.0)));
  sky_way = mix(sky_way, vec3(dot(sky_way, vec3(0.3, 0.55, 0.15))) * 0.9, smoothstep(0.2, 0.8, max(cloud.x, cloud_deck.x))) * view.z;
  if (sky_cube.z > 0.5) {
    // (The cube's 64 texels a face at level 0; blurrier as the roughness grows.)
    vec3 c = textureLod(skyCubeTex, r, clamp(sqrt(sqrt(a2)) * 6.0 - 1.0, 0.0, 3.0)).rgb;
    if (!any(isnan(c)) && !any(isinf(c))) sky_way = max(c, vec3(0.0));
  }
  // Fresnel for the sky: Schlick's, its grazing rise held back as the (perceptual) roughness grows.
  float f = WET_GLOSS_F0 + (max(1.0 - sqrt(sqrt(a2)), WET_GLOSS_F0) - WET_GLOSS_F0) * pow(1.0 - nov, 5.0);
  // Out of the water WET_SHEEN of it, WET_GLOSS_STEEP of that on what is steep, half on what is green; none on what has
  // no surface for a film (leaves, a tree's crown, an edge: the four quarters' facings far apart).
  float k = mix(WET_SHEEN * mix(WET_GLOSS_STEEP, 1.0, smoothstep(0.5, 0.8, n.y)) * (1.0 - 0.5 * leafy), 1.0, puddle) *
            (1.0 - smoothstep(0.03, 0.12, spread));
  if (k <= 0.0) return vec4(0.0);
  mat3 to_clip = inverse(transpose(mat3(inv0.xyz, inv1.xyz, inv2.xyz)));
  // What stands round a puddle, mirrored: the reflected way marched through the view's depth (WET_GLOSS_STEPS steps,
  // from a quarter metre growing by a quarter each, some 40 m in all), as the sea's reflection is (cheaper: no halving
  // at the hit). Where it passes behind what is drawn (not the eye's own 1.5 m), the picture there, faded at the view's
  // edges and toward the march's end; else the sky. (Only in the water, where the reflection is seen: under 4 to 8% of
  // it, looking down at the water near by, what it mirrors makes little difference; nor past WET_GLOSS_FAR.)
  vec3 found = vec3(0.0);
  float got = 0.0;
  float march = smoothstep(0.04, 0.08, f * k) * smoothstep(0.1, 0.4, puddle) *
                (1.0 - smoothstep(0.6 * WET_GLOSS_FAR, WET_GLOSS_FAR, seen));
  if (march > 0.0) {
    float step_len = 0.25 + seen * 0.005;
    vec3 X = P + n * 0.05;
    for (int i = 0; i < WET_GLOSS_STEPS; ++i) {
      X += r * step_len;
      vec3 c = to_clip * (X - eye_world.xyz);
      if (c.z <= 0.05) break;
      vec2 uv = (c.xy / c.z - to_ndc.zw) / to_ndc.xy;
      if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
      float dq = texelFetch(depthTex, ivec2(uv * (view.xy - 1.0)), 0).r;
      float wq = dq > 1e-6 ? fog_b.x / dq : 1e9;
      if (c.z > wq && c.z - wq < max(1.0, step_len * 2.0) && wq > 1.5) {
        vec2 e = min(uv, 1.0 - uv);
        got = smoothstep(0.0, 0.08, min(e.x, e.y)) * (1.0 - smoothstep(0.6, 1.0, float(i) / float(WET_GLOSS_STEPS))) * march;
        found = textureLod(sceneTex, uv, 0.0).rgb;
        if (any(isnan(found)) || any(isinf(found))) got = 0.0;
        break;
      }
      step_len *= 1.25;
    }
  }
  // D252's planar reflection, where it is on and the water lies within a few metres of the sea's level (the world
  // mirrored in the sea's plane: what is reflected D away along r, mirrored in that plane and so seen in it).
  if (puddle > 0.0 && (FOG_FLAGS & 256) != 0 && P.y - sea < 4.0 && P.y - sea > -0.5) {
    float D = 20.0 + 0.2 * seen;
    vec3 X = P + r * D;
    X.y = 2.0 * sea - X.y;
    vec3 cm = to_clip * (X - eye_world.xyz);
    if (cm.z > 0.05) {
      vec2 uv = clamp((cm.xy / cm.z - to_ndc.zw) / to_ndc.xy, vec2(0.0), vec2(1.0));
      if (textureLod(planarDepthTex, uv * ssr.w, 0.0).r > 0.0) {
        vec3 c = textureLod(planarTex, uv * ssr.w, 0.0).rgb;
        if (!any(isnan(c)) && !any(isinf(c)))
          sky_way = mix(sky_way, c, (1.0 - smoothstep(1.0, 4.0, P.y - sea)) * puddle);
      }
    }
  }
  sky_way = mix(sky_way, found, got);
  // The sun's and the moon's glints off the water; the sun's disc (and the moon's) about half a degree across widens the
  // light's own alpha by its half-angle (0.0047), and the glint's alpha is at least WET_GLOSS_GLINT (the water's
  // ripples, which the drops' rings do not all hold). Where the game's shadow map leaves the place lit: four looks
  // 35 cm round it, turned by the pixel (its texels' edge, decided whole, was a stepped one).
  if (puddle > 0.0) {
    float al = max(sqrt(a2), WET_GLOSS_GLINT) + 0.0047;
    float a2l = min(al * al, 1.0);
    vec3 sun_e = sun_color.rgb * sun_dir.w * (1.0 - sun_color.w) * clamp(world_light.x, 0.0, 1.0) * view.z;
    vec3 ls = normalize(sun_dir.xyz), lm = normalize(moon_dir.xyz);
    vec3 gs = WetGlint(n, v, ls, sun_e, a2l);
    vec3 gm = WetGlint(n, v, lm, moon_light.rgb * 3.0 * view.z, a2l);
    // (The way to the light looked along only where a glint would show: the glints are few pixels.)
    if (dot(gs + gm, kL) > 0.01) {
      float j = ign(px);
      float sunlit = 0.0;
      for (int i = 0; i < 4; ++i) {
        float ang = 6.2831853 * (j + 0.25 * float(i));
        float hc = ShadowCoverHeight(P + n * 0.3 + 0.35 * vec3(cos(ang), 0.0, sin(ang)));
        sunlit += hc > 1e8 ? 0.25 : 0.25 * (1.0 - smoothstep(0.6, 1.2, hc));
      }
      // (Only as far as the game's shadow map is drawn along our light: within 5 degrees of it whole, none past 15. At
      // dusk its light stands far higher than our sun, its shadows are not our sun's, and its coarse texels cut the
      // sun's path on the water into stairs, run wp4_dusk_true; the view's depth toward the light stands in there.)
      vec3 gl = cover_m[2].xyz;
      vec3 lw = dot(gs, kL) >= dot(gm, kL) ? ls : lm;  // (the light whose glint it mostly is)
      float agree = dot(gl, gl) > 1e-12 ? abs(dot(normalize(gl), lw)) : 0.0;
      sunlit = mix(1.0, sunlit, smoothstep(0.966, 0.996, agree));
      if (dot(gs, kL) > 0.01) gs *= 0.5 * (WetGlintReach(P, ls, to_clip, j) + WetGlintReach(P, ls, to_clip, fract(j + 0.5)));
      if (dot(gm, kL) > 0.01) gm *= 0.5 * (WetGlintReach(P, lm, to_clip, j) + WetGlintReach(P, lm, to_clip, fract(j + 0.5)));
      lit += (gs + gm) * sunlit;
    }
    float ll = dot(lit, kL);
    if (isnan(ll) || isinf(ll)) lit = vec3(0.0);
    else if (ll > WET_GLOSS_MAX) lit *= WET_GLOSS_MAX / ll;
    lit *= puddle;
  }
  lit *= k;
  return vec4(sky_way * f * k, f * k);
}
#endif
// D623: the pass's variants (Sky::FogVariant). Each FV_ switch is true here; a variant defines it false where the
// frame's constants (the same ones read below, worked out on the CPU the same way) leave its part out for every pixel,
// so that part's code is compiled out of it: the same picture from fewer instructions and registers. The program
// draws with the whole pass until a variant is made (on a worker thread). NXR_FOG_VARIANTS=0: never.
#ifndef FV_SURF
#define FV_SURF true  // the surface fog's march (D231, D267): surf.w and terr.z
#endif
#ifndef FV_SHAFTS
#define FV_SHAFTS true  // the rain's far shafts: shafts_now, flag 16
#endif
#ifndef FV_RAIN
#define FV_RAIN true  // the rain here (streaks, rings, kick-up): rain_now after the snow's share, flag 32
#endif
#ifndef FV_FLAKES
#define FV_FLAKES true  // the falling snow's flakes: snow_now, flag 32, D437 with D538
#endif
#ifndef FV_SNOW_LYING
#define FV_SNOW_LYING true  // the lying snow and the surface weather's mask under it: snow.z, snow_b.z, the rain map
#endif
#ifndef FV_WET
#define FV_WET true  // the wet look: the rain map
#endif
#ifndef FV_SEA
#define FV_SEA true  // the sea's reflection: ssr.x, fog_b.z, flag 64
#endif
#ifndef FV_BOLT
#define FV_BOLT true  // the lightning's bolt: bolt.x
#endif
#ifndef FV_WIND_FOG
#define FV_WIND_FOG true  // the wind fog (D503): wind_fog.x, ground_w.w
#endif
#ifndef FV_DEBUG
#define FV_DEBUG true  // the debug views (view.w) and the ground fog's probes (ground_f2.z)
#endif
// D637 (hotfix 0.4.8.11): the lying snow in a pass of its own. In one program with the fog's marches, the rain, the wet
// look and the sea, the lying snow's many looks and values (its cover, facing, light and the surface weather's mask)
// held so many registers that the GPU ran few pixels at once and every part of the pass slowed: on the Christmas
// event's Guadalcanal, 3200x1800, the pass 5.25 ms with it and 1.46 without, the snow alone 1.79 ms in a program of its
// own. So (Sky::Fog, the snow split): FV_SNOW_OUT, a variant of this program with the other parts compiled out, works
// out the lying snow alone and writes it (out_color and out_snow1, below) and ends; FV_SNOW_READ, the pass's variant
// with the lying snow compiled out, reads it there. The same code and the same values, kept at half precision between.
#ifndef FV_SNOW_OUT
#define FV_SNOW_OUT false
#endif
#ifndef FV_SNOW_READ
#define FV_SNOW_READ false
#endif
#ifdef FV_SNOW_OUT_DECL
// rgb what the lying snow and the white grass lay over the scene, a the snow's cover (snow_c); the wet look's: r the
// snow's wet (snow_wet, -1 not set), g the road's (road_wet, -1 not set), b the foliage's (1 set), a the white grass's
// share (surf_w, 0 or 1).
layout(location = 1) out vec4 out_snow1;
#endif
#ifdef FV_SNOW_READ_DECL
layout(set = 0, binding = 41) uniform sampler2D snowOut0Tex;  // D637: the snow pass's out_color
layout(set = 0, binding = 42) uniform sampler2D snowOut1Tex;  // D637: its out_snow1
#endif
// D1402 (issue 83): what the sea mirrors, through the ripples a pixel spans: five taps of a picture of it (the view's,
// or the planar reflection's) along `along` (uv: the streak's half length, up the picture), a Gaussian across them,
// spread by j (0 to 1, a pixel's and a frame's) so the steps become the sea's sparkle. Within 0 to lim.
vec3 SeaStreak(sampler2D tex, vec2 uv, vec2 along, float j, float lim) {
  vec3 sum = vec3(0.0);
  float wsum = 0.0;
  for (int i = 0; i < 5; ++i) {
    float t = (float(i) + j) * 0.4 - 1.0;
    float w = exp(-2.5 * t * t);
    sum += textureLod(tex, clamp(uv + along * t, vec2(0.0), vec2(lim)), 0.0).rgb * w;
    wsum += w;
  }
  return sum / wsum;
}
void main() {
#ifdef FV_SNOW_OUT_DECL
  out_color = vec4(0.0), out_snow1 = vec4(-1.0, -1.0, 0.0, 0.0);  // (D637: no lying snow, where it is not reached)
#endif
  float depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
  // D267, fourth step: the nearer of the view's depth and the world's before the first person weapon cleared it (the
  // stored depth grows nearer the eye): indoors, where the fog comes at the frame's end, the view's held only the weapon.
  depth = max(depth, texelFetch(worldDepthTex, ivec2(gl_FragCoord.xy), 0).r);
  vec3 r = ViewRay(gl_FragCoord.xy);
  vec3 r_down = dFdy(r);
  float rl = length(r);
  vec3 rd = r / rl;
//@ext sky.fog_ps.3
  bool nothing = depth <= 1e-6;  // the sky
  float L = nothing ? 60000.0 : fog_b.x / depth * rl;
  // What is seen there, and which way it faces (from its neighbours in the picture).
  vec3 P = eye_world.xyz + r * (fog_b.x / max(depth, 1e-7));
  // (D907, NativeXRenderer's renderer-stability run: no normalize of nothing. Where the depth repeats between
  // neighbours (a flat run of one depth texel), the cross is 0 and normalize() gives NaN: a black or white pixel in
  // the fog's light, carried on by the antialiasing's history. Toward the eye then.)
  vec3 facing_c = cross(dFdx(P), dFdy(P));
  float facing_l = dot(facing_c, facing_c);
  vec3 facing = facing_l > 1e-30 ? facing_c * inversesqrt(facing_l) : -r / max(length(r), 1e-6);
  if (dot(facing, r) > 0.0) facing = -facing;  // toward the eye
#ifdef WIND_VIEW
  // D299 (NXR_SKY_DEFINES=WIND_VIEW, a developer's): the wind field on what is seen, over a third of the scene: red how
  // fast (half: the match's), green how much of it goes the match's way, blue how stirred.
//@ext sky.fog_ps.25 begin
  if (!nothing) {
//@ext end
    vec3 wl = WindLocal(P);
    float sp = length(wl.xy);
    out_color = vec4(0.5 * sp, sp > 1e-3 ? clamp(dot(wl.xy / sp, wind_b.xy), 0.0, 1.0) : 0.0, wl.z, 0.35);
    return;
  }
#endif
//@ext sky.fog_ps.4
  float seen = L;
  float sea = eye_world.w;
  float eye_h = eye_world.y - sea;
  int debug = FV_DEBUG ? int(view.w + 0.5) : 0;
  // D232: the rain is the clouds' (the user, 21 Nov 2026: "Could we do this for the rain, lightning and the wetness
  // shaders too? I want weather to feel as real as possible"): with the clouds' mass, it rains here as much as the
  // mass is gathered over the eye (none under the sky at rest, all of the match's rain under a storm's cloud), and the
  // far shafts hang under the gathered mass; without it, as the weather here says.
  float rain_now = fog_b.w, shafts_now = fog_b.y;
  // D298: the rain where the rain cloud is (the upgrade list's seventh step; the user's weather model: "where rain falls
  // from where the rain cloud is; wetness and puddles from rain accumulated and drying"): the rain map round the eye
  // (Sky::DrawRainMap, from the clouds' own density: the rain cells and the storm's raining columns, and the storm's
  // rain shield) says how hard it rains at the eye, under which cloud the far shafts hang and how wet the ground is.
  // NXR_SKY_DEFINES=OLD_RAIN_MAP: as before (the weather at the eye).
  bool rain_map_on = false;
#ifndef OLD_RAIN_MAP
  rain_map_on = mod(rain_map.w, 2.0) > 0.5 && mass_w.w < 0.5;
#endif
  if (mass_w.w > 0.5) {
    rain_now = mass_b.x * smoothstep(0.74, 0.96, MassAt(eye_world.xz));
    shafts_now = mass_b.x;
  } else if (rain_map_on) {
    float inside;
    rain_now = RainMapAt(eye_world.xz, inside).r;
    // (The storm's own at the eye itself, as before: the map's texels of 200 m blended took 4 to 7% off it in a storm's
    // and a hurricane's core, runs d291_d_storm_in and d291_d_hurricane.)
    if (rain_map_b.y < 0.0) rain_now = max(rain_now, RainOfStorm(eye_world.xz));
    rain_now *= rain_map_b.w;
    shafts_now = rain_map_d.w;
  }
  // D302: snow (the user, 30 Nov 2026: "Snow, blizzards, and snow building up on the ground"; the weather model's
  // "precipitation rate with temperature, rain or snow"): of what falls here, the temperature's share is snow (snow.x,
  // Sky::PrepareRainMap), the rest rain as before. snow.z 0 (NXR_SKY_DEFINES=OLD_SNOW, the A/B's off turns): none.
  float snow_share = 0.0;
#ifndef OLD_SNOW
  if (snow.z > 0.5) snow_share = clamp(snow.x, 0.0, 1.0);
#endif
  float snow_now = rain_now * snow_share;
  rain_now -= snow_now;
  if (debug == 4) {  // the distance: red every 10 m, green every 100 m, blue every 1000 m
    out_color = vec4(nothing ? vec3(0.0) : vec3(fract(L / 10.0), fract(L / 100.0), fract(L / 1000.0)) * view.z, 0.0);
    return;
  }
  if (debug == 5) {  // the height over the sea: red every 1 m, green every 10 m; blue under it
    float h = eye_h + rd.y * L;
    out_color = vec4(nothing ? vec3(0.0) : vec3(fract(h), fract(h / 10.0), h < -0.5 ? 1.0 : 0.0) * view.z, 0.0);
    return;
  }
  if (debug == 6) {  // the rain's cover: red where what is seen is under something, green where it is open
    float under = Covered(P + vec3(0.0, 0.3, 0.0));
    out_color = vec4(nothing ? vec3(0.0) : vec3(under, 1.0 - under, 0.0) * 0.3 * view.z, nothing ? 1.0 : 0.5);
    return;
  }
  // Not under the sea (a ray that finds nothing below the horizon ends at it).
  if (rd.y < -1e-5 && eye_h > 0.0) L = min(L, eye_h / -rd.y);
  float night_amount = sun_color.w;
  float dither = ign(gl_FragCoord.xy);

  // The distance fog.
  float tau = fog_a.x > 0.0 ? haze_depth(fog_a.x, fog_a.y, eye_h, rd.y, L) : 0.0;

  // The ground fog: a layer from the sea up to its top, in patches that drift; marched for 2.5 km, its mean beyond.
  // D194: in a full storm (gale.x) the mist the storm kicks up: the patches filled in, drifting faster, and the layer
  // from the ground under what is seen, not the sea (2 m under it: so over the island too, not only the shore).
  float tau_low = 0.0;
  float top = fog_a.w;
//@ext sky.fog_ps.5 begin
  int fog_off = FOG_FLAGS;  // the fog pass's flags (bolt.w, the program's): 16 no shafts, 32 no rain or snow, 128 no horizon haze (D238), 256 a planar reflection (D252), 512 its view; 8192 the shafts' march halved (16384 not); 1024 the puddles (D433); 2048 the near rain, 4096 the near snow drawn as particles (D434, D437); 32768 the walls' run-off (D436); 65536 the snow's build-up (D438); 131072 the rain's rings on the puddles and the sea (D435, D446); 262144 the ground's maps read smoothly (D442); 524288 the cover's edges soft on walls and under the snow (D445); 1048576, 2097152, 4194304, 8388608 the surface weather's mask's grass neutral, grass match, foliage dust, roads (D447 to D450)
  if (fog_a.z > 0.0 && fog_b.z > 0.5) {
//@ext end
    float floor_h = nothing ? 0.0 : max(eye_h + rd.y * L - 2.0, 0.0) * gale.x;
    float eh = eye_h - floor_h;  // the eye over the layer's floor
    float ta = 0.0, tb = L;
    if (abs(rd.y) > 1e-5) {
      float t0 = -eh / rd.y, t1 = (top - eh) / rd.y;
      ta = max(min(t0, t1), 0.0);
      tb = min(max(t0, t1), L);
    } else if (eh < 0.0 || eh > top) {
      tb = -1.0;
    }
    const float reach = 2500.0;
    const int n = 16;
    float tm = min(tb, reach);
    if (tm > ta) {
      float dt = (tm - ta) / float(n);
      float t = ta + dt * dither;
      vec2 wind = drift.xy * (0.15 + 0.45 * gale.x);
      for (int i = 0; i < n; ++i) {
        float h = eh + rd.y * t;
        vec2 xz = eye.xz + rd.xz * t + wind;
        float patches = smoothstep(0.32, 0.68, texture(weatherTex, xz / 900.0).r);
        patches = mix(patches, 0.55 + 0.45 * patches, gale.x);
        float up = exp(-max(h, 0.0) / (top * 0.3)) * (1.0 - smoothstep(top * 0.6, top, h));
        // Thinner right at the eye, so that what is held in the hand stays clear.
        tau_low += fog_a.z * patches * up * dt * smoothstep(0.0, 6.0, t);
        t += dt;
      }
    }
    if (tb > reach && tb > ta) {
      float from = max(ta, reach);
      float h_mid = clamp(eh + rd.y * 0.5 * (from + tb), 0.0, top);
      tau_low += fog_a.z * 0.5 * exp(-h_mid / (top * 0.3)) * (tb - from);
    }
  }

  // D231: the surface fog (the user, 21 Nov 2026: "surface fog ... thick and shin-high, like a bog or swamp. much like
  // it does on islands in real life. Sparsely covering and moving slowly over terrain and water surface"; "more wispy
  // like in The Division"; "should also be elevation based"; pushed about by what moves through it, ground_fog.h).
  // A low layer of billows on the ground or the water: over the terrain's height (its heightmap, "use the heightmap of
  // the terrain"), or the sea's where the ground is under it, as deep as twice its set depth. Made of the clouds' own
  // noise volumes at a few metres' scale (the shape's billows, worn by the detail's wisps), thick at the ground and
  // breaking up toward the layer's top, drifting a third of a metre a second and slowly turning over. In patches (surf.z
  // how sparse), low ground only (thinning from 40% of surf_b.x metres over the sea, none above it), times how much of
  // it the fluid holds there (D267). Its light: the haze's, darker in its depths than at its tops.
  // D267 (the user, 30 Nov 2026: "should render in-world the way clouds do"): marched along the whole view ray, from the
  // eye to what is seen (150 m at the most; the sky too), not only back from what is seen: what stands in the layer (a
  // plane, a fence, a wheel) is hidden by the fog in front of it and has none painted on it. Only the part of the ray
  // low enough to be in the layer is marched (under the reach over the sea and the layer's depth), in 16 steps that
  // lengthen with the distance.
  float surf_through = 1.0, surf_lit = 0.0;  // what shows through it, and its own light (of the haze's)
  if (FV_SURF && surf.w > 0.5 && terr.z > 0.5) {
    const float far_end = 150.0;
    float deep = surf.y * 2.0;
    vec3 eye_p = eye_world.xyz;
    // The slab the layer can lie in: up to the reach over the sea and the layer's depth (the sea's height not known: up
    // to 30 m over the ground under the eye).
    float top_y = fog_b.z > 0.5 ? sea + surf_b.x + deep : TerrainHeight(eye_p.xz) + deep + 30.0;
    float t0 = 0.3, t1 = min(nothing ? far_end : seen, far_end);
    if (abs(rd.y) > 1e-5) {
      float tc = (top_y - eye_p.y) / rd.y;
      if (rd.y > 0.0) t1 = eye_p.y < top_y ? min(t1, tc) : -1.0;
      else if (eye_p.y > top_y) t0 = max(t0, tc);
    } else if (eye_p.y > top_y) {
      t1 = -1.0;
    }
    if (t1 > t0) {
      // Wisps, not a blanket (the user's picture of The Division's ground fog, 21 Nov 2026): thin enough that its
      // billows show, clumps of a few metres standing higher than the mist between, each sample lit by how high in its
      // clump it is (bright tops, dim depths), summed from the eye outward so the near billows hide the far ones. Far
      // off the noise is read coarser (no shimmer).
      vec2 slow = drift.xy * 0.05;
      float turn = eye.w * 0.03;
      // D267, third step: the billows and wisps are carried by the air alone (round what stands, held where it is
      // still), read through the fluid's two carried layers (a flow map, each started again in turn, weighed so its
      // start is never seen); the patches and clumps, metres across tens, drift with the wind as before.
      float fw0 = clamp(ground_f0.z, 0.0, 1.0), fw1 = 1.0 - fw0;
      float fnorm = inversesqrt(max(fw0 * fw0 + fw1 * fw1, 0.25));  // (their mix as contrasty as either alone)
      // (Without the fluid, both drift with the wind as before.)
      vec4 rest_off = ground_w.w > 0.5 ? vec4(-ground_f2.xy * ground_f0.x, -ground_f2.xy * ground_f0.y) : vec4(slow, slow);
      const int ns = 16;
      float span = t1 - t0;
      float through = 1.0, lit = 0.0;
      for (int i = 0; i < ns; ++i) {
        float u = (float(i) + dither) / float(ns);
        float t = t0 + span * pow(u, 1.7);
        float ds = span * 1.7 * pow(max(u, 0.5 / float(ns)), 0.7) / float(ns);
        vec3 X = eye_p + rd * t;
        if (X.y > top_y) continue;
        float ground_y = TerrainHeightGather(X.xz);
        if (fog_b.z > 0.5) ground_y = max(ground_y, sea);
        float over = X.y - ground_y;
        if (over > deep || over < -0.5) continue;  // (over the layer; under the ground: past a crest)
        over = max(over, 0.0);
        float low_ground = fog_b.z > 0.5 ? 1.0 - smoothstep(surf_b.x * 0.4, surf_b.x, ground_y - sea) : 1.0;
        if (low_ground <= 0.0) continue;
        // D267: the fluid here (ground_fog.h): how much fog it holds, where it carried this fog from (its billows read
        // from there, so they swirl, part and close in with the air) and how stirred it is (worn thinner).
        vec2 guv = (X.xz - ground_w.xy) * ground_w.z;
        vec2 gedge = min(guv, 1.0 - guv);
        float gin = ground_w.w > 0.5 ? smoothstep(0.0, 0.08, min(gedge.x, gedge.y)) : 0.0;
        vec4 ga = gin > 0.0 ? textureLod(groundAmountTex, guv, 0.0) : vec4(1.0, 0.0, 0.0, 0.0);
        vec4 go = gin > 0.0 && t < 45.0 && ground_f0.w > 0.5 ? textureLod(groundTex, guv, 0.0) : rest_off;
        if (any(isnan(ga)) || any(isinf(ga))) ga = vec4(1.0, 0.0, 0.0, 0.0);
        if (any(isnan(go)) || any(isinf(go))) go = rest_off;
        go = mix(rest_off, clamp(go, vec4(-24.0), vec4(24.0)), gin);
        float pushed = mix(1.0, clamp(ga.r, 0.0, 2.0), gin) * (1.0 - clamp(ga.b, 0.0, 1.0) * gin);  // (none in a room)
        float stirred = clamp(ga.g, 0.0, 1.0) * gin;
        vec2 at = X.xz + slow;
        float lumps = textureLod(weatherTex, at / 260.0, 0.0).r * 0.7 + textureLod(weatherTex, at / 41.0 + 0.37, 0.0).g * 0.3;
        float sparse = smoothstep(surf.z, surf.z + 0.22, lumps);
        // (Thin in the first metres, so the eye is not wrapped in it; gone toward the march's end.)
        float amount = sparse * low_ground * pushed * smoothstep(0.3, 2.5, t) * (1.0 - smoothstep(110.0, far_end, t));
        if (amount < 0.002) continue;
        float hn = over / deep;  // 0 at the ground, 1 at the layer's top
        vec3 q = vec3(at.x, hn * deep * 2.2 + turn, at.y);
        // (The three noises' lattices turned from each other, 37 and 69 degrees: their repeats never line up.)
        float coarse = max(0.5, 2.5 * smoothstep(40.0, 140.0, t));
        float clump = textureLod(shapeTex, vec3(q.x, turn * 0.6, q.z) / 34.0, coarse).r;
        const mat2 kTurnB = mat2(0.8, 0.6, -0.6, 0.8), kTurnW = mat2(0.36, -0.933, 0.933, 0.36);
        // Within 45 m the two carried layers; beyond, a few pixels a billow, one read drifting with the wind (blended
        // over 35 to 45 m). The wisps only within 45 m: further off they are under a pixel; their mean there.
        // (ground_f0.w 0: a developer's comparison, NXR_GROUND_FOG_FLOWMAP=0: one read each, drifting, as before.)
        float near_w = ground_f0.w > 0.5 ? 1.0 - smoothstep(35.0, 45.0, t) : 0.0;
        float billow = 0.45, wisp = 0.5;
        if (near_w > 0.0) {
          vec2 p0 = X.xz + go.xy + ground_f1.xy, p1 = X.xz + go.zw + ground_f1.zw;
          vec2 qb0 = kTurnB * p0, qb1 = kTurnB * p1, qw0 = kTurnW * p0, qw1 = kTurnW * p1;
          billow = 0.45 + ((textureLod(shapeTex, vec3(qb0.x, q.y, qb0.y) / 8.0, coarse).r - 0.45) * fw0 +
                           (textureLod(shapeTex, vec3(qb1.x, q.y, qb1.y) / 8.0, coarse).r - 0.45) * fw1) * fnorm;
          wisp = 0.5 + ((textureLod(detailTex, vec3(qw0.x, q.y, qw0.y) / 1.9 + vec3(0.0, turn, 0.0), coarse).r - 0.5) * fw0 +
                        (textureLod(detailTex, vec3(qw1.x, q.y, qw1.y) / 1.9 + vec3(0.0, turn, 0.0), coarse).r - 0.5) * fw1) * fnorm;
          wisp = mix(0.5, wisp, near_w);
        }
        if (near_w < 1.0) {
          vec2 qb = kTurnB * q.xz;
          billow = mix(textureLod(shapeTex, vec3(qb.x, q.y, qb.y) / 8.0, coarse).r, billow, near_w);
          if (ground_f0.w < 0.5 && t < 70.0) {
            vec2 qw = kTurnW * q.xz;
            wisp = textureLod(detailTex, vec3(qw.x, q.y, qw.y) / 1.9 + vec3(0.0, turn, 0.0), coarse).r;
          }
        }
        billow = clamp(billow, 0.0, 1.0), wisp = clamp(wisp, 0.0, 1.0);
        float stands = mix(0.3, 1.0, smoothstep(0.38, 0.72, clump));  // how high the fog stands here, of the layer
        float hl = hn / stands;
        float d = (billow * 0.75 + clump * 0.55) * 1.9 - 0.88 - hl * 0.75;
        d -= (1.0 - wisp) * 0.38 * (0.25 + hl) * (1.0 + 1.2 * stirred);
        d = smoothstep(0.0, 0.4, d);
        float part = 1.0 - exp(-surf.x * d * amount * ds);
        lit += through * part * mix(0.38, 1.2, clamp(hl, 0.0, 1.0)) * (1.0 - 0.2 * d);
        through *= 1.0 - part;
        if (through < 0.01) break;
      }
      surf_through = through;
      surf_lit = lit;
    }
  }
  // D231 (native_x_renderer_sky_debug 13): the ground fog alone: red how much it hides (1 - exp(-tau)), green its
  // density's setting times 10, blue 1 where the sea's height is not known.
  if (debug == 13) {
    out_color = vec4(vec3(1.0 - surf_through, surf.x * 0.1, fog_b.z > 0.5 ? 0.0 : 1.0) * view.z, 0.0);
    return;
  }
  // D267, third step (NXR_GROUND_FOG_PROBE=1, a developer's): the field as the fog pass reads it at the eye, in the top
  // left corner: red inside a room, green 1 with the field, blue how much fog; beside it its 0 to 1 place there.
  if (FV_DEBUG && ground_f2.z > 2.5) {  // (NXR_GROUND_FOG_PROBE=3: the stored depth in bands: red over 0.02, green over 0.004, blue over 1e-5)
    out_color = vec4(depth > 0.02 ? 1.0 : 0.0, depth > 0.004 ? 1.0 : 0.0, depth > 1e-5 ? 1.0 : 0.0, 0.0) * view.z;
    return;
  }
  if (FV_DEBUG && ground_f2.z > 1.5) {  // (NXR_GROUND_FOG_PROBE=2: the whole view: red the room 3 m along each ray, blue our fog)
    vec3 X3 = eye_world.xyz + rd * min(seen, 3.0);
    vec4 ga3 = textureLod(groundAmountTex, (X3.xz - ground_w.xy) * ground_w.z, 0.0);
    out_color = vec4(clamp(ga3.b, 0.0, 1.0), clamp(seen / 20.0, 0.0, 1.0), 1.0 - surf_through, 0.0);
    out_color.rgb *= view.z;
    return;
  }
  if (FV_DEBUG && ground_f2.z > 0.5 && gl_FragCoord.y < 160.0 && gl_FragCoord.x < 320.0) {
    vec2 guv_e = (eye_world.xz - ground_w.xy) * ground_w.z;
    vec4 ga_e = textureLod(groundAmountTex, guv_e, 0.0);
    out_color = gl_FragCoord.x < 160.0 ? vec4(clamp(ga_e.b, 0.0, 1.0), ground_w.w, clamp(ga_e.r, 0.0, 1.0), 0.0)
                                        : vec4(fract(guv_e), 0.0, 0.0);
    out_color.rgb *= view.z;
    return;
  }
  // The rain shafts: under the thicker cloud (the clouds' own map), from the cloud base down, slanted by the wind.
  float tau_rain = 0.0, tau_cells = 0.0;  // (D298: tau_cells, the rain cells' part of it)
#ifndef CELL_SHAFTS
#define CELL_SHAFTS 0.5
#endif
  if (FV_SHAFTS && shafts_now > 0.0 && (fog_off & 16) == 0) {
    // (D293: the base in the world's metres, as the eye's height is: it was the layer's units, 1,500, the shafts' tops
    // three times as high as the base at the old scale. NXR_SKY_DEFINES=OLD_CLOUD_SCALE: as before.)
#ifndef OLD_CLOUD_SCALE
    float base = cloud.z * max(misc.z, 1e-3);
#else
    float base = cloud.z;
#endif
    float t_end = min(L, 16000.0);
    if (rd.y > 1e-4) t_end = min(t_end, (base + 200.0 - eye_h) / rd.y);
    const float t_start = 500.0;
    // With the clouds' mass the shafts hang under the storm alone, a kilometre or two across: twenty steps through
    // 16 km (800 m each) put it down as a few dark blocks (runs cstorm4_in, cstorm4_out). Marched only where the ray
    // is inside the storm's rain shield and a little round it (a cylinder round its centre); a ray that misses it
    // has no shaft.
    float t_from = t_start;
    if (mass_w.w > 0.5 && storm_b.z > 0.5) {
      vec2 off = eye_world.xz - storm_a.xy;
      float reach = storm_a.w * 1.15;
      float aa = dot(rd.xz, rd.xz), bb = dot(off, rd.xz), cc = dot(off, off) - reach * reach;
      float disc = bb * bb - aa * cc;
      if (aa > 1e-8 && disc > 0.0) {
        float root = sqrt(disc);
        t_from = max(t_from, (-bb - root) / aa);
        t_end = min(t_end, (-bb + root) / aa);
      } else {
        t_end = t_from;
      }
    }
#ifndef OLD_CURTAIN_ABOVE
    // From above, enter the curtains where their density starts, keeping the storm's nearer limit.
    if (eye_h >= base) {
      if (rd.y < 0.0) t_from = max(t_from, (eye_h - 1.1 * base) / -rd.y);
      else t_from = t_end;
    }
    if (t_end > t_from) {
#else
    if (t_end > t_from && eye_h < base) {
#endif
//@ext sky.fog_ps.6
      int n = (fog_off & 8192) != 0 && (fog_off & 16384) == 0 ? 10 : 20;
      // (D298: under rain cells alone, no storm, 12: their curtains are fainter and dithered over the frames; the march
      // cost 0.1 ms more than the fair sky's fog pass at 20, run d291_d_cost_new.)
      if (rain_map_on && storm_b.z < 0.5) n = min(n, 12);
      float dt = (t_end - t_from) / float(n);
      float t = t_from + dt * dither;
      float edge = mix(0.74, 0.44, shafts_now);
      vec2 along = wind_b.xy;  // (D300: the match's wind's way, as the clouds drift; +(6, 3) before, OLD_WIND_WAY)
      // (D625: the weather map's patches read only where they can show, the same for every pixel: under the clouds'
      // mass the cell is the mass's, and under the rain map with no storm its rain (which the patches go times) is
      // smoothstep(0.55, 0.95, rain_map_b.x), 0 to 0.55.)
      bool patches = mass_w.w > 0.5 ? false : !(rain_map_on && storm_b.z < 0.5 && rain_map_b.x <= 0.55);
      for (int i = 0; i < n; ++i) {
        float a = eye_h + rd.y * t;
        vec2 wp = eye.xz + rd.xz * t + drift.xy - along * (base - a) * (0.1 + rain.x);
        float patch_tex = patches ? texture(weatherTex, wp / 40000.0).r : 0.0;
        float cell = smoothstep(edge, edge + 0.1, patch_tex), cell_part = 0.0;
        // D232: with the clouds' mass, the shafts hang under where it is gathered (the rain is the clouds').
        if (mass_w.w > 0.5) cell = smoothstep(0.74, 0.96, MassAt(eye_world.xz + rd.xz * t));
        // D298: under the cloud that rains there (the rain map; past it the storm's own rain), the cloud it falls from
        // upwind by the rain's lean as the streaks have it: in the storm's rain as before (its strength there in place of
        // the eye's, the weather map's patches kept), under a rain cell all of it, as hard as the cell rains.
        else if (rain_map_on) {
          float inside;
          vec2 from = eye_world.xz + rd.xz * t - along * (base - a) * (0.1 + rain.x);
          float r_storm = RainOfStorm(from);
          float r_all = rain_map.w > 3.5 ? mix(r_storm, RainMapAt(from, inside).r, inside) : r_storm;
          float e2 = mix(0.74, 0.44, r_storm);
          float patchy = r_storm * smoothstep(e2, e2 + 0.1, patch_tex);
          // (A rain cell's curtains at half the storm's density and lit greyer (rain_far below): at its full one a
          // kilometre or two of a cell's rain round the eye made a dark flat band of the horizon, run d291_a_glide55.)
          cell_part = r_all > r_storm + 0.02 ? r_all * CELL_SHAFTS : 0.0;
          cell = max(patchy, cell_part);
          cell_part = cell_part > patchy ? cell_part : 0.0;
        }
        // (D622: in snow alone (snow_share 1, the same for every pixel: no look up in a branch of its own) the veil is
        // 0.75 whatever the streaks' texel, so it is not read.)
        float streak = 0.75;
        if (snow_share < 1.0) {
          streak = 0.5 + 0.5 * texture(weatherTex, wp / 1700.0).r;
          if (snow_share > 0.0) streak = mix(streak, 0.75, snow_share);  // (D302: snow's curtains a soft veil, not streaked)
        }
#ifndef OLD_CLOUD_SCALE
        float under = 1.0 - smoothstep(base * 0.77, base * 1.1, a);  // (D293: as 350 m under to 150 over a 1,500 base)
#else
        float under = 1.0 - smoothstep(base - 350.0, base + 150.0, a);
#endif
//@ext sky.fog_ps.7
        float d_tau = 0.0007 * shafts_now * cell * streak * under * dt * smoothstep(t_start, t_start + 700.0, t);
        tau_rain += d_tau;
        if (cell_part > 0.0) tau_cells += d_tau;
        t += dt;
      }
    }
  }

  // The fog's own light: the horizon's haze, the sun's glow through it, and the lightning's.
  float sun_cos = dot(rd, normalize(sun_dir.xyz));
  // D280: with the eye in a cloud's shadow (the clouds' shadow map, D275, read where the eye is) the haze toward the
  // sun glows less: down to a third of it under a thick cloud.
  float sun_at_eye = 1.0;
#ifndef OLD_SUN_THROUGH
  // (D290: not with the air's volume, which shades the glow's air place by place.)
  // (D296: and with the air in the world, for the sky itself, which stays as it was.)
  if (shadow_map.w > 0.5 && night_amount < 0.5 && (frox.x < 0.5 || (air_a.x > 0.5 && nothing))) {
    vec3 sl0 = normalize(sun_dir.xyz);
    vec3 l2 = normalize(vec3(sl0.x, max(sl0.y, 0.12), sl0.z));
    vec3 q = eye.xyz / max(misc.z, 1e-3);
    float eye_in_map;  // (D289: through CloudShadowThrough, the soft map; the eye is at the map's middle)
    if (q.y < cloud.z) sun_at_eye = mix(1.0, CloudShadowThrough(q, l2, eye_in_map), 0.67);
  }
#endif
  vec3 haze_glow = sun_color.rgb * sun_dir.w * (1.0 - night_amount) * 0.3 * pow(max(sun_cos, 0.0), 8.0) * sun_at_eye;
  vec3 haze = fog_color.rgb + haze_glow + moon_light.rgb * 2.0;
  // D290: the light shafts (the user, 30 Nov 2026: "Fix the light shafts, either with the screen-space sun rays, or
  // doing it volumetric"): the air's volume along this pixel to what is seen, how much of the haze's light came from
  // air in cloud shade (r: this haze; g: the horizon's haze, D238), and what of the sun's own light that takes off.
  // The beams are the lit air between the shaded: from any side, the sun in view or not. Beyond the volume's reach
  // the air is lit, as before. OFF by default (Sky::PrepareFroxels): only with NXR_SKY_DEFINES=FROXEL_ON; without
  // the volume all here is as before (D280's eye in shade included).
  vec2 frox_shade = night_amount < 0.5 && !FV_SNOW_OUT ? FroxelShade(L / rl) : vec2(0.0);  // (D637: not in the snow's pass)
  vec3 haze_shade = frox_shade.x > 0.0 && !(air_a.x > 0.5 && nothing) ? SunInHaze(fog_color.rgb, haze_glow, sun_cos) * frox_shade.x : vec3(0.0);
#ifdef FROXEL_VIEW
  // (A developer's: the volume's sums in place of the scene, red this haze's, green the horizon's (times 4), blue the
  // sun let through at what is seen.)
  out_color = vec4(vec3(frox_shade * 4.0, FroxelSun(L / rl)) * view.z, 0.0);
  return;
#endif
  vec3 low = mix(haze, vec3(dot(haze, vec3(0.333))) * 1.08, 0.5);
  // (D298: a rain cell's curtains lit as a grey veil, the more of the rain theirs, 0.3 to 0.6 of the haze's colour.)
  vec3 rain_far = fog_color.rgb * mix(0.3, 0.6, tau_cells / max(tau_rain, 1e-6));  // (named rain until 17 Nov 2026, it hid the constants' rain below: the streaks leant by a tenth or so of the fog's colour, whatever the wind)
  // (D302: falling snow far off is a pale veil, not rain's grey curtains: the flakes scatter nearly all the light.)
  if (snow_share > 0.0)
    rain_far = mix(rain_far, mix(fog_color.rgb, vec3(dot(fog_color.rgb, vec3(0.2126, 0.7152, 0.0722))), 0.5) * 1.05, snow_share);
  // (The rain's streaks take the haze's light as it is without the lightning: lit by a flash's quick strokes the
  // falling rain was seen in jumps, as under a strobe, "Rainfall still resets/pulls-up when lightning flashes",
  // 14 Nov 2026.)
  vec3 calm = haze;
  if (flash.w > 0.0) {
    vec3 fd = normalize(flash.xyz - vec3(eye.x, eye_h, eye.z));
//@ext sky.fog_ps.8 begin
    vec3 lit = vec3(0.72, 0.8, 1.0) * flash.w * (0.05 + 0.4 * pow(max(dot(rd, fd), 0.0), 8.0));
//@ext end
    // (Not the far rain shafts: dark faint curtains from the cloud base to the ground, lit they stood out all at
    // once as bright columns reaching up into the cloud, which may be what read as the rain "pulling-up when
    // lightning flashes", 14 Nov 2026: neither the rain's clock nor the antialiasing explains it.)
    haze += lit, low += lit;
  }
  // The rain here ("Then rain", 14 Nov 2026). Streaks on five upright cylinders around the eye, 3 m to 31 m out,
  // each hidden where the view's depth is nearer: columns around the cylinder, in each a drop every metre or two
  // falling at 8 to 11 m/s, leaning by the wind's setting. (At first from 1.6 m, with drops 45 cm long every few
  // metres: few, long, bright lines that crossed each other, "The rain streaks ... look bad".) None under cover. What is rained on is a little darker (wet). Where a drop lands on what lies
  // flat (the ground, a deck, the sea; not the sides of things: "they look a bit weird on the sides of objects",
  // 14 Nov 2026), within 45 m a ring spreads, and within 18 m the drop kicks up a small splash ("we should also had
  // rain kick up"): a few centimetres high for the first third of the drop's second, found from the pixels under this
  // one in the picture (the ground there, and whether a drop has just landed on it).
  vec3 rain_light = vec3(0.0);
  float wet = 1.0, streaks = 0.0;
  vec3 wet_tint = vec3(0.0);  // (D315: what each colour channel of the wet look is off its brightness's: below)
  float wet_e = -1.0;  // (D315: the ground's reflectance as found, for WET_ALBEDO_VIEW)
  float open_here = -1.0;  // (D298: whether what is seen is in the open, once looked up: -1 not yet)
#ifndef OLD_WET_GLOSS
  vec4 gloss = vec4(0.0);  // (D433: the wet ground's gloss: rgb the sky it reflects, a its share; at the wetness here)
  vec3 gloss_lit = vec3(0.0);  // (D433: its sun's and moon's glints)
#ifdef WET_PUDDLE_VIEW
  vec4 puddle_view = vec4(-1.0);  // (D433: the puddles' mask, the damp round them, how open, the slope's facing's y)
#endif
#endif
  // D305: the streaks' and the flakes' fall from the clocks Sky::PrecipClocks sums (and the wind at the eye it follows);
  // false: as before (NXR_SKY_DEFINES=OLD_PRECIP_FALL, NXR_PRECIP_FALL_AB's off turns).
#ifndef OLD_PRECIP_FALL
  bool fall_new = mod(precip_c.z, 2.0) > 0.5;
#else
  bool fall_new = false;
#endif
  if (FV_RAIN && rain_now > 0.0 && (fog_off & 32) == 0) {
//@ext sky.fog_ps.9 begin
    // The rain's clock: the precipitation's own (precip_a.x, D305's Sky::PrecipClocks: only ever counting on, at most
    // 0.025 s a pass, wrapped at 3600 s), not the world's (eye.w): the world's is eased toward the server's and set
    // anew when it is off, which jerks every drop, and it grows with the match, so a drop's place (the clock times its
    // speed) keeps less and less of a fraction and the rain stutters, then stands still. This one stays under an hour,
    // where a float still resolves half a millisecond. Its wrap is seamless where the pattern repeats on the hour: the
    // rings and splashes (Drop: each cell's pace in whole 256 turns an hour, hashed round 256) and the new fall's
    // streaks (whole 256 rows an hour); the old fall's streaks (OLD_PRECIP_FALL, the A/B's off turns) step once then.
    float amount = rain_now, tsec = precip_a.x;
//@ext end
    // (With most of the lightning's light again, now that a flash is one smooth swell: unlit, the streaks went dark
    // against the lit scene for the flash's half second and came back after it, as if the rain stopped and began
    // again: runs fl0 and fl1.)
    vec3 streak = mix(calm, haze, 0.7) * 0.6 + vec3(0.015);
    // The cylinders' axis is the way the rain falls (straight down, leant by the wind), so every streak runs along
    // it: they lean together and draw toward one point, as rain does. (Upright cylinders with a lean on each made
    // streaks that crossed: run cov2.)
    // (D300: the way the match's wind blows, wind_b.xy, the clouds' drift's: toward -(6, 3); +(6, 3) before, against
    // the clouds, NXR_SKY_DEFINES=OLD_WIND_WAY.)
    vec2 wind_way = wind_b.xy * rain.x;
#ifndef OLD_WIND_FIELD
    // D299: by the wind where the eye is (WindLocal: the ground's shelter, rises and slopes, and the gusts), the
    // setting's lean on open level ground between gusts; at most 69 degrees. (wind_b.w 0: as before.)
    if (wind_b.w > 0.0) {
      // (D305: the wind at the eye as Sky::PrecipClocks follows it, over a moment: a gust leaned the whole cylinder of
      // streaks round the eye at once, and its far side swung up and down with it.)
      wind_way = (fall_new ? precip_a.zw : WindLocal(eye_world.xyz).xy) * rain.x;
      float lean = length(wind_way);
      if (lean > 2.6) wind_way *= 2.6 / lean;
    }
#endif
    vec3 axis = normalize(vec3(-wind_way.x, 1.0, -wind_way.y));
    vec3 e1 = normalize(cross(axis, vec3(0.0, 0.0, 1.0)));
    vec3 e2 = cross(axis, e1);
    float along_ray = dot(rd, axis);
    vec3 off = rd - along_ray * axis;
    float flat_len = length(off);
    float ang = atan(dot(off, e1), dot(off, e2));
//@ext sky.fog_ps.10 begin
    // (The old fall's, fall_new false: where along the rain's way the eye is, for the drops' places. Not the eye's
    // place in the world, which is large away from the origin and moves the drops along their way as the eye walks or
    // drives with the wind: the level D305 counts the drops' heights from (precip_a.y: the eye's height, followed up at
    // once and down no faster than half the slowest fall), along the way. The eye's going across moves no drop.)
    float eye_along = precip_a.y * axis.y;
//@ext end
    float sum = 0.0;
    // A downpour (the user, 17 Nov 2026: "make the rain itself more visible/dense at 100% weather"): from 75% of the
    // weather up, more drops in each column, longer and brighter, and a sixth cylinder further out.
    float heavy = smoothstep(0.75, 1.0, amount);
    // D305: the new fall (fall_new). The drops are placed in a SHEARED frame, not a turned one: a drop's place is its
    // column's place on the level plus the lean times its height (the way a drop blown by the wind falls), so a change
    // of the lean moves the drops sideways only, never up. (Turned with the lean, as before, the whole field swung round
    // the eye with every gust: the drops far up the lean, looking up into the rain, went up and down with it.) The ray
    // in that frame: per metre of it, sh across the level (where the columns stand) and rd.y up.
    vec2 sh = rd.xz + wind_way * rd.y;
    float sh_len = length(sh);
    float sh_ang = atan(sh.x, -sh.y);  // (round the up axis, from the same side as `ang` at no lean)
    // (A column's slant crosses the level at a slant: across it, a metre round the level is this much less. The
    // streaks kept as thin as before by it.)
    vec2 sh_t = vec2(-sh.y, sh.x) / max(sh_len, 1e-4);  // (the way round, on the level)
    float sh_across = fall_new ? sqrt(max(1.0 - pow(dot(sh_t, wind_way), 2.0) / (1.0 + dot(wind_way, wind_way)), 0.05)) : 1.0;
    // The drops' heights from the world's level, not the eye's (precip_a.y, Sky::PrecipClocks: the eye's height,
    // followed up at once and down no faster than half the slowest fall): the eye's own rise does not lift them.
    float eye_h = fall_new ? precip_a.y : 0.0;
    // (And as many in each way the eye looks: a cylinder's places a ray passes in a unit of the view go as its radius
    // squared over the cube of the ray's share across the cylinder's axis: flat_len turned, sh_len sheared.)
    float sh_seen = pow(clamp(sh_len / max(flat_len, 1e-3), 0.0, 8.0), 3.0);
    for (int i = 0; i < 6; ++i) {
      float fi = float(i);
      if (i == 5 && heavy < 0.01) break;
      // D434: the near rain drawn as particles (flag 2048, the weather particles' pass, a box 22 m round the eye): the
      // cylinders within it left out, the two past it as before.
      if (i < 4 && (fog_off & 2048) != 0) continue;
      float R = 3.0 * pow(1.8, fi);
      float t = fall_new ? R / max(sh_len, 1e-4) : R / max(flat_len, 0.05);
      float y = fall_new ? rd.y * t : eye_along + along_ray * t;
      // (D305: the new fall's columns as close as a downpour's, always: a downpour drew more columns and closer drops,
      // and each change of how hard it rained moved every column round its cylinder and every drop along its column.
      // Fewer of them shown instead, below, as many in all.)
      float per_m = 14.0 / (1.0 + 0.7 * fi) * (fall_new ? 1.8 : 1.0 + 0.8 * heavy);  // (more columns in a downpour)
      float u = (fall_new ? sh_ang : ang) * R * per_m + fi * 17.3;
      float wpx = max(fwidth(u), 1e-4);
      if (t > seen || flat_len < 0.05) continue;
      float col = floor(u);
//@ext sky.fog_ps.11 begin
      float h1 = h21(vec2(col, fi * 7.0 + 1.0)), h2 = h21(vec2(col, fi * 7.0 + 2.0)), h3 = h21(vec2(col, fi * 7.0 + 3.0));
//@ext end
      float half_w = 0.002 * per_m;  // half as thick as at first ("make the world rain itself about 50% thinner")
      float across = 1.0 - smoothstep(0.0, max(half_w, wpx), abs(fract(u) - 0.5 - (h1 - 0.5) * 0.6) * sh_across);
      across *= clamp(half_w / wpx, 0.15, 1.0);
//@ext sky.fog_ps.12
      float period = (1.2 + 1.3 * h2) * (1.0 - 0.35 * heavy);
      float v, row;
      if (fall_new) {
        // D305: each column's drops a fixed height apart (a downpour's spacing) and falling at a fixed speed straight
        // down the sheared frame (8 to 11 m/s down, the wind's way across with the lean), on the precipitation's own
        // clock (precip_a.x, Sky::PrecipClocks: only ever counting on, a step a pass of at most 0.025 s, so a drop moves
        // at most a third of the closest spacing a pass). Before, the clock (up to an hour) went times the speed over
        // the spacing as it was NOW: the spacing closed in a downpour (from 75% of the rain here), so each change of how
        // hard it rained counted the clock's whole hour of rows again at the new spacing and the streaks slid up the
        // columns, and down again (the user, 4 Dec 2026: "Rain and Snow play in both directions, and should only flow
        // downward, never upward"). Each column's speed in steps that fall a whole 256 rows in the clock's hour, so its
        // wrap at the hour moves the rows by whole 256s (hashed round 256: the same drop): no jump then either.
        period = (1.2 + 1.3 * h2) * 0.65;
        float speed = 8.0 + 3.0 * h1;
        float pace = floor(speed * 3600.0 / (256.0 * period) + 0.5) * (256.0 / 3600.0);  // (rows a second of the clock)
        v = (y + eye_h) / period + mod(precip_a.x * pace + h3 * 10.0, 256.0);
        row = mod(floor(v), 256.0);
      } else {
#ifndef OLD_RAIN_HASH
      // D303: the drops' rows counted round 256 and the clock's part wrapped with them. The rain's clock runs to an hour
      // (rain.z), so the row grew to 50,000 and the hash's input (col + row x 13) x 456 past 2^24, where a float keeps no
      // fraction: after about ten minutes of rain every row of a column hashed alike and its drops all showed or none
      // did. Wrapping the clock's part by 256 rows moves v by whole rows only, and the row is hashed round 256, so the
      // streaks go on without a jump; their hash's input stays as small as at the clock's start. (OLD_RAIN_HASH: before.)
      v = y / period + mod(tsec * (8.0 + 3.0 * h1) / period + h3 * 10.0, 256.0);
      row = mod(floor(v), 256.0);
#else
      v = (y + tsec * (8.0 + 3.0 * h1)) / period + h3 * 10.0;
      row = floor(v);
#endif
      }
      float show_p = amount * 0.85 + 0.13 * heavy;
      // (D305: as many drops as before over the cylinder: the share of the closer places shown times the share of them
      // the old spacing and columns had, 1 in a full downpour.)
      if (fall_new) show_p *= (1.0 + 0.8 * heavy) / 1.8 * 0.65 / (1.0 - 0.35 * heavy) * sh_seen;
      float on = step(1.0 - show_p, h21(vec2(col + row * 13.0, fi + 40.0)));
      if (i == 5) on *= heavy;
      float f = fract(v);
      float len = 0.3 / period * (1.0 + 0.15 * fi) * (1.0 + 0.45 * heavy);
      float along = smoothstep(0.0, len * 0.2, f) * (1.0 - smoothstep(len * 0.6, len, f));
//@ext sky.fog_ps.13 begin
      if (Covered(eye_world.xyz + rd * t) > 0.5) continue;
      sum += on * along * across * 0.55 / (1.0 + 0.3 * fi);
//@ext end
    }
    // A streak brightens what is behind it by a share (the pass's alpha, over 1) more than it adds a light of its
    // own, so it shows as well against a bright sky as against a dark one. (Only adding, the streaks were lost
    // against the lightning's glow, which is strongest high up: as a flash faded they came back from the bottom of
    // the view upward, "Rainfall still looks like it's being pulled-up when lightning flashes", 14 Nov 2026.)
    // (Shown nearly up to where the eye looks along the rain: looking up, the streaks fan out from that point as
    // rain coming at the eye does. Hidden from further off, a look up into a storm showed no rain at all.)
    // D195: thinner still within about 30 degrees of that point (the user, 18 Nov 2026: looking "toward the direction
    // rain is coming from ... looks like the player is in a circular tunnel": the cylinders' streaks lined up in rings).
    streaks = min(sum, 1.0) * smoothstep(0.05, 0.16, flat_len) * mix(0.25, 1.0, smoothstep(0.16, 0.5, flat_len));
    rain_light = streak * streaks * (0.45 + 0.45 * heavy);
    // (Not what faces down, a roof's or a porch's underside: 30 cm over a thin roof's underside is out in the rain
    // above it, and rings, splashes and the wet showed on the inside of the roofs: the user, 17 Nov 2026.)
//@ext sky.fog_ps.15 begin
    float open = facing.y < -0.5 ? 0.0 : 1.0 - Covered(P + vec3(0.0, 0.3, 0.0));
//@ext end
    if (!nothing && seen > 1.2) {
//@ext sky.fog_ps.16
      open_here = open;
      if (!rain_map_on) wet = 1.0 - 0.12 * amount * open;  // (D298: with the rain map, by the ground's wetness: below)
      // (D446: with the rings' switch (flag 131072) these older rings only on the sea, the owner's "Rings should only be
      // on water and puddles": the puddles' own below.)
      bool ring_water = true;
      if ((fog_off & 131072) != 0) {
        if (mod(ssr.z, 10.0) > 0.5) {
          float sea_r = textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).r;
          ring_water = sea_r > 0.0 && abs(sea_r - depth) <= 0.002 * depth;
        } else {
          ring_water = fog_b.z > 0.5 && P.y < sea + 0.1;
        }
      }
      // D479 (precip_c.x's 32; the owner: "We shouldn't have any of our older effects layered in with the imported
      // AtmosphereKit effects"): with the drops' own and the flipbook's rings (flag 131072, the sea and the puddles),
      // none of these older ones: they drew on the sea under the new within 30 m.
      if ((fog_off & 131072) != 0 && mod(floor(precip_c.x / 32.0), 2.0) > 0.5) ring_water = false;
      if (ring_water && seen < 45.0 && facing.y > 0.96 && open > 0.5 && P.y < eye_world.y - 0.05) {
        vec4 drop = Drop(P.xz, amount, tsec);
        float rr = length(P.xz - drop.xy);
        float ring = (1.0 - smoothstep(0.0, 0.012, abs(rr - drop.z * 0.13))) * (1.0 - drop.z) * (1.0 - drop.z);
        rain_light += streak * ring * drop.w * 0.6 * (1.0 - smoothstep(25.0, 45.0, seen));
      }
    }
    // The kick-up. Toward the ground in the picture: the way the rays go down. (D435: not with the near rain drawn as
    // particles, flag 2048: their splashes instead.)
    if (seen > 1.2 && (fog_off & 2048) == 0) {
      float dir = r_down.y < 0.0 ? 1.0 : -1.0;
      float ray_px = length(r_down);
      // How far off the ground under this pixel is (8 pixels down, of a 1440 pixel view), for the splash's size here.
      float scale = view.y / 1440.0;
      float d0 = texelFetch(depthTex, ivec2(gl_FragCoord.xy + vec2(0.0, dir * 8.0 * scale)), 0).r;
      float w0 = fog_b.x / max(d0, 1e-7);
      if (d0 > 1e-6 && w0 < 18.0) {
        float step_px = clamp(0.08 / (ray_px * w0) / 8.0, 1.0, 10.0);
        float kick = 0.0;
        vec3 before = vec3(0.0);
        for (int k = 1; k <= 9; ++k) {
          vec2 q = gl_FragCoord.xy + vec2(0.0, dir * float(k) * step_px);
          if (q.y < 0.0 || q.y >= view.y) break;
          float dq = texelFetch(depthTex, ivec2(q), 0).r;
          if (dq <= 1e-6) continue;
          float wq = fog_b.x / dq;
          vec3 rq = ViewRay(q);
          vec3 G = eye_world.xyz + rq * wq;
          vec3 was = before;
          before = G;
          if (k == 1) continue;
          float away = wq * length(rq);
          // Flat ground only (it hardly rises from one place to the next), not behind what this pixel shows, and
          // under the eye: what lies flat and is seen from beneath (a ceiling, a roof's underside) faces down.
          if (away > 18.0 || away > seen + 0.05 || abs(G.y - was.y) > 0.5 * length(G.xz - was.xz) + 0.003 ||
              G.y > eye_world.y - 0.05)
            continue;
          vec4 drop = Drop(G.xz, amount, tsec);
          if (drop.w < 0.5 || drop.z > 0.3 || Covered(G + vec3(0.0, 0.3, 0.0)) > 0.5) continue;
          float off = length(G.xz - drop.xy);
          float high = float(k) * step_px * ray_px * wq;
          float top = 0.075 * sin(3.14159 * drop.z / 0.3);
          if (off < 0.03 && high < top) kick = max(kick, (1.0 - off / 0.03) * (1.0 - 0.6 * high / max(top, 1e-4)));
        }
        rain_light += streak * kick * 0.8;
      }
    }
  }
  // D302: the falling snow here: flakes, not streaks. On six cylinders round the eye (1.6 m to 26 m out), each hidden
  // where the view's depth is nearer and under cover as the rain's streaks are, the cylinders' axis the way the flakes
  // go: they fall at 1.4 m/s and the wind (D299's here, its gusts in it) carries them, so in a gale they are driven
  // near level (a lean of 4 at the most, 76 degrees). On each, cells of a fifth of a metre and more (wider further out),
  // in each column of cells a flake every cell or so at the snowfall's share, each tumbling a little side to side as it
  // falls. A flake is a soft disc of 4 to 12 mm (bigger in heavy snow, as flakes clump), stretched along its way by
  // what it travels in a 60th of a second; never under about a pixel and a half across, fainter for it (its light kept),
  // so far off the flakes are a fine haze. Lit as snow is (SnowLight: the sky and the sun or the moon, a little forward
  // glow toward the sun), over the scene by how much each covers. Rain's streaks for the share that is rain.
  float flakes = 0.0;
  vec3 flake_light = vec3(0.0);
#ifndef OLD_SNOW
  // (D622: not with the near snow drawn as particles and none of this pass's own (D437 with D538): every cylinder
  // below is left out then, so nothing is drawn; its light was worked out for every pixel all the same.)
  bool flakes_none = (fog_off & 4096) != 0 && mod(floor(precip_c.x / 65536.0), 2.0) > 0.5;
  if (FV_FLAKES && snow_now > 0.0 && (fog_off & 32) == 0 && !flakes_none) {
    float tsec = rain.z;
    vec2 wv = wind_b.xy * max(wind_b.z, 0.0);  // (m/s, the way it blows)
#ifndef OLD_WIND_FIELD
    if (wind_b.w > 0.0) wv = (fall_new ? precip_a.zw : WindLocal(eye_world.xyz).xy) * max(wind_b.z, 0.0);  // (D305: followed)
#endif
    // (The lean: the wind at the flakes' height, a few metres up, is weaker than the match's; and a flake's own
    // fall is slowed and tumbled in it. As the wind's speed over 6 m/s: 48 degrees at 6.7 m/s (the match's 30%), 73 at
    // 20 m/s, at most 76.)
    const float kFall = 1.4;
    vec2 lean = wv / 6.0;
    float ll = length(lean);
    if (ll > 4.0) lean *= 4.0 / ll;
    vec3 axis = normalize(vec3(-lean.x, 1.0, -lean.y));
    vec3 e1 = normalize(cross(axis, vec3(0.0, 0.0, 1.0)));
    vec3 e2 = cross(axis, e1);
    float along_ray = dot(rd, axis);
    vec3 off = rd - along_ray * axis;
    float flat_len = length(off);
    float ang = atan(dot(off, e1), dot(off, e2));
    float speed = kFall * sqrt(1.0 + dot(lean, lean));  // (along the axis, m/s)
    float blur = speed / 60.0;
    float heavy = smoothstep(0.5, 1.0, snow_now);
    // D305: the new fall (fall_new), as the rain's streaks: in a sheared frame (a flake's place its column's on the
    // level plus the lean times its height), so a gust moves the flakes sideways, never up; each column's flakes a
    // fixed height apart, falling 1.4 m/s straight down the frame (along the lean in the world) on the precipitation's
    // clock, their heights from the world's level (precip_b.x: the eye's height, followed down no faster than half the
    // slowest flake). Before, the clock (up to an hour) went times the speed and the spacing as they were NOW, both from
    // the wind at the eye with its gusts: each gust counted the clock's whole hour of fall again at the new speed, and
    // the flakes rushed up and down by many metres a second (run d298_c_rainedge's trace: -80 to +65 m/s at clock 600).
    vec2 sh = rd.xz + lean * rd.y;
    float sh_len = length(sh);
    float sh_ang = atan(sh.x, -sh.y);
    float slant = sqrt(1.0 + dot(lean, lean));  // (a metre up the frame is this many along the flake's way)
    float sh_tl = dot(vec2(-sh.y, sh.x) / max(sh_len, 1e-4), -lean);  // (the way round against the lean, on the level)
    float sh_seen = pow(clamp(sh_len / max(flat_len, 1e-3), 0.0, 8.0), 3.0);  // (as many in each way: as the streaks')
    // (Its light: the sky all round, half the sun's as from a side, more toward the sun: ice scatters forward.)
    vec3 ls = normalize(sun_dir.xyz);
    float fwd = 0.9 + 1.2 * pow(max(dot(rd, ls), 0.0), 6.0);
    vec3 lit = SNOW_ALBEDO * (0.5 * (SnowSky(vec3(0.0, 1.0, 0.0)) + SnowSky(normalize(vec3(-rd.x, 0.15, -rd.z)))) +
                              (sun_color.rgb * sun_dir.w * (1.0 - sun_color.w) * clamp(world_light.x, 0.0, 1.0) * SNOW_SUN * fwd +
                               moon_light.rgb * 1.5) * view.z);
    // (And no darker than the snow's own veil a little brightened: against a bright snowy sky flakes lit as above
    // were grey dashes that read as rain, run d295_b_blizzard.)
    vec3 veil = mix(fog_color.rgb, vec3(dot(fog_color.rgb, vec3(0.2126, 0.7152, 0.0722))), 0.6) * 1.35 * view.z;
    lit = max(lit, veil * (1.0 - 0.7 * sun_color.w));
    float clear = 1.0;  // (what shows through all the flakes in front)
    for (int i = 0; i < 6; ++i) {
      float fi = float(i);
      // D437: the near snow drawn as particles (flag 4096, within 22 m of the eye): the cylinders within it left out.
      if (i < 5 && (fog_off & 4096) != 0) continue;
      // D538 (precip_c.x's 65536): none of its own beside them. Its last cylinder (26 m) showed only where the view
      // reaches past it, the sky and far land: round dots there and nowhere nearer. The reference data runs its snow
      // particles alone (to 25 m), no pass of this kind.
      if ((fog_off & 4096) != 0 && mod(floor(precip_c.x / 65536.0), 2.0) > 0.5) continue;
      float R = 1.6 * pow(1.75, fi);
      float t = fall_new ? R / max(sh_len, 1e-4) : R / max(flat_len, 0.05);
      // (D907: the flakes' fwidth taken before this pixel's own `continue`, as the rain's is: inside control flow that
      // differs between the 2x2 group it is undefined, flakes of random sizes along the edges of what stands in front.)
      float u_w = fwidth((fall_new ? sh_ang : ang) * R / (0.2 * (1.0 + 0.4 * fi)));
      if (t > seen || flat_len < 0.05) continue;
      float y = fall_new ? rd.y * t + precip_b.x : along_ray * t;
      float cell = 0.2 * (1.0 + 0.4 * fi);
      // (Before, the rows were drawn further apart in a strong wind, so at 60 frames a second a flake never moved more
      // than a third of the way to the next: the spacing followed the gusts too. In the sheared frame a flake falls
      // 1.4 m/s against the rows' fixed 0.2 m and more however hard it blows; as few flakes as before are shown there.)
      float cell_v = fall_new ? cell : max(cell, blur * 3.2);
      float u = (fall_new ? sh_ang : ang) * R / cell;
      float px_m = max(u_w, 1e-4) * cell;  // (metres a pixel at this cylinder)
      float col = floor(u);
      float h1 = h21(vec2(col, fi * 7.0 + 61.0)), h3 = h21(vec2(col, fi * 7.0 + 63.0));
      float v, row;
      vec2 id;
      if (fall_new) {
        // (Each column's pace in steps that fall a whole 256 rows in the clock's hour: no jump at its wrap.)
        float pace = floor((0.8 + 0.4 * h1) * kFall * 3600.0 / (256.0 * cell) + 0.5) * (256.0 / 3600.0);  // (rows a second)
        v = y / cell_v + mod(precip_a.x * pace + h3 * 10.0, 256.0);
        row = mod(floor(v), 256.0);
        id = vec2(col, row + fi * 101.0);
      } else {
        v = (y + tsec * speed * (0.8 + 0.4 * h1)) / cell_v + h3 * 10.0;
        row = floor(v);
        id = vec2(col, mod(row, 4096.0) + fi * 101.0);  // (kept small for the hash: the clock runs to an hour)
      }
      float show_p = snow_now * (0.55 + 0.35 * heavy);
      if (fall_new) show_p *= cell / max(cell, blur * 3.2) * sh_seen;  // (D305: as many as before, as the streaks)
      float present = step(1.0 - show_p, h21(id + 0.37));
      if (present <= 0.0) continue;
      float ha = h21(id + 5.1), hb = h21(id + 9.7), hc = h21(id + 13.3);
      float tumble = 1.3 + 1.5 * hc;
#ifndef OLD_PRECIP_FALL
      tumble = floor(tumble * 572.958 + 0.5) / 572.958;  // (D305: whole turns in the clock's hour: no jump at its wrap)
#endif
      float fx = 0.5 + 0.3 * (ha - 0.5) + 0.14 * sin(tsec * tumble + hc * 6.2832);
      float fy = 0.5 + 0.3 * (hb - 0.5);
      vec2 d = vec2((fract(u) - fx) * cell, (fract(v) - fy) * cell_v);
      if (fall_new) {
        // (In the world's metres: a step round the level and a step up the frame (along the lean) are not at right
        // angles: d.y along the flake's way, d.x across it.)
        float along = d.x * sh_tl / slant + d.y * slant;
        float all2 = d.x * d.x + 2.0 * d.x * d.y * sh_tl + d.y * d.y * slant * slant;
        d = vec2(sqrt(max(all2 - along * along, 0.0)), along);
      }
      d.y = max(abs(d.y) - blur * 0.5, 0.0);
      float rad = (0.002 + 0.004 * hc) * (1.0 + heavy);
      float drawn = max(rad, 0.75 * px_m);
      float a = (1.0 - smoothstep(drawn * 0.3, drawn, length(d))) * min((rad * rad) / (drawn * drawn), 1.0);
      a *= 0.9;
      if (a <= 0.002) continue;
      if (Covered(eye_world.xyz + rd * t) > 0.5) continue;
      flakes += clear * a;
      clear *= 1.0 - a;
    }
    flakes *= smoothstep(0.02, 0.1, flat_len);  // (looking straight along their way: they come at the eye)
    flake_light = lit;
  }
#endif
  // D298: what was rained on is darker for as long as it is wet (the rain map's wetness: it rises while it rains there
  // and dries over minutes after, Sky::PrepareRainMap), in the open only (the rain's cover, as the rain's own). The sea
  // only while it rains on it. native_x_renderer_ground_wet sets it everywhere (wet under a clear sky too). Soaked
  // ground 18% darker (WET_DARK; the sea 12% while it rains, as all was before): a film of water darkens a bright
  // surface such as sand by a quarter, a dark one by more (Lekner and Dorf 1988), and the light here is what is drawn,
  // not the surface's own colour, so the one number stays on the light side of that.
#ifndef WET_DARK
#define WET_DARK 0.18
#endif
#ifndef WET_LIGHT
#define WET_LIGHT 2.0
#endif
  // D622: the wet look is worked out after the lying snow (below): where the snow covers all of a pixel it hides it.
  // The snow's own changes to it are kept here and done after it, in the same order (snow_wet, foliage_wet, road_wet).
  float snow_wet = 0.0, road_wet = 1.0;
  bool snow_wet_set = false, foliage_wet = false, road_wet_set = false;
  // D302: the snow lying on what the view holds (the weather model's "snow cover from snowfall and melting"): the rain
  // map's cover where each pixel is (it grows with the snow that falls there and melts, Sky::PrepareRainMap; or as set
  // everywhere), laid over the scene in its place as white snow lit as snow is (SnowLight) - a layer in this pass, not
  // the game's own textures:
  //  - on what faces up only (the facing from the view's depth four places round, 1 to 4 pixels off by the distance,
  //    each side the nearer of the two so an edge does not bend it): whole to 37 degrees of slope, none past 63; none
  //    on walls and undersides;
  //  - not under cover: what has something within SNOW_ROOF m over it along the game's shadow map's light (a roof, a
  //    deck's overhang, a vehicle, a tree); a taller thing's shadow is the open sky's shade and keeps its snow;
  //  - not on the sea (its mask, as the wetness), the sky, or what is within 1.2 m of the eye (what is held);
  //  - deeper in hollows (the terrain's height against its mean 6 m round) and in the wind's lee (D299's map: where the
  //    wind is slowed), thinner on exposed rises; laid in patches (the weather map's noise at 23 and 4 m) that join up
  //    as it deepens, so a thin cover is patchy and a deep one whole;
  //  - the wet look gone under it (wet).
  // At night, where a lamp lights the ground brighter than the snow would be lit, the lamp's light (the scene's own) is kept.
#ifndef SNOW_ROOF
#define SNOW_ROOF 6.0
#endif
  float snow_c = 0.0;
  vec3 snow_rgb = vec3(0.0);
#ifndef OLD_SNOW
  if (FV_SNOW_LYING && snow.z > 0.5 && snow_b.z > 0.5 && rain_map_on && !nothing && seen > 1.2) {
    float lie = snow.y >= 0.0 ? clamp(snow.y, 0.0, 1.0) : SnowMapAt(P.xz);
    bool on_sea = false;
    if (mod(ssr.z, 10.0) > 0.5) {
      float sea_d = textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).r;
      on_sea = sea_d > 0.0 && abs(sea_d - depth) <= 0.002 * depth;
    } else {
      on_sea = fog_b.z > 0.5 && facing.y > 0.96 && P.y < sea + 0.1;
    }
    bool on_vehicle = SnowOffVehicles() && abs(SurfaceMaskAt(gl_FragCoord.xy).a - 0.8) < 0.1;  // D504
    if (lie > 0.002 && !on_sea && !on_vehicle) {
      vec2 px = gl_FragCoord.xy;
      bool build_up = (fog_off & 65536) != 0;  // D438
      float foot = 0.0, sn = 0.0;  // (D438: what a pixel spans there; the scatter's size)
      vec3 N;
      float up;
      bool on_model = false;
      if (build_up) {
        // D438: the smooth facing of what it lies on (SnowSmoothFacing), the measured cover's slope (AtmosphereKit
        // surface-weather.md 3.2: whole to 27 degrees, none past 49).
        float on_it;
        // (D646, D647: on a model, not on the heightmap's own ground, which is smooth already.)
        on_model = terr.z < 0.5 || abs(P.y - TerrainHeightAtP(P.xz)) > 0.12 + 0.02 * seen;
        N = SnowSmoothFacing(P, SnowEdgesSoft() && on_model ? SnowUpSoft(P, facing, rd, seen) : facing.y, on_it);
        up = clamp(4.41176 * (N.y - 0.66), 0.0, 1.0) * on_it;
      } else {
      // (Further apart further off: one pixel's steps of the stored depth on far slopes made terraces whose edges
      // stood up as bright dashes along the contours, run d295_d_iwo.)
      float np = floor(clamp(seen / 30.0, 1.0, 4.0));
      vec3 pl = SnowPoint(px - vec2(np, 0.0)), pr = SnowPoint(px + vec2(np, 0.0));
      vec3 pd = SnowPoint(px - vec2(0.0, np)), pu = SnowPoint(px + vec2(0.0, np));
      vec3 dx = length(pr - P) < length(P - pl) ? pr - P : P - pl;
      vec3 dy = length(pu - P) < length(P - pd) ? pu - P : P - pd;
      N = cross(dx, dy);
      N = dot(N, N) > 1e-12 ? normalize(N) : facing;
      if (dot(N, rd) > 0.0) N = -N;
      up = smoothstep(0.45, 0.8, N.y);
      }
      if (up > 0.0) {
        float amount = lie * up;
        float snow_thick = 1.0;  // (D500: the hollows' and the lee's share, for the snow's thickness, not its cover)
        vec3 Ps = P;  // (D501: the snow's visible surface, the trail field's parallax)
        float trail_fade = 0.0, trail_cover = 0.0, trail_hit = 0.749;
        // (Hollows and rises: on the terrain only, within half a metre of its heightmap.)
        if (terr.z > 0.5) {
          float g0 = TerrainHeightAtP(P.xz);
          float on_ground = 1.0 - smoothstep(0.3, 0.9, abs(P.y - g0));  // (faded: an airfield's pad over it showed its edge)
          if (on_ground > 0.0) {
            float ring = 0.25 * (TerrainHeightGather(P.xz + vec2(6.0, 0.0)) + TerrainHeightGather(P.xz - vec2(6.0, 0.0)) +
                                 TerrainHeightGather(P.xz + vec2(0.0, 6.0)) + TerrainHeightGather(P.xz - vec2(0.0, 6.0)));
            float hollow = 1.0 + 0.3 * on_ground * clamp((ring - g0) / 1.2, -1.0, 1.0);
            if (SnowEven() && build_up) snow_thick *= hollow; else amount *= hollow;
          }
        }
        // (The lee: D299's map, its wind's speed there against the open ground's; only with a wind to drift it.)
        if (mod(wind_map.w, 2.0) > 0.5 && wind_b.z > 2.0) {
          vec2 wn = vec2(textureSize(windMapTex, 0));
          vec2 wuv = (P.xz / max(wind_map.z, 1.0) - wind_map.xy) / max(wn, vec2(1.0));
          vec2 we = min(wuv, 1.0 - wuv);
          if (min(we.x, we.y) > 0.0) {
            vec4 wt = textureLod(windMapTex, clamp(wuv, vec2(0.0), vec2(1.0)), 0.0);
            float sp = length(wt.xy);
            if (!(isnan(sp) || isinf(sp))) {
              float drift_by = smoothstep(2.0, 8.0, wind_b.z);
              float lee = 1.0 + drift_by * (0.4 * clamp(1.0 - sp, 0.0, 1.0) - 0.15 * clamp(sp - 1.1, 0.0, 1.0));
              if (SnowEven() && build_up) snow_thick *= lee; else amount *= lee;
            }
          }
        }
        // (Not what is under 0.9 m of the point: grass casts into the shadow map, and snow buries it.)
        // D304: where the blocker map reaches, whatever stands over the point along the snow's way keeps it off, however
        // high (a hangar's roof); past it, as before, only what is within SNOW_ROOF along the sun (a taller thing's
        // shadow is the open sky's shade).
        float roof = CoverHeight(P + N * 0.3);
        float roof_top;
        float roof_limit = BlockTop(P + N * 0.3, roof_top) ? 1e8 : SNOW_ROOF;
        if (SoftCover()) {
          // D445; D494: in the kit's look the disc wider by the snow's lean (the blocker map's 0.5 m texels, seen along
          // a blizzard's lean of up to 4 m a metre, drew the lee of a tank or a tower as a stepped edge 1 to 2 m a
          // step, runs ro46 and ro48: the stepped line in c44 was this, not the roads), so the cover's ramp is wide
          // enough for the scatter to break it into patches.
          float cov = SnowKitTextures() ? SnowCoverSoftR(P + N * 0.3, 0.9 + 0.6 * min(length(block_a.xy), 4.0))
                                        : SnowCoverSoft(P + N * 0.3);
          if (snow_d.w > 0.5 && cov < 0.999 && wind_b.z > 2.0 && dot(wind_b.xy, wind_b.xy) > 1e-6) {
            // D495: a little blows in under cover through what is open on the windward side (the owner: "a little
            // blows in through windward openings"): up to 30% of the cover outside, in a strong wind, within 2 m of an
            // opening upwind, less further in.
            vec3 up_w = -vec3(normalize(wind_b.xy).x, 0.0, normalize(wind_b.xy).y);
            float open_up = 0.0;
            for (int k = 1; k <= 3; ++k) {
              float d = 0.7 * float(k);
              float rk = CoverHeight(P + N * 0.3 + up_w * d), tk;
              float lk = BlockTop(P + N * 0.3 + up_w * d, tk) ? 1e8 : SNOW_ROOF;
              if (!(rk > 0.9 && rk < lk)) open_up = max(open_up, 1.0 - d / 2.8);
            }
            cov = max(cov, 0.3 * smoothstep(2.0, 10.0, wind_b.z) * open_up);
          }
          amount *= cov;
        } else if (SmoothGround()) {
          // D442: the same over eight places in a 0.45 m disc pushed by the world's noise (as CoveredSoft): a soft,
          // uneven edge to the snow under a roof or a tree, not the cover map's square texels.
          vec3 q = P + N * 0.3;
          vec2 warp = vec2(vnoise(q.xz / 1.7), vnoise(q.xz / 1.7 + vec2(7.3, 1.9))) - 0.5;
          warp += 0.5 * (vec2(vnoise(q.xz / 0.6 + vec2(3.1, 5.7)), vnoise(q.xz / 0.6 + vec2(9.4, 2.2))) - 0.5);
          q += vec3(warp.x, 0.0, warp.y) * 0.5;
          float a0 = vnoise(q.xz / 2.3 + vec2(1.7, 8.1)) * 6.2831853, kept = 0.0;
          for (int k = 0; k < 8; ++k) {
            float a = a0 + 2.3999632 * float(k), r = 0.45 * sqrt((float(k) + 0.5) / 8.0);
            vec3 qk = q + vec3(cos(a), 0.0, sin(a)) * r;
            float rk = CoverHeight(qk), tk;
            float lk = BlockTop(qk, tk) ? 1e8 : SNOW_ROOF;
            kept += rk > 0.9 && rk < lk ? 0.0 : 1.0;
          }
          amount *= smoothstep(0.1, 0.9, kept / 8.0);
        } else {
          amount *= roof > 0.9 && roof < roof_limit ? 0.0 : 1.0;
        }
        if (build_up && SnowOpenTops() && amount > 0.0) amount *= SnowOpenAbove(P, on_model ? facing : N, seen, on_model);  // D647
        {
          // D495: under where a cover stood (a roof since destroyed, a vehicle since driven off), only the snow that
          // has fallen since it went (the shelter map's, in the cover's measure): it builds up again there over time
          // and does not appear all at once. (As a share of the cover outside: the drifts and hollows kept.)
          vec2 sh;
          if (SnowShelterAt(P.xz, sh) && P.y < sh.g - (SnowShelterSoft() ? 0.9 : 0.4)) amount *= clamp(sh.r / max(lie, 1e-3), 0.0, 1.0);
        }
        float n1 = textureLod(weatherTex, P.xz / 23.0, 0.0).r, n2 = textureLod(weatherTex, P.xz / 4.1 + 0.37, 0.0).g;
        float n = clamp(n1 * 0.65 + n2 * 0.35, 0.0, 1.0);
        snow_c = max(smoothstep(n - 0.15, n + 0.15, amount * 2.0), 0.5 * amount) * smoothstep(0.0, 0.05, amount);
        if (build_up) {
          // D438: the measured cover (surface-weather.md 3.2): the cover less a breakup noise, its edges by the CC0
          // snow scatter (a tile every 5 m) at a slope of 8: patches that join up as it builds, soft-edged; all of
          // it on the world's x and z and smooth fields (nothing of the view's pixels).
          // (Its mip by what a pixel spans there: no sparkle far off.)
          foot = seen * length(normalize(ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0))) - rd) / max(abs(rd.y), 0.2);
          sn = float(textureSize(snowScatterTex, 0).x);
          float sc = sn > 1.0 ? textureLod(snowScatterTex, P.xz / 5.0, max(log2(foot * sn / 5.0), 0.0)).r : 0.5;
          float cover_g = amount - 0.35 * n;
          snow_c = clamp(8.0 * (cover_g - 0.2 * sc), 0.0, 1.0) * smoothstep(0.0, 0.05, amount);
          if (SnowKitTextures()) {
            // D494: the kit's cover as it is (surface-weather.md 3.2): the cover times the slope's share less the CC0
            // surface noise's g (a tile every 500 m, in the scatter's alpha), edged by the CC0 scatter (a tile every
            // 5 m, triplanar on slopes, 4.6) at a slope of 8: the edge breaks into the scatter's patches, not a line.
            float gnoise = sn > 1.0 ? textureLod(snowScatterTex, P.xz / 500.0 + 0.13, 0.0).a : 0.31;
            float sck = sn > 1.0 ? SnowTri2(snowScatterTex, P, N, 5.0, foot).r : 0.45;
            cover_g = amount - gnoise;
            if (SnowMarch() && snow_f.w > 0.5) {
              trail_fade = (1.0 - smoothstep(20.0, 30.0, seen)) * (1.0 - smoothstep(snow_f.z, 4.0 * snow_f.z, foot));
              trail_cover = cover_g;
              vec2 toff = SnowTrailMarch(P, rd, N, cover_g, trail_fade, trail_hit);
              Ps = P + vec3(toff.x, 0.0, toff.y);
              sck = sn > 1.0 ? SnowTri2(snowScatterTex, Ps, N, 5.0, foot).r : 0.45;
            }
            // (D646: on a model at a gentler slope, the scatter's grain lighter: its thin ridges read as strings there.)
            snow_c = SnowEdgesSoft() && on_model ? smoothstep(0.0, 1.0, 3.2 * (cover_g - 0.12 * sck + 0.02))
                                                 : clamp(8.0 * (cover_g - 0.2 * sck), 0.0, 1.0);
            snow_c *= smoothstep(0.0, 0.05, amount);
          }
          // Frost round the snow while it freezes (AtmosphereKit ice_formation's frost: crystalline patches spreading
          // with the amount): a thin white of up to 45% in the scatter's finer patches (a tile every 1.2 m) where the
          // cover has not closed, from 0 to -4 degrees.
          float freeze = clamp(-snow.w / 4.0, 0.0, 1.0);
          if (freeze > 0.0) {
            float fp = sn > 1.0 ? textureLod(snowScatterTex, P.xz / 1.2 + 0.37, max(log2(foot * sn / 1.2), 0.0)).r : 0.5;
            float frost = freeze * smoothstep(0.01, 0.2, amount) * smoothstep(0.35, 0.75, fp) * 0.45;
            snow_c = max(snow_c, frost * (1.0 - snow_c));
          }
        }
        if (snow_c > 0.0) {
          // (In the game's own shadow the sun's light is off: four looks round the point, half a metre apart, so the
          // shadow map's own steps on a slope in shade do not stand out as lit dashes, run d295_e_iwo.)
          // (D304: the sun's shadow map's, whatever covers the snow.)
          float sunlit = 0.0;
          if (SmoothGround()) {
            // D442: eight looks in a 0.9 m disc turned by the world's noise, each eased over the height of what is in
            // the way (0.6 to 1.5 m): the shade's edge on the snow soft, not the shadow map's stepped texels (run
            // pp_blk2_12).
            float a0 = vnoise(P.xz / 1.9 + vec2(4.2, 0.7)) * 6.2831853;
            for (int k = 0; k < 8; ++k) {
              float a = a0 + 2.3999632 * float(k), r = 0.9 * sqrt((float(k) + 0.5) / 8.0);
              float h = ShadowCoverHeight(P + N * 0.3 + r * vec3(cos(a), 0.0, sin(a)));
              sunlit += (h < 1e8 ? 1.0 - smoothstep(0.6, 1.5, h) : 1.0) * 0.125;
            }
            sunlit = smoothstep(0.0, 1.0, sunlit);
          } else {
            for (int k = 0; k < 4; ++k) {
              float a = 2.0944 * float(k);
              float h = ShadowCoverHeight(P + N * 0.3 + (k == 0 ? vec3(0.0) : 0.5 * vec3(cos(a), 0.0, sin(a))));
              sunlit += h > 0.9 && h < 1e8 ? 0.0 : 0.25;
            }
          }
          // (D438: lit by the smooth facing tilted by the CC0 snow normal (the scatter texture's g and b, a tile every
          // 5 m, its mip by what a pixel spans): no facet of the ground's triangles in its light.)
          vec3 NL = N;
          vec2 kit_relief = vec2(0.0);  // (D494: the kit's normal's tilt, for its relief below)
          if (build_up && sn > 1.0) {
            vec2 dn = textureLod(snowScatterTex, Ps.xz / 5.0, max(log2(foot * sn / 5.0), 0.0)).gb * 2.0 - 1.0;
            NL = normalize(N + vec3(dn.x, 0.0, dn.y) * 0.5);
            if (SnowKitTextures() && textureSize(snowNormalTex, 0).x > 1) {
              // D494: the kit's ground normal (surface-weather.md 3.4, 4.7): the CC0 snow normal (a tile every 5 m,
              // triplanar on slopes) plus its wind-swept drifts (two layers, chosen by how the wind runs along z) x
              // 0.7, the drifts by how hard the wind blows (none in a calm), over the smooth facing.
              vec2 s2 = SnowTri(snowNormalTex, Ps, N, 5.0, foot).rg * 2.0 - 1.0;
              if (SnowBrighter()) {  // (D499: a second look turned 37 degrees, its tilt turned back; the two averaged)
                vec3 q = vec3(0.7986 * Ps.x - 0.6018 * Ps.z, Ps.y, 0.6018 * Ps.x + 0.7986 * Ps.z) + vec3(17.3, 0.0, 5.9);
                vec2 t2 = SnowTri(snowNormalTex, q, N, 5.0 * 1.37, foot).rg * 2.0 - 1.0;
                s2 = 0.5 * (s2 + vec2(0.7986 * t2.x + 0.6018 * t2.y, -0.6018 * t2.x + 0.7986 * t2.y));
              }
              if (textureSize(snowSweptTex, 0).x > 1) {
                vec4 sw = SnowTri2(snowSweptTex, Ps, N, 5.0, foot);
                vec2 wd = length(wind_b.xy) > 1e-4 ? normalize(wind_b.xy) : vec2(0.0);
                s2 += mix(sw.rg - 0.5, sw.ba - 0.5, abs(wd.y)) * 0.7 * smoothstep(2.0, 12.0, wind_b.z);
              }
              if (trail_fade > 0.0) {
                // D501: the kit's trodden snow (3.4): its rough normal where the field is pressed under resting
                // (saturate(3.75 - 5 x the mean of three taps)), and the rims from the field's slope (taps 3.5 cm to -x
                // and -z, x depth / 0.035 x 1.7 x the cover).
                float h0 = SnowTrailAt(Ps.xz), hL = SnowTrailAt(Ps.xz - vec2(0.035, 0.0)), hD = SnowTrailAt(Ps.xz - vec2(0.0, 0.035));
                vec2 rough = SnowTri(snowNormalTex, Ps, N, 5.0, foot).ba * 2.8 - 1.4;
                s2 = mix(s2, rough, clamp(3.75 - 5.0 * (h0 + hL + hD) / 3.0, 0.0, 1.0) * trail_fade);
                s2 += vec2(hL - h0, hD - h0) * (SNOW_TRAIL_DEPTH / 0.035 * 1.7) * clamp(trail_cover, 0.0, 1.0) * trail_fade;
              }
              NL = normalize(vec3(s2.x + N.x, N.y, s2.y + N.z));
              kit_relief = s2;
            }
          }
          snow_rgb = SnowLight(NL, sunlit);
          // How bright: the light worked out here (the sky's and the sun's in our sky's own measure) knows nothing of
          // how the game lights its world (its own key and ambient by the hour, its shadows, D295's dimming), and at
          // dusk and under an overcast it left the snow no brighter than the sand under it (runs d295_b_air_light_dusk,
          // d295_b_blizzard). So the brighter of it and SNOW_SCENE times the scene's own light round the pixel (five
          // places 6 pixels apart, the ground's texture evened out): a ground of about a third of snow's reflectance
          // lit as the game lights it, at most 0.95. Its colour: the light worked out, with SNOW_TINT of the scene's (the game's dusk warmth).
          vec3 under = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
          const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
          float o = 6.0 * view.y / 720.0;
          vec2 lim = view.xy - 1.0;
          vec3 round_it = under + texelFetch(sceneTex, ivec2(clamp(px + vec2(o, 0.0), vec2(0.0), lim)), 0).rgb +
                          texelFetch(sceneTex, ivec2(clamp(px - vec2(o, 0.0), vec2(0.0), lim)), 0).rgb +
                          texelFetch(sceneTex, ivec2(clamp(px + vec2(0.0, o), vec2(0.0), lim)), 0).rgb +
                          texelFetch(sceneTex, ivec2(clamp(px - vec2(0.0, o), vec2(0.0), lim)), 0).rgb;
          round_it *= 0.2;
          if (any(isnan(round_it)) || any(isinf(round_it))) round_it = vec3(0.0);
          if (any(isnan(under)) || any(isinf(under))) under = vec3(0.0);
          float la = max(dot(snow_rgb, kL), 1e-4), ls = dot(round_it, kL);
          vec3 tint = mix(snow_rgb / la, ls > 1e-4 ? round_it / ls : snow_rgb / la, SNOW_TINT);
          // (Six tenths of the scene's excess, tried against a dark pad's outline at dusk, left the snow there a muddy
          // brown, run d295_e_light_dusk: all of it, and the outline stays.)
          float lum = max(la, min(SNOW_SCENE * ls, 0.95));
          if (SnowEven() && build_up) {
            vec3 above = SNOW_ALBEDO * SnowSkyAbove(P, haze, snow_now) * SNOW_SKY;
            float lab = dot(above, kL);
            lum = max(la, lab);
            tint = lab > 1e-4 ? above / lab : snow_rgb / la;
          } else if (SnowBrighter()) {  // (D499)
            float hemi = SNOW_ALBEDO * SnowSkyHemi() * SNOW_SKY;
            lum = max(max(la, hemi), min(SNOW_SCENE * ls, max(0.95, 1.15 * hemi)));
          }
          // (D438: not the scene's own pixel's shading under it, which follows how the game shaded the ground there:
          // the snow's brightness from smooth inputs only.)
          snow_rgb = tint * lum * (SnowEven() && build_up ? 1.0 : 0.95 + 0.07 * n2) *
                     (build_up ? 1.0 : mix(1.0, clamp(dot(under, kL) / max(ls, 1e-4), 0.8, 1.15), 0.4));
          if (build_up && SnowKitTextures()) {
            // D494: the snow's relief in its light: the kit's normal's tilt toward the light's way over the ground
            // (the sun's where it shines, the bright side of an overcast's sky, which is the sun's side, otherwise),
            // up to a fifth brighter or darker; in a thin layer, the ground's own grain showing through it (its
            // brightness against its surroundings', as the photos' gravel reads speckled white), fading under as the
            // layer deepens (the kit's depth, 0.12 m at full cover).
            vec2 lh = sun_dir.xz;
            lh = dot(lh, lh) > 1e-6 ? normalize(lh) : vec2(0.6, 0.8);
            float lit_by = mix(0.45, 1.0, sunlit * clamp(world_light.x, 0.0, 1.0) * (1.0 - clamp(sun_color.w, 0.0, 1.0)));
            snow_rgb *= clamp(1.0 + 1.6 * lit_by * dot(kit_relief, lh), 0.8, 1.2);
            float thin = 1.0 - smoothstep(0.45, 1.0, amount);
            float grain = clamp(dot(under, kL) / max(ls, 1e-4), 0.55, 1.6);
            if (SnowBrighter() || SnowEven())  // (D499: at most 0.35, broken by noise, so the ground's own tiling does not show as dots)
              snow_rgb *= mix(1.0, clamp(grain, 0.75, 1.35), 0.35 * thin * vnoise(P.xz / 3.1 + vec2(2.7, 8.3)));
            else
              snow_rgb *= mix(1.0, grain, 0.55 * thin);
          }
          if (!any(isnan(under)) && !any(isinf(under))) snow_rgb = max(snow_rgb, under * 1.25 * clamp(sun_color.w, 0.0, 1.0));
          snow_wet = snow_c, snow_wet_set = true;  // (D622: wet = mix(wet, 1.0, snow_c), wet_tint *= 1.0 - snow_c, below)
        }
      }
    }
  }
  // D447 to D450: what the surface weather's mask marks, under the snow (flags 1048576, 2097152, 4194304, 8388608:
  // native_x_renderer_snow_grass_neutral, _snow_grass_match, _snow_foliage, _snow_roads; none without the mask).
  vec3 surf_rgb = vec3(0.0);
  float surf_w = 0.0;
  if (FV_SNOW_LYING && snow.z > 0.5 && snow_b.z > 0.5 && rain_map_on && !nothing && seen > 1.2 &&
      (FOG_FLAGS & (1048576 | 2097152 | 4194304 | 8388608)) != 0) {
    vec4 sm = SurfaceMaskAt(gl_FragCoord.xy);
    float lie_here = snow.y >= 0.0 ? clamp(snow.y, 0.0, 1.0) : SnowMapAt(P.xz);
    vec3 here = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
    if (any(isnan(here)) || any(isinf(here))) here = vec3(0.0);
    const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
    float foot_s = seen * length(normalize(ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0))) - rd);
    // The light that falls here as the snow takes it (SnowLight's, one look at the game's shadow map), and the lying
    // snow's brightness under it (as D302 works it out: the brighter of it and SNOW_SCENE times the scene's own light
    // round the place, 12 pixels out at 720 lines, at most 0.95).
    float hc_s = ShadowCoverHeight(P + vec3(0.0, 0.3, 0.0));
    float sunlit_s = hc_s > 0.9 && hc_s < 1e8 ? 0.0 : 1.0;
    vec3 snow_up = SnowLight(vec3(0.0, 1.0, 0.0), sunlit_s);
    float o_s = 12.0 * view.y / 720.0;
    vec2 lim_s = view.xy - 1.0;
    vec3 round_s = vec3(0.0);
    for (int k = 0; k < 4; ++k) {
      vec2 d = k == 0 ? vec2(o_s, 0.0) : k == 1 ? vec2(-o_s, 0.0) : k == 2 ? vec2(0.0, o_s) : vec2(0.0, -o_s);
      round_s += texelFetch(sceneTex, ivec2(clamp(gl_FragCoord.xy + d, vec2(0.0), lim_s)), 0).rgb * 0.25;
    }
    if (any(isnan(round_s)) || any(isinf(round_s))) round_s = vec3(0.0);
    float la_s = max(dot(snow_up, kL), 1e-4);
    float snow_lum = max(la_s, min(SNOW_SCENE * dot(round_s, kL), 0.95));
    vec3 light_s = SnowLight(facing.y > -0.2 ? facing : vec3(0.0, 1.0, 0.0), sunlit_s) / SNOW_ALBEDO;
    // (The mask's plants are kept where their depth is the scene's: a card lying flat on the ground marks the ground
    // seen through its clear parts too, and the snow there went to the leaves' dusting, the ground's tracks showing
    // through it in patches, run sg1_17_08_on. What lies on the heightmap's ground within a few centimetres (more
    // further off, where the drawn terrain strays from it) is ground, not a plant.)
    float plant = 1.0;
    {
      vec3 ntp;
      float on_p, hol_p;
      if (WetTerrain(P, ntp, on_p, hol_p))
        plant = smoothstep(0.06 + 0.02 * seen, 0.15 + 0.04 * seen, abs(P.y - TerrainHeightAtP(P.xz)));
    }
    // D669: the grass, its own colour kept, is speckled as the palms are: no white (D447, D448 not on it), the dusting
    // below. A blade is the grass at its foot too, so only what lies flat at the ground's height is the ground.
    float blade = 0.0;
    if (SnowGrassSpeckle()) {
      blade = step(0.5, sm.b);
      plant = mix(plant, max(plant, 1.0 - smoothstep(0.75, 0.92, facing.y)), blade);
      sm.b = 0.0;
    }
    sm.r *= plant;
    if (!SnowGrassBlades()) sm.b *= plant;  // (D526: the white grass's blades are not the ground)
    // D447: the game's own green taken off the white grass, in step with its white (precip_b.y, D428's now): on the
    // grass drawn white (the mask's b: the undergrowth, whose green is its colour map, sampler_ugCacheColormap), and
    // on the ground where it shows the white grass layer through the terrain's tint (lime: a reflectance over 0.25 that
    // is green over blue, the light's colour divided out, on the heightmap's ground). Its colour's own light kept.
    float white_now = clamp(precip_b.y, 0.0, 1.0);
    vec3 adj = here;
    float adj_w = 0.0;
    if (SurfaceFlag(1048576) && white_now > 0.0) {
      vec3 e = here / max(light_s, vec3(1e-4));
      float le = dot(e, kL);
      float lime = smoothstep(0.2, 0.35, le) * smoothstep(0.04, 0.15, (e.g - e.b) / max(le, 0.02)) *
                   smoothstep(-0.05, 0.05, e.g - e.r * 0.9);
      float tg, on_g, hol;
      vec3 ntg;
      float ground_here = WetTerrain(P, ntg, on_g, hol) ? on_g : 0.0;
      float haze = 0.0;
      if (GroundHaze() && ground_here > 0.0 && lie_here > 0.002) {
        float mx = max(e.r, max(e.g, e.b)), mn = min(e.r, min(e.g, e.b));
        haze = ground_here * smoothstep(0.12, 0.3, (mx - mn) / max(mx, 0.02)) *
               smoothstep(0.03, -0.01, e.b - min(e.r, e.g)) * smoothstep(0.55, 0.8, e.g / max(e.r, 0.02)) *
               smoothstep(0.1, 0.25, le) * smoothstep(0.002, 0.05, lie_here);
      }
      float k = white_now * max(sm.b, max(lime * ground_here * smoothstep(0.3, 0.6, facing.y), haze));
      if (k > 0.0) {
        vec3 grey = light_s * le * vec3(0.97, 0.99, 1.0);
        bool haze_white = haze > 0.0 && GroundHazeWhite();
        if (haze_white) grey = mix(grey, light_s * vec3(0.76, 0.79, 0.84), clamp(lie_here, 0.0, 1.0));  // D543
        adj = mix(adj, grey, k);
        // (D535: and the haze no brighter than the lying snow here.)
        float lg = dot(adj, kL), cap = snow_lum * (haze_white ? 1.0 : 0.92);
        if (haze > 0.0 && lg > cap) adj *= mix(1.0, cap / lg, haze);
        adj_w = max(adj_w, 1.0);
      }
    }
    // D448: the white grass no brighter than the lying snow under the same light: its brightness eased down to the
    // snow's (snow_lum) where it is over it, the texture's own light and shade kept under that.
    if (SurfaceFlag(2097152) && white_now > 0.0 && sm.b > 0.5) {
      float la = dot(adj, kL), top = snow_lum * mix(1.0, 0.92, white_now);
      if (GrassLift()) {
        // D534: two ways, toward the snow's brightness: what is over it held at it, what is darker lifted on the knee
        // (a blade with no light of its own at 0.63 of it, the texture's light and shade kept between), with the white.
        float to = top - 0.4 * top * (1.0 - exp(-max(top - la, 0.0) / (0.4 * top)));
        float lv = mix(la, to, white_now);
        adj *= lv / max(la, 1e-4);
        adj_w = 1.0;
      } else if (la > 0.6 * top) {
        float soft = 0.6 * top + 0.4 * top * (1.0 - exp(-(la - 0.6 * top) / (0.4 * top)));
        adj *= soft / max(la, 1e-4);
        adj_w = 1.0;
      }
    }
    if (adj_w > 0.0) surf_rgb = adj, surf_w = 1.0;
    // D449: snow on the upper parts of foliage (the owner: "white on the upper parts of foliage"): a speckled dusting
    // where the leaves face up (the view's facing on the foliage the mask's r marks: its leaf cards) and nothing over
    // them (the blocker map's top within 0.3 to 1.2 m: the crown's top leaves, not those under it), by a fine noise in
    // the world (6 and 15 cm, off the world's axes; evened out to its mean as a pixel spans it far off), covering more
    // as the snow lies deeper (from a trace to 60% cover: up to some 60% of such leaves), melting with it. Its
    // colour the lying snow's (SnowLight, at the snow's brightness under this light). In place of the build-up's
    // cover there (a solid coat on the crown's top).
    if (SurfaceFlag(4194304) && sm.r > 0.5 && lie_here > 0.002) {
      float grow = smoothstep(0.02, 0.6, lie_here);
      float upf = smoothstep(0.1, 0.7, facing.y);
      if (blade > 0.5) {
        // D669: a blade stands, so hardly any of it faces up: its upper part by its height over the ground instead
        // (from 4 to 35 cm; far off, where the drawn ground strays from the heightmap, an even share). Chosen.
        float hg = terr.z > 0.5 ? P.y - TerrainHeightAtP(P.xz) : 0.35;
        upf = max(upf, 0.9 * mix(smoothstep(0.04, 0.35, hg), 0.7, smoothstep(12.0, 35.0, seen)));
      }
      float ch = CoverHeight(P + vec3(0.0, 0.05, 0.0));
      float exposed = ch > 1e8 ? 1.0 : 1.0 - smoothstep(0.3, 1.2, ch);
      vec2 t1 = SoftCoverTurn(vec2(P.x + 0.7 * P.y, P.z - 0.5 * P.y));
      vec2 t2 = SoftCoverTurn(vec2(P.z + 0.6 * P.y, P.x + 0.4 * P.y)) + vec2(5.1, 3.7);
      float fine = clamp(foot_s / 0.06, 0.0, 1.0), mid = clamp(foot_s / 0.15, 0.0, 1.0);
      float nz = mix(vnoise(t1 / 0.06), 0.5, fine) * 0.6 + mix(vnoise(t2 / 0.15), 0.5, mid) * 0.4;
      float th = 0.82 - 0.38 * grow, wdt = 0.05 + 0.3 * fine;
      float dust = smoothstep(th - wdt, th + wdt, nz) * upf * exposed * grow;
      vec3 nl = normalize(mix(facing, vec3(0.0, 1.0, 0.0), 0.6));
      vec3 dl = SnowLight(nl, sunlit_s);
      float ld = max(dot(dl, kL), 1e-4);
      snow_rgb = dl / ld * max(ld, min(snow_lum, 0.95));
      snow_c = dust;
      foliage_wet = true;  // (D622: wet = 1.0, wet_tint = vec3(0.0), below)
    }
    // D450: roads under snow (the owner's: roads stay mostly clear, a thin broken dusting with slush and wet
    // darkening; along both edges a grey-brown band of dirty pushed snow with a soft, noisy edge, then white snow
    // beyond; puddles still form). The road's decals (the mask's g) looked at round the place over 1.2 m (RoadNear),
    // its edge pushed by the world's noise (0.5 and 0.2 m): mostly road, the snow kept off but for a dusting in the CC0
    // scatter's finer patches (a tile every 1.2 m); from its edge out some 0.9 m, the snow mixed toward the ground
    // under it (pushed snow is dirty with it), most at the road's edge.
    if (SurfaceFlag(8388608) && snow_c > 0.0) {
      // (D456, precip_c.x's 2: the smooth blur of the mask, and the edge's breakup gentle and at the world's scale:
      // 2.4 m and 0.8 m, some 0.25 m either way at the most, where D450's 0.5 m and 0.2 m moved it as far as it
      // undulated.)
      bool road_smooth = mod(floor(precip_c.x / 2.0), 2.0) > 0.5;
      float near_g = SnowInWorld() ? RoadNearWorld(P, seen, foot_s, 1.2)
                     : road_smooth ? RoadNearSmooth(foot_s, 1.2) : RoadNear(P, seen, foot_s, 1.2);
      if (near_g > 0.01) {
        vec2 tr = SoftCoverTurn(P.xz);
        float jn = road_smooth ? (vnoise(tr / 2.4 + vec2(1.3, 4.4)) - 0.5) * 0.14 + (vnoise(tr / 0.8 + vec2(6.1, 0.3)) - 0.5) * 0.05
                               : (vnoise(tr / 0.5 + vec2(1.3, 4.4)) - 0.5) * 0.25 + (vnoise(tr / 0.2 + vec2(6.1, 0.3)) - 0.5) * 0.12;
        float mn = near_g + jn;
        float clear = smoothstep(0.55, 0.8, mn);
        float band = smoothstep(0.06, 0.3, mn) * (1.0 - clear);
        float sn = float(textureSize(snowScatterTex, 0).x);
        float fp = sn > 1.0 ? textureLod(snowScatterTex, P.xz / 1.2 + 0.71, max(log2(foot_s * sn / 1.2), 0.0)).r : 0.5;
        float dusting = smoothstep(0.62, 0.8, fp) * 0.55;
        snow_c *= mix(1.0, dusting, clear);
        // (Dirty: the ground's own colour under it, lit as the snow, mixed in by up to 45% at the road's edge.)
        vec3 g_e = clamp(here / max(light_s, vec3(1e-4)), vec3(0.0), vec3(1.0));
        float bl = band * (0.25 + 0.2 * smoothstep(0.3, 0.55, mn));
        snow_rgb = mix(snow_rgb, snow_rgb * mix(vec3(1.0), g_e / max(dot(g_e, kL), 0.05) * 0.55, 0.7), bl);
        // Slush and wet on the cleared road: darker as the snow on it melts into it.
        road_wet = 1.0 - 0.3 * clear * smoothstep(0.02, 0.4, lie_here), road_wet_set = true;  // (D622: wet = min(wet, road_wet), below)
      }
    }
  }
  if (FV_SNOW_LYING && snow_c > 0.0 && SnowDeckLight() && abs(SurfaceMaskAt(gl_FragCoord.xy).a - 0.2) < 0.04) {
    // D642: the CC0 scatter's finer patches (a tile every 1.2 m, as the roads' dusting, D450), more of them in some
    // places than others (the world's noise at 3 m), thinning out as the snow there does.
    float foot_d = seen * length(normalize(ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0))) - rd);
    float sn_d = float(textureSize(snowScatterTex, 0).x);
    vec2 td = SoftCoverTurn(P.xz);
    float fd = sn_d > 1.0 ? textureLod(snowScatterTex, td / 1.2 + 0.37, max(log2(foot_d * sn_d / 1.2), 0.0)).r : 0.5;
    // (The scatter's red is 0.45 in the middle, 0.6 at its 95th hundredth and 0.51 at its 75th: from a fifth of the
    // deck under specks to six tenths, never whole. Far off, where a pixel spans the specks, their mean share in their place.)
    float pd = smoothstep(0.2, 0.8, vnoise(td / 3.1 + vec2(4.2, 1.6)));
    float th_d = mix(0.505, 0.41, pd);
    float specks = smoothstep(th_d, th_d + 0.05, fd);
    snow_c *= mix(specks, mix(0.2, 0.58, pd), smoothstep(0.03, 0.15, foot_d)) * SNOW_DECK;
  }
  vec3 snow_mix = vec3(0.0);  // (D637: FV_SNOW_READ's: what the snow and the white grass lay over the scene)
#ifndef OLD_SNOW_WET_LATE
  // Roads, foliage and deck speckles can uncover wet ground after snow_wet was saved.
  if (snow_wet_set) snow_wet = min(snow_wet, snow_c);
  if (FV_SNOW_OUT) {
#else
  if (FV_SNOW_OUT) {
#endif
#ifdef FV_SNOW_OUT_DECL
    // (D637: as the composite below lays them: the snow over the scene by its cover, then the white grass over what
    // shows through it.)
    out_color = vec4(snow_rgb * snow_c + (1.0 - snow_c) * surf_rgb * surf_w, snow_c);
    out_snow1 = vec4(snow_wet_set ? snow_wet : -1.0, road_wet_set ? road_wet : -1.0, foliage_wet ? 1.0 : 0.0, surf_w);
#endif
    return;
  }
#ifdef FV_SNOW_READ_DECL
  if (FV_SNOW_READ && snow.z > 0.5 && snow_b.z > 0.5 && rain_map_on && !nothing && seen > 1.2) {
    vec4 s0 = texelFetch(snowOut0Tex, ivec2(gl_FragCoord.xy), 0), s1 = texelFetch(snowOut1Tex, ivec2(gl_FragCoord.xy), 0);
    snow_mix = s0.rgb, snow_c = s0.a, surf_w = s1.a;
    if (s1.r >= 0.0) snow_wet = s1.r, snow_wet_set = true;
    if (s1.g >= 0.0) road_wet = s1.g, road_wet_set = true;
    foliage_wet = s1.b > 0.5;
  }
#endif
  // D298, D315, D433 to D485: the wet look (moved here by D622). Not where the lying snow covers all of the pixel
  // (snow_c 1): there the snow's wet (mix(wet, 1.0, 1.0)) and the gloss's share (1 - snow_c) leave nothing of it.
  bool wet_hidden = snow_c >= 1.0;
#if defined(WET_ALBEDO_VIEW) || defined(WET_PUDDLE_VIEW)
  wet_hidden = false;  // (the developers' views show it everywhere)
#endif
  if (!wet_hidden) {
  if (FV_WET && rain_map_on && !nothing && seen > 1.2) {
    float inside;
    vec2 rm = RainMapAt(P.xz, inside);
    // (The sea where its draws are (the mask, as the sea's reflection takes it) and what is seen there is them; the
    // plane's height alone took the beach's flat sand within half a metre of it for the sea, run d291_d_wetclear.)
    bool water;
    if (mod(ssr.z, 10.0) > 0.5) {
      float sea_d = textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).r;
      water = sea_d > 0.0 && abs(sea_d - depth) <= 0.002 * depth;
    } else {
      water = fog_b.z > 0.5 && facing.y > 0.96 && P.y < sea + 0.1;
    }
    float soaked = water ? rm.r : (rain_map_b.z >= 0.0 ? clamp(rain_map_b.z, 0.0, 1.0) : rm.g);
    if (soaked > 0.002) {
      if (open_here < 0.0) open_here = facing.y < -0.5 ? 0.0 : 1.0 - Covered(P + vec3(0.0, 0.3, 0.0));
#ifdef OLD_WET_DARK
      wet = 1.0 - (water ? 0.12 : WET_DARK) * soaked * open_here;
#else
      // D315: the ground by OpenPBR's coat darkening, the film of water a coat on it (lib/sky/wet_darkening.glsl): by
      // its own reflectance, per colour channel, in place of WET_DARK's one number. Its reflectance is the scene's
      // colour over the light that falls here, the sky's and the sun's as the snow is lit (SnowLight: one look at the
      // game's shadow map) times WET_LIGHT, held to 0.03 to 0.85 where that light is not the game's (dusk, a lamp).
      // WET_LIGHT: the game lights its world brighter than our sky's own measure (as SNOW_SCENE found for the snow):
      // without it Wake Island's sunlit sand came out at 0.6 to over 1 (NXR_SKY_DEFINES=WET_ALBEDO_VIEW, run
      // d315_view), with 2 at 0.3 to 0.5, about what such sand is. Soaked sand (about 0.4) keeps some 65% of its
      // light, dark earth 55%, and the weaker channels go first, so it deepens in colour. The sea as before.
      if (water) {
        wet = 1.0 - 0.12 * soaked * open_here;
      } else {
#ifdef OLD_WET_GLOSS
        vec3 here = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
        if (any(isnan(here)) || any(isinf(here))) here = vec3(0.0);
        float hc = ShadowCoverHeight(P + facing * 0.3);
        vec3 white = SnowLight(facing, hc > 0.9 && hc < 1e8 ? 0.0 : 1.0) / SNOW_ALBEDO * WET_LIGHT;
        const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
        vec3 e = clamp(here / max(dot(white, kL), 1e-4), vec3(0.03), vec3(0.85));
        wet_e = dot(here, kL) / max(dot(white, kL), 1e-4);
        vec3 wet_rgb = mix(vec3(1.0), WetKeep(e), soaked * open_here);
        wet = dot(wet_rgb, kL);
        wet_tint = wet_rgb - wet;
#else
        vec3 here = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
        if (any(isnan(here)) || any(isinf(here))) here = vec3(0.0);
        vec3 lit_facing = facing;
        // D442: how open the place is, softly (CoveredSoft: no square texels of the cover's map at a roof's dry edge).
        // Ground only: on a wall half the disc falls in the wall's own footprint, and the old single look is kept
        // there (run pp_r5: light and dark squares on the fences).
        if (SmoothGround() && facing.y > 0.3)
          open_here = mix(open_here, 1.0 - CoveredSoft(P + vec3(0.0, 0.3, 0.0)), smoothstep(0.3, 0.6, facing.y));
        // D445: a wall's own soft look, in the air in front of it along the face (flag 524288): no rectangles of
        // the cover's texels on it.
        if (SoftCover() && facing.y < 0.6 && facing.y > -0.5)
          open_here = mix(WallOpenSoft(P, facing, rd), open_here, smoothstep(0.3, 0.6, facing.y));
        float wet_amt = soaked * open_here;
        // D433: with the puddles (flag 1024), the ground's smooth facing (on the terrain its heightmap's, not the view's
        // depth's flat triangles: by those the ground's light, and so its darkening, changed from one triangle to the
        // next) for its light, its slope and the water's; the puddles' mask (WetPuddle) and the damp round them.
        vec2 pud = vec2(0.0);
        vec3 wet_nt = vec3(0.0, 1.0, 0.0);
        float wet_on = 0.0;
        float hollow = 0.0;
        bool puddles = (fog_off & 1024) != 0 && open_here > 0.0;
        // D481 (precip_c.x's 64; the owner: "Puddles should not be able to form on vehicles"): none where the surface
        // weather mask's alpha marks what is not the ground (the vehicles' draws, as the wet copy knows them; fences,
        // trees and the undergrowth): no puddle, its reflection, ripples or the drops' rings there.
        if (puddles && mod(floor(precip_c.x / 64.0), 2.0) > 0.5 && SurfaceMaskAt(gl_FragCoord.xy).a > 0.5) puddles = false;
        // D485 (precip_c.x's 128; the owner: "Let's also skip sandbags getting the wetness shader. They'll just keep
        // their dark tint when wet."): where the mask's alpha is a half (the profile's porous, cloth things: the
        // sandbags), only the wet darkening: no puddle (the white patches on the bags' flat tops were D433's puddles
        // mirroring the sky), no sheen, rings, film or beads.
        float mask_a = SurfaceMaskAt(gl_FragCoord.xy).a;
        bool darken_only = mod(floor(precip_c.x / 128.0), 2.0) > 0.5 && mask_a > 0.25 && mask_a < 0.75;
        if (darken_only) puddles = false;
        if (puddles && WetTerrain(P, wet_nt, wet_on, hollow)) {
          // (D442: not a wall's foot: the terrain's wider reach (WetTerrain) took the lowest metres of the fences for
          // ground, rings and all, in blocks, run pp_r4. The view's facing only tells a wall from the ground here.)
          if (SmoothGround()) wet_on *= smoothstep(0.3, 0.6, facing.y);
          lit_facing = normalize(mix(facing, wet_nt, wet_on));
        }
        float hc = ShadowCoverHeight(P + lit_facing * 0.3);
        vec3 white = SnowLight(lit_facing, hc > 0.9 && hc < 1e8 ? 0.0 : 1.0) / SNOW_ALBEDO * WET_LIGHT;
        const vec3 kL = vec3(0.2126, 0.7152, 0.0722);
        vec3 e = clamp(here / max(dot(white, kL), 1e-4), vec3(0.03), vec3(0.85));
        wet_e = dot(here, kL) / max(dot(white, kL), 1e-4);
        if (puddles) {
          // (What is green by its own colour, the light's taken off channel by channel: at dusk the grass under an
          // orange light is not green in the picture, and puddles lay on it, run wp4_dusk_true.)
          float leafy = WetLeafy(here / max(white, vec3(1e-4)));
          pud = WetPuddle(P, lit_facing, seen, wet_amt, hollow * wet_on, leafy) * smoothstep(0.5, 0.9, open_here);
          wet_amt = max(wet_amt, pud.y);
#ifdef WET_PUDDLE_VIEW
          puddle_view = vec4(pud, open_here, lit_facing.y);
#endif
        }
        vec3 wet_rgb = mix(vec3(1.0), WetKeep(e), wet_amt);
        // (In the water its colour toward water's measured by 0.35 of it.)
        if (pud.x > 0.0) wet_rgb = mix(wet_rgb, vec3(0.0208, 0.0186, 0.0162) / e, 0.35 * pud.x);
        // D433: the water's gloss on the puddles, the sheen round them, as wet as it is here.
        if ((fog_off & 1024) != 0 && open_here > 0.0 && (pud.x > 0.0 || WET_SHEEN > 0.0) && !darken_only) {
          gloss = WetGloss(P, rd, facing, seen, sea, pud.x, rain_now, precip_a.x, wet_nt, wet_on, gloss_lit) * wet_amt;
          gloss_lit *= wet_amt;
        }
        // D446: only on water: the puddles (fading in with their mask) and the sea, not on wet ground, grass or sand
        // (the owner, 12 Dec 2026: "Rings should only be on water and puddles"; there the splashes only).
        // D435: the rain's rings on wet ground that faces up, out of the puddles too (flag 131072; AtmosphereKit's
        // wet_overlay: "up-facing ground gets animated raindrop ripples", its ring the ripple's tilt times its
        // highlight 6, saturated): the CC0 ripple flipbook's rain rings (WetRipple, a tile every 2.5 m at 30 frames a
        // second, its mip by what a pixel spans), catching the sky's light where they tilt; up by the smooth facing
        // (lit_facing: the heightmap's on the terrain), not under cover, within 30 m.
        if ((fog_off & 131072) != 0 && open_here > 0.0 && rain_now > 0.01 && seen < 30.0 && !darken_only) {
          float foot = seen * length(normalize(ViewRay(gl_FragCoord.xy + vec2(1.0, 0.0))) - rd) / max(abs(rd.y), 0.15);
          float rip_lod = log2(max(foot, 1e-4) / (2.5 / 128.0));
          float up = smoothstep(0.85, 0.97, lit_facing.y) * smoothstep(0.3, 0.6, facing.y);
          if (rip_lod < 4.5 && up > 0.0) {
            // (The rain's own strength, at least 0.6: the rings are the drops', and a light rain's are as deep.)
            vec2 rs = WetRipple(P.xz, max(rain_now, 0.6), 0.0, precip_a.x, clamp(rip_lod, 0.0, 4.0)) *
                      (1.0 - smoothstep(3.0, 4.5, rip_lod));
            // D446: with the drops' own rings (precip_b.w 1), those within 10 m, where the puddles' splashes are born;
            // the flipbook's only past that, faint (0.35), where each drop's ring is under a pixel.
            if (precip_b.w > 0.5) {
              float near_r = 1.0 - smoothstep(9.0, 12.0, seen);
              rs = mix(rs * 0.35, ImpactRings(P.xz, precip_b.z, foot), near_r);
            }
            // A ring's two sides: its crest, tilted toward the eye, mirrors the higher, brighter sky; its trough,
            // tilted away, the dark ground (the water as the original's: a mirror of reflectance 0.04 rising to
            // all of it at grazing, Schlick). Its slope toward the eye, worked out on the level, times that light.
            vec2 to_eye = normalize(-rd.xz + vec2(1e-5));
            float tilt = dot(rs, to_eye);
            float graze = clamp(1.0 - abs(rd.y), 0.0, 1.0);
            float fres = 0.04 + 0.96 * pow(graze, 5.0);
            vec3 sky_hi = mix(horizon_color.rgb, zenith_color.rgb, 0.8) * view.z;
            float fade = wet_amt * up * open_here * (1.0 - smoothstep(20.0, 30.0, seen));
#ifndef RING_VIEW
            fade *= water ? 1.0 : smoothstep(0.05, 0.5, pud.x);  // (D446: water only)
#else
            fade = 1.0;  // (NXR_SKY_DEFINES=RING_VIEW, a developer's: the drops' rings on any wet ground, to see them)
#endif
            // (Ring strength: the flipbook's slope is about 0.2 to 0.5 at a ring; 4 times it a crest's mirror of the
            // sky, more as the view grazes; a trough as much darker.)
            // (4 times it left them faint at 1080p, run pp_r3: 12 times, the crest at most the sky's whole light.)
            float k = 12.0 * (0.35 + fres);
            gloss.rgb += clamp(max(tilt, 0.0) * k, 0.0, 1.0) * max(sky_hi, 2.0 * here) * fade;
            wet_rgb *= 1.0 - clamp(max(-tilt, 0.0) * k * 0.8, 0.0, 0.7) * fade;
          }
        }
        // D475 (precip_c.x's 16; the owner: "I'm thinking fences and trees shouldn't get the run-offs"): none of the
        // run-off's film nor the beads where the surface weather's mask's alpha is set (fences, trees, palms, the
        // undergrowth: the profile's list); their darkening and gloss as before.
        float runs_here = mod(floor(precip_c.x / 16.0), 2.0) > 0.5 ? 1.0 - SurfaceMaskAt(gl_FragCoord.xy).a : 1.0;
        if (darken_only) runs_here = 0.0;  // (D485)
        // D436: the run-off down wet walls and steep faces (flag 32768): darker where the film runs (a sheen on it
        // sparkled as noise, run pp_hut: left out).
        if ((fog_off & 32768) != 0 && open_here > 0.0 && seen < 80.0 && runs_here > 0.0) {
          float foot = seen * length(normalize(ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0))) - rd);
          // D467 (precip_c.x's 8): more under an opening the view shows, within 25 m (the owner: windows "without
          // glass (such as when glass is destroyed), the run-offs apply to those if there is no overhang above them").
          float more = 0.0;
          if (mod(floor(precip_c.x / 8.0), 2.0) > 0.5 && seen < 25.0 && abs(facing.y) < 0.5)
            more = OpeningAbove(P, facing) * (1.0 - smoothstep(18.0, 25.0, seen));
          float film = WallRunoff(P, facing, max(wet_amt, 0.8 * more * open_here), max(rain_now, more * rain_now), precip_a.x, foot, more) *
                       (1.0 - smoothstep(40.0, 80.0, seen));
          wet_rgb *= 1.0 - 0.4 * film * runs_here;
        }
        // D453: beads of rain on wet walls, windows and the sides of things (precip_c.x 1): each bead a little darker
        // on its lower side and catching the light on its upper, as rain falls on it now, within 30 m.
        // (D458, precip_c.x's 4: none within 1.5 m of the eye, on what is held: the first person weapon.)
        if (mod(precip_c.x, 2.0) > 0.5 && (mod(precip_c.x, 8.0) < 3.5 || seen > 1.5) && open_here > 0.0 && rain_now > 0.01 &&
            seen < 30.0 && runs_here > 0.0) {
          float foot = seen * length(normalize(ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0))) - rd);
          vec2 bead = WallBeads(P, facing, rain_now * open_here, precip_a.x, foot) * (1.0 - smoothstep(20.0, 30.0, seen)) * runs_here;
          wet_rgb *= 1.0 - 0.3 * clamp(-bead.x, 0.0, 1.0) - 0.1 * bead.y;
          gloss.rgb += clamp(bead.x, 0.0, 1.0) * 0.5 * here;
        }
        wet = dot(wet_rgb, kL);
        wet_tint = wet_rgb - wet;
#endif
      }
#endif
    }
  }
  }
  // (D622: the lying snow's changes to the wet look, as they were made inside it.)
#if !defined(OLD_SEA_RINGS) && !defined(OLD_WET_GLOSS)
  // D648: the rain's rings on the sea ("Rings should only be on water and puddles", D446): the sea is not in the depth
  // this pass reads (P is the sea's floor there), so the wet look's own rings above never came on it. On the sea's
  // surface as the reflections find it: its draws' depth, or its plane without them. The flipbook's rings alone (the
  // drops' own are born on the land).
  if (FV_WET && rain_map_on && (fog_off & 131072) != 0 && fog_b.z > 0.5 && rd.y < -1e-4 && eye_h > 0.05) {
    float ts = eye_h / -rd.y;
    bool sea_here;
    if (mod(ssr.z, 10.0) > 0.5) {
      float sea_d = textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).r;
      sea_here = sea_d > 0.0 && (nothing || sea_d >= 0.998 * depth);
      if (sea_here) ts = fog_b.x / sea_d * rl;
    } else {
      sea_here = nothing || ts <= L + 0.2 + 0.002 * L;
    }
    if (sea_here && ts > 1.2 && ts < 30.0) {
      vec3 S = eye_world.xyz + rd * ts;
      float inside;
      float sea_rain = RainMapAt(S.xz, inside).r * (1.0 - snow_share);
      float foot = ts * length(normalize(ViewRay(gl_FragCoord.xy + vec2(1.0, 0.0))) - rd) / max(abs(rd.y), 0.15);
      float rip_lod = log2(max(foot, 1e-4) / (2.5 / 128.0));
      if (sea_rain > 0.01 && rip_lod < 4.5) {
        vec3 here = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
        if (any(isnan(here)) || any(isinf(here))) here = vec3(0.0);
        vec2 rs = WetRipple(S.xz, max(sea_rain, 0.6), 0.0, precip_a.x, clamp(rip_lod, 0.0, 4.0)) *
                  (1.0 - smoothstep(3.0, 4.5, rip_lod)) * mix(0.7, 0.35, smoothstep(10.0, 12.0, ts));
        float tilt = dot(rs, -rd.xz / max(length(rd.xz), 1e-5));
        float fres = 0.04 + 0.96 * pow(clamp(1.0 - abs(rd.y), 0.0, 1.0), 5.0);
        vec3 sky_hi = mix(horizon_color.rgb, zenith_color.rgb, 0.8) * view.z;
        float fade = (1.0 - Covered(S + vec3(0.0, 0.3, 0.0))) * (1.0 - smoothstep(20.0, 30.0, ts)) *
                     smoothstep(0.0, 0.2, sea_rain);
        float k = 12.0 * (0.35 + fres);  // (the puddles' rings' strength)
        gloss.rgb += clamp(max(tilt, 0.0) * k, 0.0, 1.0) * max(sky_hi, 2.0 * here) * fade;
        wet *= 1.0 - clamp(max(-tilt, 0.0) * k * 0.8, 0.0, 0.7) * fade;
      }
    }
  }
#endif
  if (snow_wet_set) {
    wet = mix(wet, 1.0, snow_wet);
    wet_tint *= 1.0 - snow_wet;
  }
  if (foliage_wet) wet = 1.0, wet_tint = vec3(0.0);
  if (road_wet_set) wet = min(wet, road_wet);
#ifdef SNOW_VIEW
  // (A developer's: red the snow laid, green how much faces up, blue where it is held off by cover.)
  if (!nothing) {
    out_color = vec4(vec3(snow_c, smoothstep(0.5, 0.85, facing.y), CoverHeight(P + vec3(0.0, 0.3, 0.0)) < SNOW_ROOF ? 1.0 : 0.0) * 0.5 * view.z, 0.0);
    return;
  }
#endif
#endif
  // D190: the sea's reflection of the renderer's own (the user, 17 Nov 2026: "turn those reflections off and use our own
  // SSR on them and the water"; the game's own is a day sky's cube map, which the draw path leaves out of the sea's
  // shaders while this is on). The sea is the plane at its height (Sky::ReadSea): a pixel whose ray meets it before
  // what the depth holds (or at it) shows the sea. Its facing: up, rippled by a few small waves (more with the wind,
  // calmer far off). The reflected ray is marched through the view's depth (40 steps growing from about half a metre);
  // where it passes behind what is drawn, that is what the sea shows. Where it leaves the view or meets only the sky:
  // the sky drawn in its direction if that is in the view, else the sky's own palette that way. As much as Fresnel
  // gives (2% straight down to all of it at a grazing look), taken from the game's own colour of the water.
  vec3 sea_refl = vec3(0.0);
  float sea_f = 0.0;
  vec3 dbg_sky = vec3(0.0), dbg_own = vec3(0.0);  // D204 debug 7 to 9: the sky mirrored, where from, the water's own
  float dbg_src = 0.0;
  vec3 dbg_add = vec3(0.0);
  float dbg_self = 0.0, dbg_f0 = 0.0, dbg_got = 0.0;
//@ext sky.fog_ps.17 begin
  if (FV_SEA && ssr.x > 0.0 && fog_b.z > 0.5 && rd.y < -1e-4 && eye_h > 0.05) {
//@ext end
    float ts = eye_h / -rd.y;
    // (Where the sea's draws are, when they could be drawn again (ssr.z); flat ground at the sea's height is not it.
    // With them, the sea is wherever they are, its waves too: by the plane alone the crests near the eye, above it,
    // were left out (the user, 17 Nov 2026: "isn't being used at near-field").)
    bool masked = mod(ssr.z, 10.0) > 0.5;
    bool sea_here = masked ? !nothing && textureLod(seaMaskTex, gl_FragCoord.xy / view.xy * ssr.w, 0.0).r > 0.0
                           : nothing || ts <= L + 0.2 + 0.002 * L;
    if (sea_here) {
      if (masked) ts = fog_b.x / depth * rl;  // the surface drawn, its waves
      vec3 S = eye_world.xyz + rd * ts;
      float tsec = eye.w;
      // (D299: not by the wind field's wind on that water: its lee and gusts changed the ripples' fine detail in the
      // picture by 1 to 2%, unseen beside the game's own waves, run d292_i_wake_sea_lee.)
      float amp = (0.05 + 0.14 * ssr.y) / (1.0 + ts / 150.0);
      // (Waves alone, five of them, lay in even bands across the middle distance: run ssr_g1. Their phases are now
      // shifted by a drifting noise, and two octaves of the noise's own slope are added.)
      vec2 g = vec2(0.0);
      vec2 warp = vec2(vnoise(S.xz * 0.045 + tsec * 0.02), vnoise(S.xz * 0.045 + 7.3 - tsec * 0.017)) * 6.0;
      for (int k = 0; k < 5; ++k) {
        float fk = float(k);
        float a = fk * 2.399 + 0.6;
        vec2 dir = vec2(cos(a), sin(a));
        float freq = 0.55 * pow(1.7, fk);
        float ph = dot(dir, S.xz) * freq - tsec * sqrt(9.81 * freq) * 0.6 + fk * 1.7 + warp.x * (0.5 + 0.3 * fk) + warp.y;
        g += dir * (cos(ph) / (1.0 + fk * 0.6));
      }
      for (int k = 0; k < 2; ++k) {
        float sc = k == 0 ? 0.35 : 1.1;
        vec2 q = S.xz * sc + vec2(tsec * 0.13, -tsec * 0.09) * (1.0 + float(k));
        const float e = 0.15;
        float n0 = vnoise(q);
        g += vec2(vnoise(q + vec2(e, 0.0)) - n0, vnoise(q + vec2(0.0, e)) - n0) / e * (k == 0 ? 0.9 : 0.5);
      }
      // (Ripples tilted the reflection so far that near the eye it broke up into bright smears of the beach and the
      // hills, run sea_fix_a: their slope is held to 0.08 near, more freedom far off where a pixel covers more water.)
      vec2 slope = g * amp;
      float most = 0.08 + 0.1 * smoothstep(20.0, 200.0, ts);
      slope *= min(1.0, most / max(length(slope), 1e-5));
      // D1402 (issue 83, a player who is a game developer, 27 Nov 2026: the sea at dusk and at night mirrored the sun,
      // the moon and the mountains like "plastic wrap"; "multiply x4 the size of the ocean normal map", "reduce the
      // quality of reflection by distance"). Two things were missing. The longest of the waves above is 11 m, so out
      // past a few hundred metres nothing larger moved the reflection; and the fine waves are calmed with distance
      // (amp) to keep them from shimmering, which left the far sea a mirror: a pixel there spans many ripples, and
      // what it shows is their spread, not a flat sea.
      //  - A swell of three long waves, 18, 32 and 58 m (the largest wave above times 1.6 to 5), steeper with the wind,
      //    each kept only while the pixel's length on the water is under about a third of its wavelength.
      //  - What a pixel spans and no longer draws (the fine waves' share amp took away, and a swell too fine to draw)
      //    becomes the water's roughness: the reflection spread up and down the picture by twice that slope, as a
      //    rough sea draws the sun's and the moon's path, and blurs a mirrored shore. Near the eye nothing is spread.
      // NXR_SKY_DEFINES=OLD_SEA_SWELL: as before (no swell, no spread). SEA_ROUGH_SCALE scales the spread.
#ifndef SEA_ROUGH_SCALE
#define SEA_ROUGH_SCALE 1.0
#endif
      float sea_rough = 0.0;
      float pix = length(normalize(ViewRay(gl_FragCoord.xy + vec2(0.0, 1.0))) - normalize(ViewRay(gl_FragCoord.xy)));
#ifndef OLD_SEA_SWELL
      {
        // A pixel's length on the water along the view: its angle (pix) over the grazing angle.
        float foot = ts * pix / max(-rd.y, 0.002);
        float wind = ssr.y;
        float var = 0.0;
        vec2 sw = vec2(0.0);
        for (int k = 0; k < 3; ++k) {
          float fk = float(k);
          float a = fk * 2.03 + 2.6 + warp.y * 0.04;
          vec2 dir = vec2(cos(a), sin(a));
          float freq = 0.35 / pow(1.8, fk);
          float lambda = 6.2832 / freq;
          float s = (0.022 + 0.04 * wind) / (1.0 + 0.35 * fk);  // the wave's steepest slope
          float seen = 1.0 - smoothstep(0.15 * lambda, 0.45 * lambda, foot);
          float ph = dot(dir, S.xz) * freq - tsec * sqrt(9.81 * freq) * 0.6 + fk * 2.3 + warp.x * 0.35;
          sw += dir * (cos(ph) * s * seen);
          var += 0.5 * s * s * (1.0 - seen);
        }
        // The fine waves' slope (their sum's spread, about 0.7 of their amplitude) times the share amp took away.
        float fine = (0.05 + 0.14 * wind) * 0.7;
        var += fine * fine * (ts / (150.0 + ts));
        sea_rough = sqrt(var) * SEA_ROUGH_SCALE;
        slope += sw;
      }
#endif
      // The reflection's spread up the picture (uv), and a pixel's and a frame's place in it.
      vec2 streak = vec2(0.0, 2.0 * sea_rough / max(pix * view.y, 1e-3));
      float sj = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))) + fract(tsec * 22.9));
      vec3 N = normalize(vec3(-slope.x, 1.0, -slope.y));
      vec3 R = reflect(rd, N);
      R.y = max(R.y, 0.01);
      R = normalize(R);
      float cosv = clamp(dot(-rd, N), 0.0, 1.0);
      // D204: far off, how much is reflected from the sea's mean surface, flat (a pixel there covers many ripples;
      // they still turn the reflected ray above). Taken from the rippled facing alone, it stayed about half at a
      // grazing look to the horizon, and the other half was the game's own water, which with our sky's small cube in
      // it is a clipped pale cyan there (the user, 19 Nov 2026: "with SSR on the water, the horizon looks awful and
      // blindingly bright blue at the horizon line"; run sea_dbg7: the sky mirrored 166 167 182, the strength 0.47,
      // the game's own water 201 254 254).
      cosv = mix(cosv, clamp(-rd.y, 0.0, 1.0), smoothstep(120.0, 600.0, ts));
      sea_f = 0.02 + 0.98 * pow(1.0 - cosv, 5.0);
      dbg_f0 = sea_f;
      // The view's forward: from the world's offset from the eye to clip x, y and w (the inverse of inv0 to inv2).
      mat3 to_clip = inverse(transpose(mat3(inv0.xyz, inv1.xyz, inv2.xyz)));
      vec3 found = vec3(0.0);
      float got = 0.0;
      vec3 X = S + R * 0.05;
      float step_len = 0.4 + ts * 0.004;
      // D252: the planar reflection, in place of the march. A point along the rippled reflected ray, D from the water,
      // seen in the mirror is the eye's look through the water to its mirror image: S plus that ray with its height
      // turned down. Flat (R the plain reflection), that is the pixel itself; the ripples move it by their tilt.
      // (D: a nominal distance to what is reflected, longer far out where a pixel covers more water.)
      if ((fog_off & 256) != 0) {
        float D = 20.0 + 0.2 * ts;
        vec3 cm = to_clip * (S + vec3(R.x, -R.y, R.z) * D - eye_world.xyz);
        if (cm.z > 0.05) {
          vec2 uv = clamp((cm.xy / cm.z - to_ndc.zw) / to_ndc.xy, vec2(0.0), vec2(1.0));
          if (textureLod(planarDepthTex, uv * ssr.w, 0.0).r > 0.0) {
            found = sea_rough > 1e-4 ? SeaStreak(planarTex, uv * ssr.w, streak * ssr.w, sj, ssr.w)
                                     : textureLod(planarTex, uv * ssr.w, 0.0).rgb;
            got = 1.0;
          }
        }
      }
      for (int i = 0; i < 40 && (fog_off & 256) == 0; ++i) {
        X += R * step_len;
        vec3 c = to_clip * (X - eye_world.xyz);
        if (c.z <= 0.05) break;
        vec2 uv = (c.xy / c.z - to_ndc.zw) / to_ndc.xy;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) break;
        float dq = texelFetch(depthTex, ivec2(uv * view.xy), 0).r;
        float wq = dq > 1e-6 ? fog_b.x / dq : 1e9;
        if (c.z > wq && c.z - wq < max(1.0, step_len * 1.5) && wq > c.z * 0.85) {  // (not far nearer: the tower's near legs mirrored in the far sea, run glass_dbg)
          // Where between the last step and this one it went behind (halved five times): the place itself, not up to
          // a step past it (a step's error far out drew the shore as streaks).
          vec3 lo = X - R * step_len, hi = X;
          for (int b = 0; b < 5; ++b) {
            vec3 m = 0.5 * (lo + hi);
            vec3 cm = to_clip * (m - eye_world.xyz);
            vec2 um = (cm.xy / cm.z - to_ndc.zw) / to_ndc.xy;
            float dm = texelFetch(depthTex, ivec2(clamp(um, vec2(0.0), vec2(1.0)) * (view.xy - 1.0)), 0).r;
            if (dm > 1e-6 && cm.z > fog_b.x / dm) hi = m; else lo = m;
          }
          vec3 ch = to_clip * (hi - eye_world.xyz);
          uv = clamp((ch.xy / ch.z - to_ndc.zw) / to_ndc.xy, vec2(0.0), vec2(1.0));
          // D204: not the sea itself. At a grazing look the ray climbs a centimetre a metre and went behind the game's
          // own waves further out: the far water mirrored its own pale cyan at the horizon (run sea_dbg8: what was
          // added there 208 254 254, the crests a quarter of it). What it meets within a metre of the sea, or on the
          // sea's own draws, is passed and the march goes on.
          if (hi.y - sea < 1.0 || (masked && textureLod(seaMaskTex, uv * ssr.w, 0.0).r > 0.0)) {
            dbg_self = 1.0;
            step_len *= 1.13;
            continue;
          }
          vec2 edge = min(uv, 1.0 - uv);
          got = smoothstep(0.0, 0.08, min(edge.x, edge.y));
          found = sea_rough > 1e-4 ? SeaStreak(sceneTex, uv, streak, sj, 1.0) : textureLod(sceneTex, uv, 0.0).rgb;
          break;
        }
        step_len *= 1.13;
      }
      // The sky that way: as drawn in the view, that way or the nearest sky above it in the picture (the sky the
      // renderer draws, its clouds and its overcast); only where the view holds no sky there, its palette, greyed by
      // the clouds' cover. (The palette alone is a clear sky's: under an overcast the sea shone blue as if the game's
      // own sky were in it, the user, 17 Nov 2026: "isn't taking into account our sky".)
      vec3 sky_way = mix(horizon_color.rgb, zenith_color.rgb, sqrt(clamp(R.y, 0.0, 1.0)));
//@ext sky.fog_ps.18 begin
      sky_way = mix(sky_way, vec3(dot(sky_way, vec3(0.3, 0.55, 0.15))) * 0.9, smoothstep(0.2, 0.8, max(cloud.x, cloud_deck.x))) * view.z;  // (D297: the deck's)
//@ext end
      // D291: the sky that way from the sky-light cube (the sky as drawn, its clouds in it: an overcast's grey, a
      // storm's dark deck, the bright and blue patches of a broken sky), in place of the palette greyed by the cover;
      // and where the reflected way itself is out of the view, the cube's and not the picture's sky nearest it (the
      // view's top edge, seen looking down at the sea, is the sky at the horizon whatever way the sea reflects).
      // NXR_SKY_DEFINES=OLD_SKY_CUBE: as before.
#ifndef SKY_CUBE_LOD
#define SKY_CUBE_LOD 1.0
#endif
      bool cube_way = false;
#ifndef OLD_SKY_CUBE
      if (sky_cube.z > 0.5) {
        cube_way = true;
        sky_way = textureLod(skyCubeTex, R, SKY_CUBE_LOD + clamp(sea_rough * 12.0, 0.0, 1.0)).rgb;  // D1402 (at most a mip: more took the horizon's glow away)
      }
#endif
      vec3 cd = to_clip * R;
      if (cd.z > 1e-4 && (!cube_way || all(lessThanEqual(abs((cd.xy / cd.z - to_ndc.zw) / to_ndc.xy - 0.5), vec2(0.5))))) {
        vec2 uv = (cd.xy / cd.z - to_ndc.zw) / to_ndc.xy;
        vec3 cu = to_clip * normalize(R + vec3(0.0, 0.25, 0.0));
        vec2 up = cu.z > 1e-4 ? (cu.xy / cu.z - to_ndc.zw) / to_ndc.xy - uv : vec2(0.0, -1.0);
        up = length(up) > 1e-5 ? normalize(up) : vec2(0.0, -1.0);
        vec2 q = clamp(uv, vec2(0.0), vec2(1.0));
        for (int k = 0; k < 24; ++k) {
          // (Above the horizon only: the far sea past the game's draw distance holds no depth either, and taken for
          // the sky it mirrored its own pale far water at the horizon, the user, 18 Nov 2026: "Water near the horizon
          // is really pale blue during the day".)
          if (texelFetch(depthTex, ivec2(q * (view.xy - 1.0)), 0).r <= 1e-6 && normalize(ViewRay(q * view.xy)).y > 0.002) {
            sky_way = textureLod(sceneTex, q, 0.0).rgb;
#ifndef OLD_SEA_SWELL
            // D1402: the spread's taps on the sky only. One that falls below the horizon or on the world would bring
            // the dark sea or a hill into the sky's reflection (a rough sea mirrors no further down than the horizon),
            // and the far sea went darker than the sky above it: a hard line at the horizon. Such a tap takes the
            // mirrored point's own sky.
            if (sea_rough > 1e-4) {
              vec3 sum = vec3(0.0);
              float wsum = 0.0;
              for (int i = 0; i < 5; ++i) {
                float t = (float(i) + sj) * 0.4 - 1.0;
                float w = exp(-2.5 * t * t);
                vec2 p = clamp(q + streak * t, vec2(0.0), vec2(1.0));
                bool sky = texelFetch(depthTex, ivec2(p * (view.xy - 1.0)), 0).r <= 1e-6 && normalize(ViewRay(p * view.xy)).y > 0.002;
                sum += (sky ? textureLod(sceneTex, p, 0.0).rgb : sky_way) * w;
                wsum += w;
              }
              sky_way = sum / wsum;
            }
#endif
            dbg_src = 1.0;
            break;
          }
          q += up * 0.025;
          if (any(lessThan(q, vec2(0.0))) || any(greaterThan(q, vec2(1.0)))) break;
        }
      }
      sea_refl = mix(sky_way, found, got);
      dbg_sky = sky_way;
      dbg_got = got;
      dbg_own = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
      sea_f *= ssr.x;
      // Not over the foam the sea's own shader draws where it washes up on the shore (the user, 17 Nov 2026: "New
      // water reflections are now hiding the shoreline wash animations"): in the shallows (under 0.6 m of water, from
      // the world's depth without the sea), and where the water's colour is near white.
      {
        float fz = texelFetch(seaFloorTex, ivec2(gl_FragCoord.xy), 0).r;
        if (fz > 1e-6) {
          float under = (fog_b.x / fz * rl - ts) * -rd.y;  // the water's depth straight down
          sea_f *= smoothstep(0.1, 0.6, under);  // (to 1.2 m a sandbar out at sea showed as a dark ring: run shore_on5)
        } else if (terr.z > 0.5) {
          // D252: without the world's depth under the sea (it is copied for the night's pass only), the terrain's
          // heightmap gives the water's depth there (the user, 25 Nov 2026: "Make sure we're rendering the shoreline
          // wash effects from the game": by day the reflection lay over the wash round the beach's obstacles).
          sea_f *= smoothstep(0.1, 0.6, S.y - TerrainHeight(S.xz));
        }
        vec3 own = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
        float most = max(max(own.r, own.g), own.b), least = min(min(own.r, own.g), own.b);
        float foam = smoothstep(0.7, 0.88, least / max(most, 1e-4)) * smoothstep(0.25, 0.45, most);
        // D204: near only (the far water's pale cyan was taken for foam and halved the reflection at the horizon; far
        // shores are left to the shallows above).
        foam *= 1.0 - smoothstep(120.0, 600.0, ts);
        sea_f *= 1.0 - 0.9 * foam;
        // The foam and the crests the game draws on its waves out at sea kept through the reflection (the user, 18
        // Nov 2026: "the SSR hides the seafoam animation that's on the original water waves"): what of the water is
        // brighter than the water round it (four places 6 pixels off, of a 1440 view) is added back over it.
        float o = 6.0 * view.y / 1440.0;
        vec2 at0 = gl_FragCoord.xy, last_px = view.xy - 1.0;
        // D204: a place above the horizon is sky, not water round it (its darker sky made the horizon's row of water
        // "brighter than round it"): the pixel's own colour stands in for it.
        vec3 round_it = vec3(0.0);
        for (int k = 0; k < 4; ++k) {
          vec2 d = k == 0 ? vec2(o, 0.0) : k == 1 ? vec2(-o, 0.0) : k == 2 ? vec2(0.0, o) : vec2(0.0, -o);
          vec2 p = clamp(at0 + d, vec2(0.0), last_px);
          round_it += normalize(ViewRay(p)).y < -1e-4 ? texelFetch(sceneTex, ivec2(p), 0).rgb : own;
        }
        round_it *= 0.25;
        sea_refl += max(own - round_it, vec3(0.0)) * 1.3;
        dbg_add = max(own - round_it, vec3(0.0)) * 1.3;
      }
      // Not over what see-through was drawn over the sea after it (a flag, smoke, spray: the user, 17 Nov 2026: "Flags
      // also now have a water shader on them"): where the picture is no longer what the sea left.
      if (mod(ssr.z, 10.0) > 1.5) {
        vec3 now = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
        vec3 then = texelFetch(seaAfterTex, ivec2(gl_FragCoord.xy), 0).rgb;
        float differs = length(now - then) / (0.03 + max(max(then.r, then.g), then.b));
        float kept = 1.0 - smoothstep(0.03, 0.12, differs);
        // NXR_SEA_DEBUG=1: where it is left out (something drawn over the sea after it) in red.
        if (ssr.z > 9.5 && kept < 0.5) { sea_refl = vec3(1.0, 0.0, 0.0) / max(view.z, 1e-3); sea_f = 1.0; kept = 1.0; }
        sea_f *= kept;
      }
    }
  }
  float t_fog = exp(-tau), t_low = exp(-tau_low), t_rain = exp(-tau_rain);
  // The low layer nearest, the haze behind it, the far rain behind both.
  vec3 light = low * (1.0 - t_low) + t_low * (max(haze * (1.0 - t_fog) - haze_shade, vec3(0.0)) + t_fog * rain_far * (1.0 - t_rain));
  float shows = t_low * t_fog * t_rain;
  // D302: the snow in the air, nearest of all but the ground fog: the snowfall's own veil (flakes too small or far to be
  // drawn, the eye's snowfall all along the ray up to the cloud base, at most 4 km: a sight of about 3 / SNOW_FALL_EXT
  // m in the heaviest snow), and in a strong wind the blowing snow (a blizzard: the user's "blizzards"), lifted off the
  // ground where snow lies or falls: from a wind of 9 m/s, thick by 17 (gusts in it, D299's at the eye), a layer some
  // SNOW_BLOW_H m deep over the ground under the eye, in streamers of tens of metres carried along by the wind (D299's
  // gusts' noise) and thickening and thinning with the gusts. Its light: the haze's, paler (snow scatters all colours
  // alike) and brighter, with a forward glow toward the sun.
#ifndef SNOW_FALL_EXT
#define SNOW_FALL_EXT 0.0025
#endif
#ifndef SNOW_BLOW_EXT
#define SNOW_BLOW_EXT 0.03
#endif
#ifndef SNOW_BLOW_H
#define SNOW_BLOW_H 8.0
#endif
#ifndef OLD_SNOW
  if (snow.z > 0.5 && (fog_off & 32) == 0 && (snow_now > 0.0 || snow_b.z > 0.5)) {
    float tau_s = 0.0;
    if (snow_now > 0.0) {
      float base_s = cloud.z * max(misc.z, 1e-3);
      float reach = min(L, 4000.0);
      if (rd.y > 1e-4) reach = min(reach, max(base_s - eye_h, 0.0) / rd.y);
      tau_s += SNOW_FALL_EXT * snow_now * max(reach - 2.0, 0.0);
    }
    float lying = snow.y >= 0.0 ? clamp(snow.y, 0.0, 1.0) : (rain_map_on ? SnowMapAt(eye_world.xz) : 0.0);
    float gust_ms = max(wind_b.z, 0.0);
#ifndef OLD_WIND_FIELD
    if (wind_b.w > 0.0) gust_ms *= length(WindLocal(eye_world.xyz).xy);
#endif
    float blow = smoothstep(9.0, 17.0, gust_ms) * max(lying, snow_now);
    // D503: gives way to the original's measured wind fog (wind_fog.y): the original draws no blowing-snow layer of
    // its own, only that (captures 297513, 364390).
    if (wind_fog.y > 0.5) blow = 0.0;
    if (blow > 0.001) {
      // (Over the ground under each of six places along the first 150 m (the sea's where it is higher); past them
      // over the sea's level. With the ground under the eye for all of it, from a ridge the whole sea below was in
      // the layer's thickest part, run d295_b_iwo.)
      float sea_y = fog_b.z > 0.5 ? sea : eye_world.y - 2.0;
      float near_end = min(L, 150.0);
      vec2 way = wind_b.xy;
      for (int k = 0; k < 6; ++k) {
        float t0 = near_end * float(k) / 6.0, t1 = near_end * float(k + 1) / 6.0;
        float tm = mix(t0, t1, dither);
        vec3 X = eye_world.xyz + rd * tm;
        float floor_y = terr.z > 0.5 ? max(sea_y, TerrainHeightGather(X.xz)) : sea_y;
        vec2 q = vec2(dot(X.xz, way), dot(X.xz, vec2(-way.y, way.x)));
        float streamer = 0.35 + 1.3 * WindNoise(vec2(q.x / 45.0 - wind_c.y, q.y / 14.0 + 29.0));
        tau_s += SNOW_BLOW_EXT * blow * streamer * exp(-max(X.y - floor_y, 0.0) / SNOW_BLOW_H) * (t1 - t0);
      }
      if (L > near_end)
        tau_s += SNOW_BLOW_EXT * blow * haze_depth(1.0, SNOW_BLOW_H, eye_world.y - sea_y + rd.y * near_end, rd.y, L - near_end);
    }
    if (tau_s > 0.0) {
      float t_s = exp(-tau_s);
      vec3 snow_air = mix(haze, vec3(dot(haze, vec3(0.2126, 0.7152, 0.0722))), 0.6) * vec3(0.99, 1.02, 1.07) +
                      sun_color.rgb * sun_dir.w * (1.0 - night_amount) * clamp(world_light.x, 0.0, 1.0) * 0.35 *
                          pow(max(sun_cos, 0.0), 4.0);
      light = snow_air * (1.0 - t_s) + t_s * light;
      shows *= t_s;
    }
  }
#endif
  {  // D231: the surface fog; D267: in front of the rest (it lies within 150 m of the eye, the haze and rain beyond it)
    // (Its light: the haze's, a little of the sun's own toward the sun by day.)
    // (D290: the sun's part as much as the clouds let through where it lies, from the air's volume: 60 m along the
    // view at the most, the fog's middle distance. 1 without the volume.)
    float fog_sun = surf_through < 1.0 && night_amount < 0.5 ? FroxelSun(min(L / rl, 60.0)) : 1.0;
    vec3 own = (low + sun_color.rgb * sun_dir.w * (1.0 - night_amount) * 0.3 * fog_sun) * surf_lit +
               sun_color.rgb * sun_dir.w * (1.0 - night_amount) * 0.06 * fog_sun * (1.0 - surf_through) *
                                    pow(max(sun_cos, 0.0), 6.0);
//@ext sky.fog_ps.19
    light = own + surf_through * light;
    shows *= surf_through;
  }
  // D192: the bolt (Sky::FillBolt lays its pieces out in the view's pixels): a white-hot core in a blue glow (Beachhead's
  // bolt shader), hidden where the view's depth is nearer, seen through the haze between.
  vec3 bolt_light = vec3(0.0);
  if (FV_BOLT && bolt.x > 0.5 && all(greaterThanEqual(gl_FragCoord.xy, bolt_box.xy)) && all(lessThanEqual(gl_FragCoord.xy, bolt_box.zw))) {
    float scene_w = nothing ? 1e9 : fog_b.x / depth;
    float core = 0.0, glow = 0.0, at_w = 0.0;
    int bn = int(bolt.x + 0.5);
    for (int i = 0; i < bn; ++i) {
      vec4 bs = bolt_seg[2 * i], bm = bolt_seg[2 * i + 1];
      vec2 ab = bs.zw - bs.xy, ap = gl_FragCoord.xy - bs.xy;
      float bt = clamp(dot(ap, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
      float bw = mix(bm.x, bm.y, bt);
      if (bw > scene_w) continue;
      float bd = length(ap - ab * bt);
      float hw = bm.z * bolt.z / bw;
      // At least about a pixel and a half wide, dimmer for it (far off a bolt is thinner than a pixel).
      float hc = max(hw, 0.75);
      float c = (1.0 - smoothstep(hc * 0.35, hc, bd)) * bm.w * max(hw / hc, 0.4);
      float hg = max(hw * 2.6, 2.0);
      float g = exp(-bd * bd / (hg * hg)) * 0.3 * bm.w;
      if (c + g > core + glow) at_w = bw;
      core = max(core, c);
      glow = max(glow, g);
    }
    if (core + glow > 0.0) {
      float tb = fog_a.x > 0.0 ? exp(-haze_depth(fog_a.x, fog_a.y, eye_h, rd.y, at_w * rl)) : 1.0;
//@ext sky.fog_ps.20 begin
      vec3 tint = vec3(0.62, 0.68, 1.0);
      bolt_light = (mix(tint, vec3(1.0), smoothstep(0.35, 0.9, core)) * core * 6.0 + tint * glow * 1.5) * bolt.y * tb * t_low;
//@ext end
    }
  }
  // D204 (native_x_renderer_sky_debug): 7 the sky the sea mirrors, 8 its strength (red: the sky's palette, green: the
  // picture's sky; blue: what the march found), 9 the water's own colour under the reflection, 10 the reflection as
  // added (sea_refl * sea_f * shows), 11 the crests added back, 12 the strength: red by Fresnel alone, green as
  // drawn (after the foam and what was drawn over the sea), blue where the march passed the sea itself.
  if (debug >= 7 && debug <= 12) {
    vec3 c = debug == 7 ? dbg_sky : debug == 8 ? vec3(sea_f * (1.0 - dbg_src), sea_f * dbg_src, dbg_got)
           : debug == 9 ? dbg_own : debug == 10 ? sea_refl * sea_f * shows : debug == 11 ? dbg_add
           : vec3(dbg_f0, sea_f, dbg_self);
    out_color = vec4(c, 0.0);
    if (sky_cube.w > 0.5 && gl_FragCoord.x < 16.0 && gl_FragCoord.y < 16.0)  // (D291's A/B mark, as at the end)
      out_color = vec4(sky_cube.z > 0.5 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), 0.0);
    return;
  }
  // D214: the clouds' shadows on the ground (the user, 19 Nov 2026: "Can we get clouds to cast shadows onto the map
  // from the direction of the sun?"): from the point seen toward the sun, the clouds' own density (their shared code,
  // the cheap kind) at a quarter and three quarters of the layer's depth; what light gets through takes the direct
  // sun's share off what shows of the scene (three quarters at the most: the sky's light stays). By day, the sun over
  // 3 degrees; nothing for the sky.
  float cloud_shade = 1.0;
  if (!nothing && layers.z > 0.5 && sun_dir.w > 0.0 && sun_color.w < 0.5) {
    vec3 ls = normalize(sun_dir.xyz);
    if (ls.y > 0.05) {
      float ws = max(misc.z, 1e-3);
      vec3 q = (eye.xyz + rd * L) / ws;
      // D278: from the clouds' shadow map (D275) where it reaches (16 km of the layer round the eye: 4.8 km of the
      // world at the usual scale): all the cloud along the light's way over this place, as the clouds themselves are
      // shaded by it, in one read; beyond it, the two samples as before. NXR_SKY_DEFINES=OLD_GROUND_SHADE: those only.
      float in_map = 0.0, through_map = 1.0;
#ifndef OLD_GROUND_SHADE
      if (shadow_map.w > 0.5) {
        vec3 l2 = normalize(vec3(ls.x, max(ls.y, 0.12), ls.z));
        float thr = CloudShadowThrough(q, l2, in_map);  // (D289: soft at its edges)
        if (in_map > 0.0) through_map = thr;
      }
#endif
      float od = 0.0;
      if (in_map < 1.0) {
        for (int k = 0; k < 2; k++) {
          float h = cloud.z + cloud.w * (k == 0 ? 0.25 : 0.75);
          float t = (h - q.y) / ls.y;
          if (t > 0.0) od += cloud_density(q + ls * t, q + ls * t, true);
        }
#ifndef OLD_CLOUD_TYPES
        if (cloud_deck.x > 0.0) {  // (D297: and the deck's middle, which those two pass over)
          float t = (cloud_deck.y + 0.5 * cloud_deck.z - q.y) / ls.y;
          if (t > 0.0) od += cloud_density(q + ls * t, q + ls * t, true);
        }
#endif
      }
      // (D215: darker, the user: "Let's make cloud shadow darker than that please", "Darker still", then "That's a
      // little too dark": 6.0 and 0.91, between 4.5 and 0.88 (the ground 21% darker) and 7.5 and 0.93 (34%);
      // D214's 2.2 and 0.75 (9%). Then "A bit darker": 6.75 and 0.92, about 31%. D221: "cloud shadows are still
      // too dark", 19 Nov 2026, seen from over the clouds: 5.0 and 0.89, about 24%. D235: "Cloud shadows are also far
      // too dark, and should be about 50% light than they currently are", 24 Nov 2026: the share taken halved, 0.445,
      // about 12%, the shadows' shapes and edges the same.)
      float through = mix(exp(-od * 5.0), through_map, in_map);
      // Under the weather's overcast there is little direct sun left to take (the sun's light 75% down at full
      // weather, Fill): the shadows' most falls to 15% of it as the weather here closes in (D217: under a 100% storm
      // the tank and the ground were left nearly black, runs vwet1 and vwet2).
      float direct = 1.0 - 0.85 * smoothstep(0.3, 0.9, layers.w);
      // D295: and as the clouds round the eye leave the world's direct sun (world_light.x, Sky::ProbeWorldLight: the
      // game's own sun is that much weaker under a heavy cover): the less of it, the less a shadow takes. The darker of
      // the two, never both. Broken cloud leaves it whole: the user's strength (D235).
      direct = min(direct, world_light.x);
      cloud_shade = mix(1.0, through, 0.445 * direct * smoothstep(0.05, 0.12, ls.y));
#ifdef SHADE_VIEW
      // D289 (NXR_SKY_DEFINES=SHADE_VIEW, a developer's, for comparing shadow edges): what the clouds let through
      // of the direct sun, in grey, in place of the scene.
      out_color = vec4(vec3(through), 0.0);
      return;
#endif
    }
  }
  // D278: the shafts (the user, 30 Nov 2026: "Let's do the shafts and ground shadows next"; three-geospatial has them
  // from its shadow length): how much of the air along the view ray, under the clouds and within 6 km, stands in the
  // sun: twelve places along it, each looked up in the clouds' shadow map, weighed by the air's thickness there (a
  // scale height of 900 m). The sky already holds that air's light as if all of it were lit; the share in shade is
  // taken off (more toward the sun, where the air is brightest; none for a short ray): the lit gaps stand as beams
  // between darker air. OFF unless NXR_SKY_DEFINES=CLOUD_SHAFTS: as it stands it draws no beams, only an even
  // dimming of the sky toward the sun under broken cloud (a fifth at most; runs cl_u_new, cl_w_new): the shade
  // averaged along 6 km of a ray has no stripes left in it except along the sun's own rays. Kept for whoever takes it
  // further (fewer, nearer samples; or the sun rays' screen-space smear, D279, fed with this map).
  float shaft = 1.0;
#ifdef CLOUD_SHAFTS
  if (layers.z > 0.5 && sun_dir.w > 0.0 && sun_color.w < 0.5 && shadow_map.w > 0.5) {
    vec3 sl = normalize(sun_dir.xyz);
    if (sl.y > 0.05) {
      float ws = max(misc.z, 1e-3);
      vec3 l2 = normalize(vec3(sl.x, max(sl.y, 0.12), sl.z));
      float top_h = cloud.z + cloud.w + 400.0;
      float far = min(nothing ? 6000.0 : L, 6000.0);
      if (rd.y > 1e-3) far = min(far, max(cloud.z * ws - eye.y, 0.0) / rd.y);  // (to the clouds' foot, no further)
      if (far > 30.0) {
        float lit = 0.0, all = 0.0, jit = ign(gl_FragCoord.xy);
        for (int i = 0; i < 12; ++i) {
          vec3 q = (eye.xyz + rd * (far * (float(i) + jit) / 12.0)) / ws;
          float wgt = exp(-max(q.y * ws, 0.0) / 900.0);
          float inm;
          float thr = CloudShadowThrough(q, l2, inm);  // (D289)
          thr = inm > 0.0 ? mix(1.0, thr, inm) : 1.0;
          lit += thr * wgt, all += wgt;
        }
        float in_sun = lit / max(all, 1e-4);
        float toward = 0.35 + 0.65 * pow(max(dot(rd, sl), 0.0), 3.0);
        shaft = 1.0 - (1.0 - in_sun) * smoothstep(0.0, 1500.0, far) * toward * 0.55 * smoothstep(0.05, 0.12, sl.y) *
                          (1.0 - 0.85 * smoothstep(0.3, 0.9, layers.w));
      }
    }
  }
#endif
  float keep = shows * wet * (1.0 + (0.45 + 0.35 * smoothstep(0.75, 1.0, rain_now)) * streaks) * (1.0 - sea_f);
  // D221: the clouds laid over the ground before this pass (CloudsOver) are not in their own shadow (from over the
  // clouds the shadows showed on the clouds' tops, the user's picture of 19 Nov 2026): what they added (as that pass
  // works it out) is given back the share the shadow took, so only the ground through them is darkened.
  vec3 cloud_back = vec3(0.0);
  if (layers.z > 1.5 && cloud_shade < 1.0) {
    vec2 uv = gl_FragCoord.xy / view.xy;
    vec4 oc = textureLod(overCloudTex, uv, 0.0), ow = textureLod(overWhereTex, uv, 0.0);
    if (1.0 - oc.a >= 0.004 && ow.z >= 1e-3) {
      float km = seen * 1e-3;
      float mean = ow.x / ow.z, half_km = ow.y / ow.z, first = ow.w / ow.z;
      float before = km <= first ? 0.0 : smoothstep(max(mean - half_km, first), mean + half_km, km);
      cloud_back = oc.rgb * before * view.z * keep * (1.0 - cloud_shade);
    }
  }
  // (D222, upstream's: the buildings' rooms lifted at night, with this pass.)
//@ext sky.fog_ps.21
  // D295: the sea in the clouds' shadow (world_light.y). The shade was taken off what shows of the scene, and the sea's
  // own colour is only 1 - sea_f of it (keep): the sky it mirrors (sea_f, most of the sea seen from any height: half
  // and more 500 m out from 85 m up) was added after, unshaded, so a cloud's shadow on the sea was a few hundredths of
  // its brightness and could not be seen. The mirrored sky takes SEA_SHADE of the shade too: under a cloud the sea is
  // lit by less of the sky's light round the sun, and its glints and the sky's glare on its ripples go with the sun.
#ifndef SEA_SHADE
#define SEA_SHADE 0.6
#endif
  float sea_shade = world_light.y > 0.5 ? mix(1.0, cloud_shade, SEA_SHADE) : 1.0;
//@ext sky.fog_ps.24 begin
  out_color = vec4((light + rain_light + bolt_light) * view.z + sea_refl * sea_f * shows * sea_shade + cloud_back,
                   keep * cloud_shade);
//@ext end
  // D302: the lying snow in place of the scene there, by how much of it is covered (behind the same fog, rain and
  // cloud shade as the scene).
  if (FV_SNOW_READ) {  // (D637: the two below at once, as the snow's pass laid them)
    if (snow_c > 0.0 || surf_w > 0.0) {
      out_color.rgb += snow_mix * out_color.a;
      out_color.a *= (1.0 - snow_c) * (1.0 - surf_w);
    }
  } else
  if (snow_c > 0.0) {
    out_color.rgb += snow_rgb * snow_c * out_color.a;
    out_color.a *= 1.0 - snow_c;
  }
  // D447, D448: the white grass's own colour, adjusted, in place of the scene's there: behind the lying snow (in
  // front of it the adjusted ground hid the snow wherever it was taken for lime, run sg1_17_08_on).
  if (!FV_SNOW_READ && surf_w > 0.0) {
    out_color.rgb += surf_rgb * surf_w * out_color.a;
    out_color.a *= 1.0 - surf_w;
  }
  // D315: the wet look per colour channel. What is drawn keeps out_color.a of the scene, one number for all three
  // channels, wet (the brightness's darkening) among its factors; each channel's own darkening is wet + wet_tint, so
  // the difference is added here: the scene times what was kept over wet, times wet_tint.
#ifdef WET_ALBEDO_VIEW
  // (A developer's: the reflectance found for wet ground in bands: blue under 0.1, cyan to 0.2, green to 0.35, yellow
  // to 0.6, red to 1, magenta over; the rest as it is.)
  if (wet_e >= 0.0) {
    vec3 band = wet_e < 0.1 ? vec3(0, 0, 1) : wet_e < 0.2 ? vec3(0, 1, 1) : wet_e < 0.35 ? vec3(0, 1, 0)
              : wet_e < 0.6 ? vec3(1, 1, 0) : wet_e < 1.0 ? vec3(1, 0, 0) : vec3(1, 0, 1);
    out_color = vec4(band * 0.5, 0.0);
    return;
  }
#endif
#if !defined(OLD_WET_GLOSS) && defined(WET_PUDDLE_VIEW)
  // (A developer's: where the puddles are: blue the water, red the damp round it, green how open to the rain, dimmed
  // where the slope's facing is past 6%; the rest as it is.)
  if (puddle_view.x >= 0.0) {
    float tilt = sqrt(max(1.0 - puddle_view.w * puddle_view.w, 0.0)) / max(puddle_view.w, 1e-3);
    out_color = vec4(vec3(puddle_view.y, puddle_view.z, puddle_view.x) * (tilt > 0.06 ? 0.3 : 0.7), 0.0);
    return;
  }
#endif
#ifndef OLD_WET_GLOSS
  // D433: the wet ground's gloss, behind the same fog, rain and snow as the scene: the coat's share of the sky taken
  // off the ground's own light (what the film reflects it does not let through), the sky it reflects and the glints
  // (in the clouds' shade) added.
  if (gloss.a > 0.0 || any(greaterThan(gloss_lit, vec3(0.0))) || any(greaterThan(gloss.rgb, vec3(0.0)))) {  // (D435: the rings add light alone)
    float bare = 1.0 - snow_c;
    out_color.a *= 1.0 - gloss.a * bare;
    out_color.rgb += (gloss.rgb + gloss_lit * cloud_shade) * shows * bare;
  }
#endif
  if (any(notEqual(wet_tint, vec3(0.0)))) {
    vec3 here = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
    if (!any(isnan(here)) && !any(isinf(here))) out_color.rgb += here * wet_tint * (out_color.a / max(wet, 1e-3));
  }
  // D301: the fog's glow (the upgrade list's ninth step, "fog glow"; the user's weather model: derived from the fog in
  // the view, with an override). Of the light the fog takes off what lies behind it (1 - shows: the distance fog, the
  // storm's mist, the far rain and the ground fog, as this pass has just summed them), the share glow.x scattered
  // forward comes back spread round where it came from: the scene before the fog in the pyramid of blurs (Sky::DrawGlow),
  // read at a level that widens with the optical depth (a thin mist a tight halo, a thick fog a wide one: the
  // atmospheric point spread function of Narasimhan and Nayar 2003 widens so). Only what of it is brighter than the
  // fog's own light here (light: what the fog laid from the sky and the sun, which is already that scattered light
  // from all round) is added, in its own colour: a lamp's halo, the sun's or the moon's wide glow through mist, a
  // bright sky's light over a dark ridge's edge; a fog over an even scene stays as it was. (Taking the spread light in
  // place of a share of the fog's own, first tried, pulled the whole fogged view toward the scene before the fog:
  // 17:10 with fog 40 went darker and bluer by 5 to 10 of 255, run d293_c_sun_fog40.) Clear air (no fog, mist or
  // rain: shows 1, and the passes not drawn, glow.x 0) is untouched. NXR_SKY_DEFINES=OLD_FOG_GLOW: none.
#ifndef GLOW_SPREAD
#define GLOW_SPREAD 1.6
#endif
#ifndef OLD_FOG_GLOW
  if (glow.x > 0.0 && shows < 0.9999) {
    float tau_g = -log(max(shows, 1e-4));
    float lod = clamp(GLOW_SPREAD * log2(1.0 + tau_g), 0.0, glow.w);
    vec3 spread = textureLod(glowTex, clamp(gl_FragCoord.xy / view.xy, vec2(0.0), vec2(1.0)), lod).rgb;
    if (any(isnan(spread)) || any(isinf(spread))) spread = vec3(0.0);
    vec3 came = (1.0 - shows) * max(spread, vec3(0.0));
    float came_l = dot(came, vec3(0.2126, 0.7152, 0.0722)), fog_l = dot(light * view.z, vec3(0.2126, 0.7152, 0.0722));
    vec3 add = min(glow.x, 1.0) * came * max(1.0 - fog_l / max(came_l, 1e-6), 0.0);
    out_color.rgb += add;
#ifdef GLOW_VIEW
    // (A developer's: the glow alone, x4, in place of the picture.)
    out_color = vec4(4.0 * add, 0.0);
    return;
#endif
  }
#endif
//@ext sky.fog_ps.22
  // D238: the horizon's haze, always (the user, 24 Nov 2026: "We really need to make our horizon blend neatly like the
  // SDK renderer does, but for all times of day"). With the fog setting at 0 nothing hazed the far sea, and the game's
  // pale far water met our sky in a hard line at the horizon. What is far takes the sky's own colour just over the
  // horizon in its direction (its haze and the sun's or the moon's glow, as the sky pass draws it there, without the sun's disc), at
  // any hour and weather; below the horizon where nothing was drawn (past the sea's own draws) it is the sea's plane
  // distance, so the drawn sea and what is past it end in the same colour.
  // Past the sea's draws (they end a few kilometres out) the sea goes on: in that band under the horizon, the colour
  // of the farthest sea drawn below it on the screen (found by steps toward where the view looks lower), so the sea
  // runs on to the horizon as the original skybox's painted sea did, not the sky's haze standing up from its edge.
  // The haze is on the world too, not on the sky alone (the user, 24 Nov 2026: "the distant fog only fills the
  // skybox, it does not actually fill the level's world"): all that is drawn, by its distance (from 400 m: a tenth by
  // 1 km, a quarter by 2, half by 5, most by 15) and thinner up high (a scale height of 1200 m: peaks and what is seen
  // from a plane up there keep more of their colour).
  vec2 lower = -vec2(dFdx(rd.y), dFdy(rd.y));
  // D296: the air in the world (the user, 3 Dec 2026, from a height over the carrier: "it doesn't look like any of the
  // fog volume or haze is actually in the world? It looks like it's beyond the horizon (sky box), not in the map
  // world"; of the shafts: "They're in the skybox, not in the world"). In place of the haze above, the air's own light
  // laid over the world by each pixel's distance from the air's volume (kFroxelCS, air_a.x): from the eye out, the
  // molecules' blue and the haze's pale, the air's colour the sky's own at the horizon that way, its sun's part gone
  // where a cloud shades the air; past the volume's reach the same air in closed form (its colour as the clouds overhead
  // leave the sun, air_b), so nothing marks the reach. The sea's last two degrees still fade into the sky's colour
  // (D242). NXR_SKY_DEFINES=OLD_AIR_WORLD (or OLD_FROXEL): the haze above, as before.
  bool air_world = air_a.x > 0.5 && frox.x > 0.5;
#ifndef AIR_BAND
#define AIR_BAND 0.9
#endif
  vec4 air = vec4(0.0, 0.0, 0.0, 1.0);
  vec3 air_far = vec3(0.0);
  if (eye_h > 0.0 && (!nothing || rd.y < -1e-5) && (fog_off & 128) == 0) {
    float h = air_world ? 0.0 : 1.0 - exp(-haze_depth(1.0 / 6000.0, 1200.0, eye_h, rd.y, max(L - 400.0, 0.0)));
    if (air_world) {
      vec4 col = textureLod(airColTex, gl_FragCoord.xy / view.xy, 0.0);
      air_far = any(isnan(col.rgb)) || any(isinf(col.rgb)) ? fog_color.rgb : max(col.rgb, vec3(0.0));
      float w = L / rl;
      air = AirAt(min(w, frox.y));
      if (w > frox.y) {
        vec3 tf = exp(-AirDepth(eye_h, rd.y, frox.y * rl, L));
        air.rgb += air.a * air_far * (1.0 - tf);
        air.a *= dot(tf, vec3(0.2126, 0.7152, 0.0722));
      }
    }
    // (The sky as the sky pass draws it just over the horizon that way: its haze, the sun's glow and the moon's.)
    vec3 flat_rd = normalize(vec3(rd.x, 0.0, rd.z) + vec3(1e-5, 0.0, 0.0));
    float sc = max(dot(flat_rd, normalize(sun_dir.xyz)), 0.0), mc = max(dot(flat_rd, normalize(moon_dir.xyz)), 0.0);
    vec3 at_horizon = low_haze() + sun_color.rgb * sun_dir.w * 0.18 * pow(sc, 8.0) +
                      moon_color.rgb * (0.10 * pow(mc, 400.0) + 0.035 * pow(mc, 24.0)) * sun_color.w;
    // D290: what of it the clouds' shade along the way takes off (the air's volume's green, as a share of what this
    // haze gathers; none without it).
    vec3 horizon_sun = frox_shade.y > 0.0 ? SunInHaze(low_haze(), sun_color.rgb * sun_dir.w * 0.18 * pow(sc, 8.0), sun_cos) * view.z
                                          : vec3(0.0);
    // The sea's last degree under the horizon fades into that sky, however far it is (as a skybox's painted haze:
    // from the deck the sea's own drawn edge a kilometre or two out met the sky in a line, run hz3_on_1050). Only the
    // sea (what lies on its plane, or nothing past its draws): islands and ships there keep their own colours.
    // D242: the sea by its height, within 1 m of the level's water (its waves; 3 m faded a carrier's waterline, run
    // hzi_sun), over its last two degrees (one was a few pixels of a fade): by the distance to the sea's plane (97%
    // of it), a low eye's sea failed and stayed a bright band under a duller sky (the user, 24 Nov 2026: "get rid of the grey band on the sky box at the horizon, so the
    // water and the sky blend better at that point"; run rel2_false, Iwo Jima's beach).
    // D246: only the far sea (from 300 m, whole by 700 m): near the water's level at eye height that band reaches tens
    // of metres out, and the rocks, beaches and obstacles at the waterline took the sky's colour over them (the user,
    // 24 Nov 2026, with screenshots: "water just now has this weird translucent layer over objects and terrain at
    // eye-level").
    float force = 0.0;  // (D296: the same fade, after the air)
    if (nothing || (rd.y < -1e-5 && abs(eye_h + rd.y * L) < 1.0))
      force = (1.0 - smoothstep(0.0, 0.035, -rd.y)) * (nothing ? 1.0 : smoothstep(300.0, 700.0, L));
    if (!air_world) h = max(h, force);
    // D296: the sky as drawn just over the horizon in this column of the view (the scene before this pass, its clouds
    // and all), found by steps up the view to the first pixel of sky over the horizon: what the sea's last degrees fade
    // into. (Into the air's own colour there, the clear sky's at the horizon, the sea's far edge stood as a bright
    // band under a cloud-covered horizon toward a low sun, run d289_e_scat40_1710.) Without one in reach (an island or
    // the view's edge in the way), the air's colour.
    vec3 sky_at = air_far * view.z;
    if (air_world && force > 0.0 && dot(lower, lower) > 1e-14) {
      vec2 up = -normalize(lower), last_px = view.xy - 1.0;
      for (int i = 0; i < 8; ++i) {
        vec2 p = gl_FragCoord.xy + up * exp2(float(i));
        if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, last_px))) break;
        if (texelFetch(depthTex, ivec2(p), 0).r <= 1e-6 && ViewRay(p).y >= 0.0) {
          vec3 c = texelFetch(sceneTex, ivec2(clamp(p + up * 2.0, vec2(0.0), last_px)), 0).rgb;
          if (!any(isnan(c)) && !any(isinf(c))) sky_at = max(c, vec3(0.0));
          break;
        }
      }
    }
    if (nothing && dot(lower, lower) > 1e-14) {
      vec2 dir = normalize(lower), last_px = view.xy - 1.0;
      float lo = 0.0, hi = -1.0;
      for (int i = 0; i < 12; ++i) {
        float s = exp2(float(i));
        vec2 p = gl_FragCoord.xy + dir * s;
        if (any(lessThan(p, vec2(0.0))) || any(greaterThan(p, last_px))) break;
        if (texelFetch(depthTex, ivec2(p), 0).r > 1e-6) { hi = s; break; }
        lo = s;
      }
      if (hi > 0.0) {
        for (int i = 0; i < 6; ++i) {
          float m = (lo + hi) * 0.5;
          if (texelFetch(depthTex, ivec2(gl_FragCoord.xy + dir * m), 0).r > 1e-6) hi = m; else lo = m;
        }
        vec2 e = clamp(gl_FragCoord.xy + dir * (hi + 2.0), vec2(0.0), last_px);
        float ed = texelFetch(depthTex, ivec2(e), 0).r;
        vec3 er = ViewRay(e);
        float erl = length(er);
        // (Only the sea: what is drawn there lies on the sea's plane, not an island or a ship at the sea's edge.)
        // (D242: by its height, within 1 m of the level's water, as above.)
        float e_l = ed > 1e-6 ? fog_b.x / ed * erl : 0.0;
        if (ed > 1e-6 && er.y < 0.0 && abs(eye_h + er.y / erl * e_l) < 1.0) {
          // (The scene before this pass: the sea there as drawn, not yet hazed; this band is hazed by its own distance.)
          vec3 edge = texelFetch(sceneTex, ivec2(e), 0).rgb;
          // (What this pass lays there (the weather's mist and rain) over it as over the sea.)
          if (air_world) {
            // (D296: the sea out there as the mirror of the sky at the horizon that it is at so grazing a look, not the
            // drawn sea's own colour before its reflection, which is all the scene holds at its edge: that left a dark
            // blue strip under the horizon, the user's picture of 3 Dec 2026.)
            edge = sky_at * AIR_BAND;
#ifndef OLD_FAR_SEA
            // (D307: from 2 degrees down, whole by 5.7, the far sea the sky pass drew here (kSkyPS), its clouds before
            // it: from a plane that band is wide, and the horizon's colour over it stood as a white field past a hard
            // rim. From the ground it lies within the last 2 degrees, as before.)
            vec3 here = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
            if (!any(isnan(here)) && !any(isinf(here))) edge = mix(edge, max(here, vec3(0.0)), smoothstep(0.035, 0.1, -rd.y));
#endif
            out_color = vec4(((edge * out_color.a + out_color.rgb) * air.a + air.rgb * view.z) * (1.0 - force) +
                             (out_color.rgb + sky_at * out_color.a) * force, 0.0);
            force = 0.0, air = vec4(0.0, 0.0, 0.0, 1.0);
          } else {
            out_color = vec4((edge * out_color.a + out_color.rgb) * (1.0 - h) + at_horizon * view.z * AirLight(h), 0.0);
            out_color.rgb = max(out_color.rgb - horizon_sun * AirLight(h) * clamp(frox_shade.y / max(h, 1e-4), 0.0, 1.0), vec3(0.0));  // (D290)
          }
          h = 0.0;
        }
      }
    }
    if (h > 0.001) out_color = vec4(out_color.rgb * (1.0 - h) + at_horizon * view.z * AirLight(h), out_color.a * (1.0 - h));
    if (h > 0.001 && frox_shade.y > 0.0 && !air_world)  // (D290)
      out_color.rgb = max(out_color.rgb - horizon_sun * AirLight(h) * clamp(frox_shade.y / max(h, 1e-4), 0.0, 1.0), vec3(0.0));
#ifdef AIR_VIEW
    // (D296, a developer's: the air's light alone, times 4, in place of all else where it is laid.)
    if (air_world) { out_color = vec4(air.rgb * view.z * 4.0, 0.0); return; }
#endif
    if (air_world)  // (D296: the forced part as the sky there would be behind this pass's own fog)
      out_color = vec4((out_color.rgb * air.a + air.rgb * view.z) * (1.0 - force) + (out_color.rgb + sky_at * out_color.a) * force,
                       out_color.a * air.a * (1.0 - force));
  }
  // D444: the distant blur (air_b.z, native_x_renderer_haze_blur; 0, the default: none): far detail softened as the air
  // hides it (the user, 12 Dec 2026: "giving a distant blur in the world"), by how much of what lies there the air's
  // haze hides (1 - air.a) from 150 m, whole by 400: up to 4 pixels of a 1440 pixel high view at 1. Eight looks at the
  // scene before this pass round the pixel on a golden-angle spiral (turned by the pixel's dither), each only where the
  // view's depth there is no nearer than half again (a near edge does not bleed into what is far behind it). Laid as
  // its difference from the scene, so the pass's blend stays as it is.
  if (air_b.z > 0.0 && air_world && !nothing) {
    float rad = air_b.z * 4.0 * (1.0 - air.a) * smoothstep(150.0, 400.0, L) * view.y / 1440.0;
    if (rad > 0.25) {
      vec3 here = texelFetch(sceneTex, ivec2(gl_FragCoord.xy), 0).rgb;
      vec3 sum = here;
      float wsum = 1.0;
      for (int i = 0; i < 8; ++i) {
        float ang = (float(i) + dither) * 2.39996;
        vec2 p = clamp(gl_FragCoord.xy + vec2(cos(ang), sin(ang)) * rad * sqrt((float(i) + 0.5) / 8.0), vec2(0.5), view.xy - 0.5);
        float dd = max(texelFetch(depthTex, ivec2(p), 0).r, texelFetch(worldDepthTex, ivec2(p), 0).r);
        vec3 c = textureLod(sceneTex, p / view.xy, 0.0).rgb;
        if (dd <= depth * 1.5 && !any(isnan(c)) && !any(isinf(c))) sum += max(c, vec3(0.0)), wsum += 1.0;
      }
      if (!any(isnan(here)) && !any(isinf(here))) out_color.rgb += (sum / wsum - here) * out_color.a;
    }
  }
  // D290: the sky over the horizon holds the light of the air under the clouds too (the sky pass draws all of it as
  // lit): FROX_SKY of the share the horizon's haze sums for that air in shade is taken off it, so the shafts go on
  // up into the sky between the clouds (at most a fifth or so where the low air is all in shade).
#ifndef FROX_SKY
#define FROX_SKY 0.6
#endif
  if (nothing && rd.y >= -1e-5 && frox_shade.y > 0.0 && !air_world) out_color.a *= 1.0 - clamp(FROX_SKY * frox_shade.y, 0.0, 0.5);
  // D296 (NXR_SKY_DEFINES=AIR_SKY_SHADE, off: the sky stays as drawn): likewise with the air in the world, the share of
  // the sky's light at the horizon that the air in the volume would have sent from its cells in cloud shade (the
  // volume's green: that light's share of the whole; the column's alpha: the sun's share of the air's light, none under
  // an overcast), taken off the sky. Off: under a storm's broken deck it laid a dark band along the sky over the
  // horizon (run d289_f_storm80_1700), where the sky drawn is the clouds' far fade and not the clear air it assumes.
#ifdef AIR_SKY_SHADE
  if (nothing && rd.y >= -1e-5 && air_world && frox_shade.y > 0.0) {
    float sun_share = clamp(textureLod(airColTex, gl_FragCoord.xy / view.xy, 0.0).a, 0.0, 1.0);
    out_color.a *= 1.0 - clamp(sun_share * frox_shade.y, 0.0, 0.5);
  }
#endif
  // D278: the shafts: off the light this pass lays over the view (the haze's), and off the sky itself where the
  // view ends in it.
  if (shaft < 1.0) {
    out_color.rgb *= shaft;
    if (nothing) out_color.a *= shaft;
  }
//@ext sky.fog_ps.23
  // D302: the falling flakes over all (they are nearer than any haze), by how much of the pixel they cover.
  if (flakes > 0.0) {
    float f = clamp(flakes, 0.0, 1.0);
    out_color = vec4(out_color.rgb * (1.0 - f) + flake_light * f, out_color.a * (1.0 - f));
  }
  // D503 (the owner: "There's also a storm fog that's part of the measurements too", and "For the wind fog that gets
  // blown, we could use our existing fluid fog system and tune it to look like blowing snow"): the original's wind fog
  // (Post_Process_Wind_Fog, capture 63333; weather-spec-package.md, UPDATE 2026-12-13) made from the ground fog's fluid
  // (D267): a view-ray volume within 8 m of the eye, no height term, purely added (no darkening) in the original's
  // Ambient Fog Color x 1.3, before the particles. Along the view (widened 1.5 times across, as measured) from 63 cm in
  // 63 cm steps (12 at the most) up to the nearer of what is seen and 8 m: the fluid's billows (the cloud shape noise
  // the ground fog's billows are, at the measured 8.75 m, read where the fluid carried them from through its two
  // carried layers: the real wind's drift, the swirls round what stands and moves), times the fog the fluid holds there
  // (thinned by blasts, none in a room), none under cover (the blocker map), faded over the last 63 cm before the scene;
  // the sum x 0.039375 x the intensity (wind_fog.x). None with the eye in a room or under cover.
  float wind_fog_density = 0.0;
  if (FV_WIND_FOG && wind_fog.x > 0.0 && ground_w.w > 0.5) {
    vec2 ge = (eye_world.xz - ground_w.xy) * ground_w.z;
    vec4 ga_eye = textureLod(groundAmountTex, ge, 0.0);
    float etop;
    bool eye_covered = (BlockTop(eye_world.xyz, etop) && etop > eye_world.y + 0.4) || clamp(ga_eye.b, 0.0, 1.0) > 0.5;
    if (!eye_covered) {
      float fw0 = clamp(ground_f0.z, 0.0, 1.0), fw1 = 1.0 - fw0;
      float fnorm = inversesqrt(max(fw0 * fw0 + fw1 * fw1, 0.25));
      const mat2 kTurnB = mat2(0.8, 0.6, -0.6, 0.8);
      vec3 wide = vec3(rd.x * 1.5, rd.y, rd.z * 1.5);
      float d = min(nothing ? 8.0 : seen, 8.0), sum = 0.0;
      for (int i = 1; i <= 12; ++i) {
        float t = 0.63 * float(i);
        if (t >= d) break;
        vec3 X = eye_world.xyz + wide * t;
        vec2 guv = (X.xz - ground_w.xy) * ground_w.z;
        vec4 ga = textureLod(groundAmountTex, guv, 0.0);
        vec4 go = textureLod(groundTex, guv, 0.0);
        if (any(isnan(ga)) || any(isinf(ga))) ga = vec4(1.0, 0.0, 0.0, 0.0);
        if (any(isnan(go)) || any(isinf(go))) go = vec4(0.0);
        go = clamp(go, vec4(-24.0), vec4(24.0));
        vec2 p0 = kTurnB * (X.xz + go.xy + ground_f1.xy) + wind_fog.zw, p1 = kTurnB * (X.xz + go.zw + ground_f1.zw) + wind_fog.zw;
        float n = 0.45 + ((textureLod(shapeTex, vec3(p0.x, X.y, p0.y) / 8.75, 0.0).r - 0.45) * fw0 +
                          (textureLod(shapeTex, vec3(p1.x, X.y, p1.y) / 8.75, 0.0).r - 0.45) * fw1) * fnorm;
        float held = clamp(ga.r, 0.0, 2.0) * (1.0 - clamp(ga.b, 0.0, 1.0));
        float top;
        float open = BlockTop(X, top) && top > X.y + 0.4 ? 0.0 : 1.0;
        sum += clamp(n, 0.0, 1.0) * held * open * clamp((d - t) / 0.63, 0.0, 1.0);
      }
      wind_fog_density = sum * 0.039375 * wind_fog.x;
      out_color.rgb += wind_fog_density * wind_fog_b.rgb;
    }
  }
  // D252 (NXR_PLANAR_DEBUG): the planar reflection itself over the whole view (magenta where nothing was drawn).
  if ((fog_off & 512) != 0) {
    vec2 uv = gl_FragCoord.xy / view.xy * ssr.w;
    out_color = vec4(textureLod(planarDepthTex, uv, 0.0).r > 0.0 ? textureLod(planarTex, uv, 0.0).rgb
                                                                 : vec3(0.5, 0.0, 0.5) * view.z, 0.0);
  }
  // D291 (NXR_SKY_CUBE_AB, a developer's): which way the sea's sky is drawn now, in the top left corner: green the
  // cube's, red the palette's.
  if (sky_cube.w > 0.5 && gl_FragCoord.x < 16.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(sky_cube.z > 0.5 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), 0.0);
  // D295 (NXR_WORLD_LIGHT_AB, a developer's): which light the world has now, 48 to 64 pixels in at the top: magenta the
  // clouds', cyan as before.
  if (world_light.z > 0.5 && gl_FragCoord.x >= 48.0 && gl_FragCoord.x < 64.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(world_light.z > 1.5 ? vec3(1.0, 0.0, 1.0) : vec3(0.0, 1.0, 1.0), 0.0);
  // D296 (NXR_AIR_AB, a developer's): which air the world has now, 80 to 96 pixels in at the top: orange the volume's
  // (D296), blue as before.
  if (air_a.w > 0.5 && gl_FragCoord.x >= 80.0 && gl_FragCoord.x < 96.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(air_a.w > 1.5 ? vec3(1.0, 0.5, 0.0) : vec3(0.0, 0.0, 1.0), 0.0);
  // D298 (NXR_RAIN_MAP_AB, a developer's): which rain the view has now, 144 to 160 pixels in at the top: green the rain
  // map's, red as before.
  if (mod(floor(rain_map.w * 0.5), 2.0) > 0.5 && gl_FragCoord.x >= 144.0 && gl_FragCoord.x < 160.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(rain_map_on ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), 0.0);
  // D299 (NXR_WIND_FIELD_AB, a developer's): which wind the view has now, 176 to 192 pixels in at the top: yellow the
  // wind field's, purple the match's alike everywhere.
  if (mod(floor(wind_map.w * 0.5), 2.0) > 0.5 && gl_FragCoord.x >= 176.0 && gl_FragCoord.x < 192.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(wind_b.w > 0.0 ? vec3(1.0, 1.0, 0.0) : vec3(0.5, 0.0, 1.0), 0.0);
  // D301 (NXR_FOG_GLOW_AB, a developer's): whether the fog glows now, 208 to 224 pixels in at the top: green the glow,
  // red none.
  if (glow.y > 0.5 && gl_FragCoord.x >= 208.0 && gl_FragCoord.x < 224.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(glow.y > 1.5 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), 0.0);
  // D302 (NXR_SNOW_AB, a developer's): whether the snow is drawn now, 240 to 256 pixels in at the top: white the snow,
  // black none.
  if (snow_b.w > 0.5 && gl_FragCoord.x >= 240.0 && gl_FragCoord.x < 256.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(snow_b.w > 1.5 ? vec3(1.0) : vec3(0.0), 0.0);
  // D304 (NXR_BLOCKER_AB, a developer's): which cover the rain and the snow have now, 272 to 288 pixels in at the top:
  // green the blocker map's, red the sun's shadow map's.
  if (block_a.w > 1.5 && gl_FragCoord.x >= 272.0 && gl_FragCoord.x < 288.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(mod(block_a.w, 2.0) > 0.5 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), 0.0);
  // D305 (NXR_PRECIP_FALL_AB, a developer's): which fall the rain and the snow have now, 304 to 320 pixels in at the
  // top: cyan the summed clocks', orange as before.
  if (precip_c.z > 1.5 && gl_FragCoord.x >= 304.0 && gl_FragCoord.x < 320.0 && gl_FragCoord.y < 16.0)
    out_color = vec4(mod(precip_c.z, 2.0) > 0.5 ? vec3(0.0, 1.0, 1.0) : vec3(1.0, 0.5, 0.0), 0.0);
}
