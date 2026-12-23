// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// lib/sky/common_rest.glsl: BF1943 NativeXRenderer sky.cpp's kCommonRest:
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).


vec3 stars(vec3 rd) {
  vec3 q = rd * 95.0;
  vec3 id = floor(q);
  vec3 f = fract(q) - 0.5;
  float h = hash13(id);
  if (h < 0.975) return vec3(0.0);
  vec3 off = vec3(hash13(id + 7.1), hash13(id + 13.7), hash13(id + 29.3)) - 0.5;
  float d = length(f - off * 0.5);
  float mag = 0.35 + 0.65 * hash13(id + 3.3);
  float twinkle = 1.0 + 0.25 * sin(eye.w * (2.0 + 3.0 * h) + h * 400.0);
  vec3 tint = mix(vec3(0.75, 0.85, 1.0), vec3(1.0, 0.9, 0.75), hash13(id + 91.7));
#ifndef OLD_STAR_EDGE
  return tint * (1.0 - smoothstep(0.02, 0.2, d)) * mag * mag * twinkle * 2.2;
#else
  return tint * smoothstep(0.2, 0.02, d) * mag * mag * twinkle * 2.2;
#endif
}
#ifndef OLD_NIGHT_SKY
// D662: the two halves of the octahedral star map.
vec2 star_fold(vec2 p) {
  return (1.0 - abs(p.yx)) * mix(vec2(-1.0), vec2(1.0), greaterThanEqual(p, vec2(0.0)));
}
vec3 night_rotate(vec3 rd) {
  vec3 v = vec3(rd.z, rd.y, -rd.x);  // D663: north, up, east in the map's frame.
  vec4 q = night_sky;
  return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}
// The round spot's shares over the neighbouring pixels add to one.
float star_share(vec2 at, vec2 dx, vec2 dy, float radius) {
  vec2 f = at - round(at);
  float sum = 0.0;
  for (int y = -1; y <= 1; ++y) {
    for (int x = -1; x <= 1; ++x) {
      vec2 d = f + vec2(x, y);
      vec2 a = dx * d.x + dy * d.y;
      float w = max(0.0, 1.0 - dot(a, a) / (radius * radius));
      sum += w * w;
    }
  }
  vec2 a = dx * at.x + dy * at.y;
  float w = max(0.0, 1.0 - dot(a, a) / (radius * radius));
  return w * w / max(sum, 1e-6);
}
vec3 night_stars(vec3 rd, float rd_px, vec3 ray_dx, vec3 ray_dy) {
  const float kStarGain = 2.2, kFluxPower = 0.5;  // chosen
  if (night_moon.w < 0.5) return stars(rd);
  vec3 v = night_rotate(rd);
  vec3 light = vec3(0.0);
  int n = textureSize(starTex, 0).x;
  if (n > 1 && abs(dot(rd, cross(ray_dx, ray_dy))) > 1e-16) {
    vec2 p = v.xy / dot(abs(v), vec3(1.0));
    if (v.z < 0.0) p = star_fold(p);
    ivec2 cell = clamp(ivec2((p * 0.5 + 0.5) * float(n)), ivec2(0), ivec2(n - 1));
    vec3 ex = night_rotate(ray_dx), ey = night_rotate(ray_dy);
    vec3 axis = normalize(ex), other = cross(v, axis);
    vec2 dx = vec2(length(ex), 0.0), dy = vec2(dot(ey, axis), dot(ey, other));
    float radius = max(0.8 * rd_px, 1e-7);  // chosen, about 1.2 pixels
    for (int y = max(0, cell.y - 1); y <= min(n - 1, cell.y + 1); ++y) {
      for (int x = max(0, cell.x - 1); x <= min(n - 1, cell.x + 1); ++x) {
        vec4 star = texelFetch(starTex, ivec2(x, y), 0);
        if (star.b <= 0.0) continue;
        vec2 a = (vec2(x, y) + star.rg) * (2.0 / float(n)) - 1.0;
        vec3 s = vec3(a, 1.0 - abs(a.x) - abs(a.y));
        if (s.z < 0.0) s.xy = star_fold(a);
        vec3 delta = normalize(s) - v;  // chord equals angle at this scale
        if (dot(delta, delta) >= radius * radius) continue;
        float py = dot(delta, other) / dy.y;
        vec2 at = vec2((dot(delta, axis) - py * dy.x) / dx.x, py);
        float share = star_share(at, dx, dy, radius);
        float h = h21(vec2(x, y));
        float twinkle = 1.0 + mix(0.28, 0.06, rd.y) * sin(eye.w * (2.0 + 3.0 * h) + h * 400.0);
        vec3 tint = mix(vec3(0.78, 0.87, 1.0), vec3(1.0, 0.81, 0.62), smoothstep(-0.3, 1.8, star.a));
        light += tint * (kStarGain * pow(star.b, kFluxPower) * share * twinkle);
      }
    }
  }
  float airmass = 1.0 / max(rd.y, 0.025);
  light *= exp(-vec3(0.16, 0.20, 0.26) * airmass);
  if (n == 1) light += stars(rd);
  return light;
}
// D662: the near hemisphere, with the sun and the eye in the local frame.
vec3 night_lunar_surface(vec2 uv, vec3 right, vec3 top, vec3 md, float rd_px) {
  uv /= max(1.0, length(uv));
  float z = sqrt(max(0.0, 1.0 - dot(uv, uv)));
  vec3 normal = right * uv.x + top * uv.y - md * z;
  float mu = dot(normal, normalize(sun_dir.xyz));
  float day = smoothstep(-0.035, 0.035, mu);
  float direct = 2.0 * max(mu, 0.0) / max(max(mu, 0.0) + z, 0.001);
  // In the game's view cross(pole, md) points left. Reverse longitude only, keeping the light in world space.
  vec2 st = vec2(0.5 - atan(uv.x, max(z, 1e-6)) / 6.28318531, 0.5 - asin(clamp(uv.y, -1.0, 1.0)) / 3.14159265);
  float lod = log2(max(1.0, rd_px * 512.0 / (3.14159265 * sin(radians(1.5)) * max(z, 0.12))));
  return textureLod(moonTex, st, lod).rgb * (direct * day);
}
#endif
// The moon's face without a picture of it: a lit sphere with a few dark seas of noise.
vec3 lunar_surface(vec2 uv) {
  float z = sqrt(max(0.0, 1.0 - dot(uv, uv)));
  float seas = smoothstep(0.45, 0.7, vnoise(uv * 2.3 + 4.0) * 0.6 + vnoise(uv * 5.1 + 9.0) * 0.4);
  float sphere_light = 0.40 + 0.60 * max(dot(vec3(uv, z), normalize(vec3(-0.25, 0.15, 1.0))), 0.0);
  return vec3(0.82, 0.83, 0.80) * mix(1.0, 0.62, seas) * sphere_light * 1.1;
}
// D238: the sky's colour at the horizon and under it. The haze's grey (fog_color) only as much as there is haze in the
// air (the fog's setting, the weather's mist); on a clear day the horizon's own colour a little lighter, so no grey
// wall stands at the horizon (the user, 24 Nov 2026: "get rid of the grey wall at the horizon, so we can make it look
// like infinite sea against the color of the sky like the original skybox does with haze").
vec3 low_haze() {
  return mix(horizon_color.rgb * 1.06, fog_color.rgb, 1.0 - exp(-fog_a.x * 1500.0));
}
// D276, D277: the sky from the air itself (the user, 30 Nov 2026: "the atmosphere swap
// is worth a look", "then sky next"): the sun's light scattered once by the air's molecules (Rayleigh: 8 km scale
// height), its haze (Mie: 1.2 km, forward, g 0.8) and thinned by the ozone, marched along the view ray (16 steps,
// short near the eye) with 6 steps toward the sun at each; a small even term stands for the light scattered more than
// once. The constants are the usual ones of the literature (Bruneton and Neyret 2008; Hillaire 2020, whose way with
// look up tables is how this would be made cheap: three-geospatial's atmosphere, Takram, MIT, is the former's). Its
// brightness is set so that a clear noon's zenith is about the painted sky's. Day only: the night is the painted one.
// D277: the sky by default (phys.x; native_x_renderer_physical_sky): its haze by the fog's setting and the weather
// (phys.y), the palette taken from the same sums on the CPU (Sky::Fill, PhysSky), and the sky's pass reads it from a
// small table drawn each frame (kSkyPS, Sky::DrawSkyTable) instead of marching every pixel.
const float PS_RG = 6360000.0, PS_RT = 6460000.0;
vec2 ps_sphere(vec3 o, vec3 d, float r) {
  float b = dot(o, d), c = dot(o, o) - r * r, h = b * b - c;
  if (h < 0.0) return vec2(-1.0);
  h = sqrt(h);
  return vec2(-b - h, -b + h);
}
vec3 ps_air(float h) {  // how much of each there is at a height: molecules, haze, ozone
  return vec3(exp(-h / 8000.0), exp(-h / 1200.0), max(0.0, 1.0 - abs(h - 25000.0) / 15000.0));
}
vec3 ps_extinction(vec3 a) {
  return vec3(5.802e-6, 13.558e-6, 33.1e-6) * a.x + vec3(8.396e-6) * (a.y * phys.y) + vec3(0.650e-6, 1.881e-6, 0.085e-6) * a.z;
}
vec3 ps_to_sun(vec3 p, vec3 s) {
  vec2 g = ps_sphere(p, s, PS_RG);
  if (g.x > 0.0) return vec3(0.0);  // the planet's own shadow
  float len = ps_sphere(p, s, PS_RT).y, dt = len / 6.0;
  vec3 od = vec3(0.0);
  for (int i = 0; i < 6; ++i) od += ps_extinction(ps_air(length(p + s * ((float(i) + 0.5) * dt)) - PS_RG)) * dt;
  return exp(-od * phys.w);
}
vec3 phys_sky(vec3 rd, vec3 s) {
  vec3 o = vec3(0.0, PS_RG + max(eye.y, 2.0) + 20.0, 0.0);
  float len = ps_sphere(o, rd, PS_RT).y;
  float mu = dot(rd, s);
  float ph_r = 0.0596831 * (1.0 + mu * mu);
  float g = 0.8, g2 = g * g;
  float ph_m = 0.1193662 * (1.0 - g2) * (1.0 + mu * mu) / ((2.0 + g2) * pow(1.0 + g2 - 2.0 * g * mu, 1.5));
  vec3 light = vec3(0.0), through = vec3(1.0);
  float t0 = 0.0;
  for (int i = 0; i < 16; ++i) {
    float f = float(i + 1) / 16.0, t1 = len * f * f, dt = t1 - t0;
    vec3 p = o + rd * (0.5 * (t0 + t1));
    vec3 a = ps_air(length(p) - PS_RG);
    vec3 sr = vec3(5.802e-6, 13.558e-6, 33.1e-6) * a.x, sm = vec3(3.996e-6) * (a.y * phys.y);
    vec3 sun = ps_to_sun(p, s);
    vec3 step_t = exp(-ps_extinction(a) * dt);
    vec3 in_s = (sr * ph_r + sm * ph_m) * sun + (sr + sm) * 0.02 * (0.25 + 0.75 * dot(sun, vec3(0.333)));
    light += through * in_s * dt;
    through *= step_t;
    t0 = t1;
  }
  // (Its range is far wider than the painted sky's: the horizon some eight times the zenith. At 48 with no shoulder
  // everything from 20 degrees down was white, at every hour, run cl_p_new12. A shoulder brings the horizon to about 1
  // and keeps its colour.)
  vec3 x = light * 26.0;
  return x / (1.0 + 0.7 * x) * 1.15;
}
// (The sky's pass puts the table's colour here before it asks for the sky: under 0, none, and the march is made.)
vec3 g_phys_day = vec3(-1.0);
// D280: how much of the sun's disc and of the tight glow round it shows (the sky's pass: what the clouds before it
// let through; 1 elsewhere).
float g_sun_keep = 1.0;
// D291: how much of the stars shows (the sky-light cube: none; a star is smaller than its texels and would sparkle).
float g_star_keep = 1.0;
// D655: the sky without the high and the middle clouds, as sky_color last made it (what the far low clouds fade into).
vec3 g_open_sky = vec3(0.0);
// D291: the direction of a texel of the sky-light cube, its six faces laid side by side in a cube map's order (+x, -x,
// +y, -y, +z, -z; each face's rows downward, as Vulkan's cube maps are addressed), each `n` texels square; `px` the
// texel's place in them (gl_FragCoord).
vec3 CubeRay(vec2 px, float n) {
  float face = clamp(floor(px.x / n), 0.0, 5.0);
  vec2 st = vec2(px.x - face * n, px.y) / n * 2.0 - 1.0;
  vec3 d = face < 0.5 ? vec3(1.0, -st.y, -st.x) : face < 1.5 ? vec3(-1.0, -st.y, st.x)
         : face < 2.5 ? vec3(st.x, 1.0, st.y) : face < 3.5 ? vec3(st.x, -1.0, -st.y)
         : face < 4.5 ? vec3(st.x, -st.y, 1.0) : vec3(-st.x, -st.y, -1.0);
  return normalize(d);
}
#ifndef OLD_HIGH_CLOUDS
// D651: A low sun can still reach the layer after it has set at sea level.
vec3 high_cloud_light(float height) {
  vec3 s = normalize(sun_dir.xyz);
  float low = (1.0 - smoothstep(0.0, 0.35, s.y)) * (1.0 - sun_color.w);
  if (low <= 0.0) return vec3(1.0);
  vec3 tint;
  if (phys.x > 0.5) {
    vec3 p = vec3(0.0, PS_RG + height, 0.0);
    tint = ps_to_sun(p, s);
  } else {
    tint = mix(horizon_color.rgb, sun_color.rgb, 0.5);
  }
  return mix(vec3(1.0), tint, low);
}
#endif
#ifndef OLD_LAYER_NOISE
// D1901: the high and middle layers' value noise with its corners hashed exactly (TekRantGaming, 18 Dec 2026: the
// cirrus "cut off and form strange shapes"). h21's float hash turns a rounding step in its input into a wholly other
// value, and the GPU's compiler need not round the four corner sums (i + 1) * k alike in every cell; so the cells either
// side of a corner read it differently and the noise broke at the cell edges: tiles in the fibres, straight cuts and
// arcs through the bands. Here each corner is an integer (exact however it is added), hashed in integers (pcg2d,
// Jarzynski and Olano 2020). The same smooth noise, the same sizes; only which cells come out light changes.
float layer_hash(ivec2 c) {
  uvec2 v = uvec2(c) * 1664525u + 1013904223u;
  v.x += v.y * 1664525u;
  v.y += v.x * 1664525u;
  v ^= v >> 16u;
  v.x += v.y * 1664525u;
  v.y += v.x * 1664525u;
  v ^= v >> 16u;
  return float(v.x >> 8u) * (1.0 / 16777216.0);
}
float layer_noise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  ivec2 c = ivec2(i);
  return mix(mix(layer_hash(c), layer_hash(c + ivec2(1, 0)), f.x), mix(layer_hash(c + ivec2(0, 1)), layer_hash(c + ivec2(1, 1)), f.x), f.y);
}
#else
float layer_noise(vec2 p) { return vnoise(p); }  // (as before D1901)
#endif
#if !defined(OLD_HIGH_CLOUDS) && !defined(OLD_CLOUD_LAYERS) && !defined(OLD_CIRRUS)
// D655: the light on a layer by its own height (the user, 16 Dec 2026: "The cirrus look wrong", with photographs of one
// winter sunset). A layer keeps the sun until it is as far under the horizon as the layer sees past it: 1.3 degrees at
// 1.5 km, 2.3 at 5 km, 3.2 at 10 km. So the light leaves the lowest clouds first and the highest last, each going
// from white through gold and peach to pink as it does. The colours are chosen after the photographs, not measured.
vec3 layer_light(float height, float round_sun) {
  float el = degrees(asin(clamp(normalize(sun_dir.xyz).y, -1.0, 1.0)));
  float e = el + degrees(sqrt(2.0 * height / PS_RG));
  vec3 c = mix(vec3(0.95, 0.36, 0.34), vec3(1.0, 0.50, 0.36), smoothstep(-2.0, 1.2, e));
  c = mix(c, vec3(1.0, 0.76, 0.50), smoothstep(1.0, 4.2, e));
  c = mix(c, vec3(1.0, 0.91, 0.76), smoothstep(4.0, 9.5, e));
  c = mix(c, vec3(1.0, 0.99, 0.97), smoothstep(8.0, 20.0, e));
  // (Toward the sun yellower, away from it as it is.)
  c = mix(c, vec3(1.0, 0.82, 0.45), 0.6 * round_sun * smoothstep(-1.0, 2.0, e) * (1.0 - smoothstep(6.0, 16.0, e)));
  return c * max(smoothstep(-3.5, 2.5, e), 0.0);
}
#ifndef OLD_CIRRUS_FIBRES
// D656: cirrus, to the measure of photographs. Eleven of the user's, with the horizon in view, laid flat as a map at the
// height the soundings give (10.9 km): soft bands a few km wide, fringed with short fibres 1.75 times as long as wide
// (D655's came out 5.2), the detail growing with its size by a power of 0.7 (two thirds in the literature). So four
// sizes of fibre, the smaller the longer for their width; they move the band's edge and shade its inside; here and there
// a grain. `p` km on the layer, `px` the km a pixel covers (what is finer fades out: no shimmer), `cover` the share of
// the sky it takes.
float cirrus_at(vec2 p, float px, float cover) {
  float level = 0.73 - 0.45 * cover;
  vec2 q = p + (vec2(layer_noise(p / 30.0 + vec2(3.1, 7.7)), layer_noise(p / 30.0 + vec2(11.3, 1.9))) - 0.5) * 16.0;
  vec2 u = vec2(dot(q, vec2(0.9689, 0.2474)), dot(q, vec2(-0.2474, 0.9689)));
  float d = 0.5 * (layer_noise(u / vec2(44.0, 15.0) + vec2(0.3, 0.8)) + layer_noise(u / vec2(17.0, 7.0) + vec2(5.2, 2.4))) - level;
  if (d < -0.33) return 0.0;  // (The fibres reach 0.24 past the edge, the edge 0.09.)
  vec2 f = q + (vec2(layer_noise(p / 7.0 + vec2(21.0, 4.0)), layer_noise(p / 7.0 + vec2(2.0, 31.0))) - 0.5) * 3.0;
  f = vec2(dot(f, vec2(0.2190, 0.9757)), dot(f, vec2(-0.9757, 0.2190)));
  // (D657: the sizes and their shares after Landsat's cirrus band, six scenes from above; D656's were 1.45 to 0.11 km.)
  float fine = (layer_noise(f / vec2(2.47, 1.90) + vec2(0.1, 0.0)) - 0.5) * 0.57 * (1.0 - smoothstep(0.418, 1.71, px));
  if (px < 0.72) fine += (layer_noise(f / vec2(1.44, 0.80) + vec2(3.2, 5.3)) - 0.5) * 0.39 * (1.0 - smoothstep(0.176, 0.72, px));
  if (px < 0.306) fine += (layer_noise(f / vec2(0.884, 0.34) + vec2(6.3, 10.6)) - 0.5) * 0.25 * (1.0 - smoothstep(0.075, 0.306, px));
  if (px < 0.126) fine += (layer_noise(f / vec2(0.504, 0.14) + vec2(9.4, 15.9)) - 0.5) * 0.17 * (1.0 - smoothstep(0.031, 0.126, px));
  float body = smoothstep(-0.09, 0.20, d + fine * 0.315);
  if (body <= 0.0) return 0.0;
  float grain = 0.0;
  if (px < 0.45) {
    float gate = smoothstep(0.35, 0.65, layer_noise(p / 13.0 + vec2(40.0, 13.0))) * (1.0 - smoothstep(0.12, 0.45, px));
    if (gate > 0.0) grain = (layer_noise(q / vec2(0.62, 0.46) + vec2(9.0, 2.0)) - 0.5) * 0.30 * gate;
  }
  return body * (0.5 + 0.5 * smoothstep(-0.45, 0.55, fine + grain + (d - 0.1) * 0.5));
}
#else
// D655: cirrus. Wide bands of it with clear sky between; in them short fibres at a slant to the band, four sizes
// of them, bent by slow swirls, each reaching its own way out of the band's edge, which so looks combed; here and there
// fine ripples across. `p` km on the layer, `px` the km a pixel covers (what is finer fades out: no shimmer), `cover`
// the share of the sky it takes. All of it smooth value noise: the weather map's fine octaves, read for the bend
// (D654), drew the pattern out into smears.
float cirrus_at(vec2 p, float px, float cover) {
  float level = 0.71 - 0.45 * cover;
  vec2 q = p + (vec2(layer_noise(p / 30.0 + vec2(3.1, 7.7)), layer_noise(p / 30.0 + vec2(11.3, 1.9))) - 0.5) * 16.0;
  vec2 u = vec2(dot(q, vec2(0.9689, 0.2474)), dot(q, vec2(-0.2474, 0.9689)));
  float big = layer_noise(u / vec2(44.0, 15.0) + vec2(0.3, 0.8)) * 0.55 + layer_noise(u / vec2(15.0, 6.0) + vec2(5.2, 2.4)) * 0.45 - level;
  if (big < -0.31) return 0.0;
  vec2 h = vec2(layer_noise(p / 9.0 + vec2(21.0, 4.0)), layer_noise(p / 9.0 + vec2(2.0, 31.0))) - 0.5;
  vec2 f = q + h * 3.2;
  f = vec2(dot(f, vec2(0.5403, 0.8415)), dot(f, vec2(-0.8415, 0.5403)));
  float fine = (layer_noise(f / vec2(3.4, 0.62) + vec2(0.1, 0.0)) - 0.5) * 0.40 * (1.0 - smoothstep(0.15, 0.6, px));
  if (px < 0.3) fine += (layer_noise(f / vec2(1.9, 0.27) + vec2(7.0, 3.0)) - 0.5) * 0.30 * (1.0 - smoothstep(0.06, 0.3, px));
  if (px < 0.13) fine += (layer_noise(f / vec2(1.0, 0.12) + vec2(3.0, 9.0)) - 0.5) * 0.20 * (1.0 - smoothstep(0.03, 0.13, px));
  if (px < 0.06) fine += (layer_noise(f / vec2(0.5, 0.055) + vec2(5.0, 1.0)) - 0.5) * 0.12 * (1.0 - smoothstep(0.015, 0.06, px));
  float body = smoothstep(-0.10, 0.26, big + fine * 0.42);
  float t = 0.46 + fine * 1.5;
  float gate = smoothstep(0.42, 0.66, layer_noise(p / 13.0 + vec2(40.0, 13.0))) * (1.0 - smoothstep(0.12, 0.4, px));
  if (gate > 0.0) {
    vec2 r = q + h * 4.0;
    r = vec2(dot(r, vec2(0.3153, 0.9490)), dot(r, vec2(-0.9490, 0.3153)));
    t += 0.13 * gate * sin(r.x * 6.614 + 9.0 * layer_noise(r / vec2(3.4, 1.7))) * (0.4 + 0.6 * layer_noise(r / vec2(2.0, 1.3) + vec2(3.0, 0.0)));
  }
  float c = body * (0.22 + 0.78 * smoothstep(0.2, 0.8, t));
  return mix(c, 1.0, 0.30 * smoothstep(-0.30, 0.0, big) * smoothstep(0.10, 0.34, fine));
}
#endif
#endif
#ifndef OLD_SUNSET
// D655: with the sun low the tables' three colours lose their green to the ozone, and the sky came out magenta from the
// horizon up. A real one goes from yellow through a pale green to blue (the user's photographs): the green no less than
// the mean of the red and the blue, and some blue left in the yellow (it was a mustard without).
vec3 dusk_green(vec3 c, float sun_up) {
  float low = 1.0 - smoothstep(0.1, 0.25, sun_up);
  c.b = mix(c.b, max(c.b, 0.32 * c.r), low);
  c.g = mix(c.g, max(c.g, 0.52 * (c.r + c.b)), low);
  return c;
}
#endif
#ifndef NO_AURORA
// The clock starts again each hour: the aurora and its glow are down for that moment, so the jump is not seen.
float aurora_lull(float t) { return smoothstep(0.0, 15.0, t) * (1.0 - smoothstep(3585.0, 3600.0, t)); }
#ifdef NEAR_AURORA
// D658: the aurora (the user, 16 Dec 2026: "We should also look at implementing aroura borealis", then eight photographs).
// Three bands of light over the +z sky, with a faint veil round each. The forms' sizes are the published ones: bands 18 km
// wide on average and hardly any under 8, spirals 125 to 175 km apart, folds of some 20 km, the green brightest at about
// 114 km. The colours are the photographs': green at the foot, grey lavender, then violet to magenta high up, yellower
// near the horizon through the thick air. Where the bands lie, their speeds and their brightness are chosen.
// `strength` 0 to 1: quiet wide bands low in the sky, to narrow rayed and folded ones overhead.
// The place across the bands (x: along them, y: across, km) under the ray's point `d` km along it at the height `h`. The
// small folds fade where the `pace` km of a step would pass over them (D660).
vec2 aurora_place(vec3 rd, float d, float h, float pace, float strength, float t) {
  vec2 p = vec2(rd.x * d, rd.z * d + 0.2 * (h - 100.0));  // (the field lines lean)
  float a = vnoise(vec2(p.x / 230.0 + t * 0.003, p.y / 230.0 + 3.1)) - 0.5;
  float c = vnoise(vec2(p.x / 230.0 + 9.7, p.y / 230.0 - t * 0.002)) - 0.5;
  float e = vnoise(vec2((p.x + 160.0 * a) / 75.0 - t * 0.006, p.y / 75.0 + 5.3)) - 0.5;
  float f = vnoise(vec2(p.x / 75.0 + 2.9, (p.y + 160.0 * c) / 75.0 + t * 0.005)) - 0.5;
  float g = vnoise(vec2(p.x / 15.0 + t * 0.03, (p.y + 30.0 * f) / 15.0 + 7.7)) - 0.5;
  g /= 1.0 + pace * pace / 64.0;
  return vec2(p.x + 150.0 * a + (45.0 + 50.0 * strength) * e,
              p.y + 190.0 * c + (50.0 + 65.0 * strength) * f + (3.0 + 11.0 * strength) * g);
}
// The share of a band of the half width `r` km, its middle at 0, that lies between two places across it.
float aurora_share(float v0, float v1, float r) { return abs(smoothstep(-r, r, v1) - smoothstep(-r, r, v0)); }
// Where in a step, 0 to 1, the middle of that share's light is (D660).
float aurora_middle(float v0, float v1, float r) {
  float a = clamp(v0 / r, -1.0, 1.0), b = clamp(v1 / r, -1.0, 1.0);
  float mass = (b - a) - (b * b * b - a * a * a) / 3.0;
  float middle = abs(mass) > 0.001 ? ((b * b - a * a) * 0.5 - (b * b * b * b - a * a * a * a) * 0.25) / mass : (a + b) * 0.5;
  return clamp((middle * r - v0) / (v1 - v0), 0.0, 1.0);
}
#endif
#ifndef STEADY_AURORA
// D661: surges and pulses. How lively they are goes with the strength: none in a quiet arc (0.2), whole at 1. Sizes and
// speeds are the published ones where there are any: a surge runs west along a band at about 2 km/s and passes in minutes;
// pulsing patches are 10 to 200 km across and go on and off in 2 to 20 s, 8 on average, each in its own time.
float aurora_lively(float strength) { return clamp((strength - 0.2) / 0.8, 0.0, 1.0); }
float aurora_surge(float u, float n, float t) {
  return smoothstep(0.52, 0.80, vnoise(vec2((u + 2.0 * t) / 420.0 + n * 7.3, t / 95.0 + n * 3.9)));
}
float aurora_pulse(vec2 at, float t) {
  float own = 11.0 * vnoise(at / 60.0 + vec2(13.0, 5.0)), other = 7.0 * vnoise(at / 85.0 + vec2(2.0, 17.0));
  return smoothstep(-0.15, 0.6, 0.65 * sin(t * 0.785 + own) + 0.35 * sin(t * 0.46 + other));
}
#endif
#ifndef NEAR_AURORA
// D665: a winding river of light with torn, smoky edges and a fainter curtain of rays beyond it. The light stands in columns,
// so its wisps, folds and rays depend on where a ray looks, not on the height: they are read once a ray and stay crisp,
// and the march over the heights only adds smooth profiles. Distances in km. Sizes, speeds, colours and gains are chosen.
vec3 aurora(vec3 rd, float strength, float rd_px) {
  const float kNorth = 158.0;                                  // farther: lower in the sky
  const float kErode = 0.85, kGain = 0.074, kViolet = 0.62;    // how torn, how bright, how violet the tops
  const int kSteps = 24;
  float clear = smoothstep(sin(radians(13.0)), sin(radians(20.0)), rd.y);
  vec2 axis = vec2(rd.x, rd.z + 0.2 * rd.y);
  float across = length(axis);
  if (clear <= 0.0 || axis.y <= 0.05 * across) return vec3(0.0);
  float th = atan(axis.x, axis.y);  // the way looked, 0 north
  float t = eye.w, b = 6371.0 * rd.y;
  // Nothing shines nearer than 20 km or farther than 340 km off.
  float d0 = sqrt(b * b + 100.0 * (12742.0 + 100.0)) - b;
  if (across * d0 > 340.0 || across * (sqrt(b * b + 195.0 * (12742.0 + 195.0)) - b) < 20.0) return vec3(0.0);
  float storm = smoothstep(0.7, 1.0, strength), folded = smoothstep(0.2, 0.95, strength);
  float u = 150.0 * th + 0.05 * t;  // along the river
  float n0 = layer_noise(vec2(u / 70.0 + 3.1, 0.0012 * t)) - 0.5;
  float n1 = layer_noise(vec2(u / 27.0 + 9.7, 0.002 * t + 4.0)) - 0.5;
  float ends = (1.0 - smoothstep(0.7, 1.5, abs(th) + 0.5 * n1)) * (1.0 - smoothstep(1.3, 1.5, abs(th)));
  if (ends <= 0.0) return vec3(0.0);
  // The river's middle, as a distance to the north. Near is high in the sky.
  float middle = kNorth + 30.0 * sin(1.7 * th + 0.5 + 0.1 * sin(0.002 * t)) + 15.0 * sin(4.3 * th + 2.6) +
                 (16.0 + 30.0 * folded) * n0 + (4.0 + 16.0 * folded) * n1;
  float knot = smoothstep(-0.1, 0.35, n0 + 0.4 * n1);
  float reach = sqrt(b * b + 110.0 * (12742.0 + 110.0)) - b, v0 = across * reach - middle;
  // What a pixel covers at that height; detail finer than it goes to its mean, so it does not shimmer.
  float px = rd_px * reach / rd.y;
  // The wisps: three octaves drawn out along the river, each turned from the last, in a bent domain.
  vec2 q = vec2(u + 26.0 * (layer_noise(vec2(u / 34.0 + 1.7, v0 / 30.0 + 0.003 * t)) - 0.5),
                v0 + 22.0 * (layer_noise(vec2(u / 30.0 + 8.2, v0 / 24.0 + 5.1 - 0.002 * t)) - 0.5) + 0.22 * u);
  float wisp = 0.55 * layer_noise(vec2(q.x / 30.0, q.y / 13.0 + 3.0)) +
               0.30 * layer_noise(vec2((0.9 * q.x + 1.3 * q.y) / 17.0 + 5.0, (q.y - 0.25 * q.x) / 8.5)) +
               0.15 * mix(layer_noise(vec2((q.x - 1.6 * q.y) / 9.0 + 2.0, (q.y + 0.3 * q.x) / 5.0 + 9.0)), 0.5,
                          smoothstep(1.2, 4.0, px));
  wisp = smoothstep(0.24, 0.74, wisp);
  float ray = 0.6 * layer_noise(vec2(u / 9.0 + 9.6 * n1 + 0.015 * t, v0 / 90.0 + 1.0)) +
              0.4 * mix(layer_noise(vec2(u / 3.4 + 7.0 + 5.0 * n0 - 0.02 * t, v0 / 70.0 + 3.0)), 0.5,
                        smoothstep(0.8, 2.7, 150.0 * rd_px / across));
  ray = smoothstep(0.2, 0.8, ray);
  // The far curtain, in parts of the sky only.
  float curtain = 0.5 * smoothstep(0.45, 0.8, strength);
  if (curtain > 0.0) curtain *= smoothstep(0.25, 0.6, layer_noise(vec2(u / 60.0 + 31.0, 0.002 * t + 8.0)));
  float far = 246.0 + 16.0 * sin(3.3 * th + 0.4) + 26.0 * n1 + 14.0 * sin(9.0 * th + 3.0 * n0);
  float activity = aurora_lull(t);
#ifndef STEADY_AURORA
  float lively = aurora_lively(strength);
  // Broad travelling light and pulses, shared by the whole column.
  vec2 at = axis * (sqrt(b * b + 108.0 * (12742.0 + 108.0)) - b);
  if (lively > 0.0) activity *= 1.0 + 0.65 * lively * aurora_surge(at.x, 0.0, t);
  if (storm > 0.0) activity *= 1.0 + 0.24 * storm * (aurora_pulse(at, t) - 0.5);
#endif
  // Sharper below (beyond the middle), dissolving slowly above it.
  float beyond = 7.0 + 5.0 * knot, before = 15.0 + 14.0 * knot;
  float violet = kViolet * smoothstep(0.15, 0.85, strength), red = 0.05 * smoothstep(0.6, 1.0, strength);
  float fall = 1.0 / mix(13.0, 21.0, ray), far_fall = 1.0 / mix(12.0, 24.0, ray);
  float h0 = 100.0;
  vec3 sum = vec3(0.0);
  for (int i = 0; i < kSteps; ++i) {
    float f = float(i + 1) / float(kSteps);
    float h1 = 100.0 + 95.0 * f * (0.45 + 0.55 * f);
    float d1 = sqrt(b * b + h1 * (12742.0 + h1)) - b;
    float h = 0.5 * (h0 + h1), r = across * 0.5 * (d0 + d1), ds = d1 - d0;
    h0 = h1;
    d0 = d1;
    // Each band is widened by the step's own length, so a step does not miss a thin one.
    float spread = across * ds * across * ds / 12.0;
    float v = r - middle, side = v > 0.0 ? beyond : before;
    float body = exp(-0.5 * v * v / (side * side + spread));
    float edge = clamp(body - kErode * (1.0 - body) * (1.0 - wisp) - 0.06, 0.0, 1.0);
    float river = edge * mix(0.3, 1.0, wisp) * (0.75 + 0.9 * knot);
    float fv = r - far, fw = 25.0 + spread;
    float rays = curtain * exp(-0.5 * fv * fv / fw) * 5.0 / sqrt(fw) * mix(0.35, 1.2, ray);
    // Oxygen's green at the foot, nitrogen's violet over it, a breath of oxygen's red over both. They overlap and add.
    float green = smoothstep(100.0, 107.0, h) * (river * exp(-max(h - 108.0, 0.0) * fall) * mix(0.8, 1.1, ray) +
                                                 rays * exp(-max(h - 107.0, 0.0) * far_fall));
    float high = river * (0.5 + 0.7 * ray) + rays * 1.3 * ray;
    float blue = violet * smoothstep(108.0, 138.0, h) * exp(-max(h - 136.0, 0.0) / 24.0) * high;
    float top = red * smoothstep(125.0, 175.0, h) * high;
    float pink = 0.3 * storm * smoothstep(0.55, 1.1, river) * smoothstep(100.0, 102.0, h) * (1.0 - smoothstep(102.0, 107.0, h));
    sum += (vec3(0.30, 1.0, 0.38) * green + vec3(0.36, 0.30, 0.95) * blue + vec3(0.75, 0.12, 0.18) * top +
            vec3(0.95, 0.30, 0.62) * pink) * (ds * (1.0 - smoothstep(160.0, 195.0, h)));
  }
  float air = 1.0 / rd.y - 1.0;
  vec3 through = exp(-vec3(0.05, 0.09, 0.22) - vec3(0.16, 0.22, 0.32) * air);
  sum *= kGain * strength * activity * ends;
  // The brightest parts pale, as to an eye or a camera; one shoulder on the brightest channel keeps the hue.
  float peak = max(sum.r, max(sum.g, sum.b));
  sum = mix(sum, vec3(peak), 0.14 * (1.0 - folded) + 0.34 * smoothstep(0.6, 2.2, peak));
  float shoulder = peak > 0.001 ? (1.0 - exp(-peak)) / peak : 1.0 - 0.5 * peak;
  return through * clear * 1.1 * shoulder * sum;
}
#else
vec3 aurora(vec3 rd, float strength) {
  const int kSteps = 40;
  const float kEarth = 6371.0;
  float t = eye.w, b = kEarth * rd.y;
  float h0 = 92.0, d0 = sqrt(b * b + h0 * (2.0 * kEarth + h0)) - b;
  // Nothing can be seen where the bands, at most 290 km from their middles (the folds and the veil), are not reached.
#ifndef STEADY_AURORA
  float lively = aurora_lively(strength), pulsing = smoothstep(0.5, 1.0, strength);
  // The clock starts again each hour: the light is down for that moment, so the jump is not seen.
  float lull = smoothstep(0.0, 15.0, t) * (1.0 - smoothstep(3585.0, 3600.0, t));
#endif
  float north = mix(300.0, 40.0, strength), end = rd.z * (sqrt(b * b + 355.0 * (2.0 * kEarth + 355.0)) - b) + 51.0;
  float low = north - 400.0, top = north + 385.0;
  if (max(rd.z * d0, end) < low || min(rd.z * d0, end) > top) return vec3(0.0);
  vec2 q0 = vec2(0.0);
  bool kept = false;
  vec3 sum = vec3(0.0);
  for (int i = 0; i < kSteps; ++i) {
    float h1 = 92.0 + 260.0 * pow(float(i + 1) / float(kSteps), 1.7);
    float d1 = sqrt(b * b + h1 * (2.0 * kEarth + h1)) - b;
    float z0 = rd.z * d0, z1 = rd.z * d1;
    if (max(z0, z1) + 51.0 < low || min(z0, z1) > top) {
      h0 = h1;
      d0 = d1;
      kept = false;
      continue;
    }
    if (!kept) q0 = aurora_place(rd, d0, h0, d1 - d0, strength, t);
    kept = true;
    vec2 q1 = aurora_place(rd, d1, h1, d1 - d0, strength, t);
    float dv = q1.y - q0.y;
    if (abs(dv) < 0.05) dv = 0.05;
    float du = abs(q1.x - q0.x), per_km = (d1 - d0) / abs(dv);
    float fine = 1.0 / (1.0 + pow(du / 2.0, 4.0)), broad = 1.0 / (1.0 + pow(du / 5.6, 4.0));  // no rays finer than the step
    for (int k = 0; k < 3; ++k) {
      float n = float(k);
      float y = north + (k == 0 ? 0.0 : k == 1 ? 95.0 : -110.0);
      float r = k == 0 ? 14.0 - 7.0 * strength : k == 1 ? 16.0 - 5.0 * strength : 18.0 - 5.0 * strength;
      // The band's light is summed over the step exactly, so a step wider than the band leaves no stripes.
      float v0 = q0.y - y, v1 = v0 + dv;
      float veil = aurora_share(v0, v1, 60.0) * per_km;
      if (veil < 0.0005) continue;
      float core = aurora_share(v0, v1, r) * per_km;
      float at = aurora_middle(v0, v1, r);
      float h = mix(h0, h1, at), u = mix(q0.x, q1.x, at);
      float cover = smoothstep(0.30 - 0.22 * strength, 0.72 - 0.22 * strength, vnoise(vec2(u / 170.0 + n * 5.1 + t * 0.004, n * 3.3 + 1.7)));
      float foot = 104.0 + 9.0 * vnoise(vec2(u / 60.0, n + 8.5));
      float up = h - foot, veil_up = mix(h0, h1, aurora_middle(v0, v1, 60.0)) - foot;
      float ray = 0.5, run = 1.0;
#ifndef STEADY_AURORA
      float surge = lively > 0.0 ? lively * aurora_surge(u, n, t) : 0.0;
      cover = mix(cover, 1.0, 0.7 * surge);
      run += 2.0 * lively;
#endif
      if (core > 0.0)
        ray = smoothstep(0.15, 0.85, 0.5 + (vnoise(vec2(u / 3.2 + t * 0.25 * run, n + 0.5)) - 0.5) * 0.5 * fine +
                                         (vnoise(vec2(u / 9.0 - t * 0.12 * run, n + 4.5)) - 0.5) * 0.5 * broad);
      float green = smoothstep(-7.0, 6.0, up) * exp(-max(up - 4.0, 0.0) / (13.0 + 16.0 * ray));
      float violet = smoothstep(5.0, 45.0, up) * exp(-max(up - 45.0, 0.0) / (50.0 + 45.0 * ray));
      float veil_green = smoothstep(-7.0, 6.0, veil_up) * exp(-max(veil_up - 4.0, 0.0) / 21.0);
      float veil_violet = smoothstep(5.0, 45.0, veil_up) * exp(-max(veil_up - 45.0, 0.0) / 72.5);
      vec3 high = mix(vec3(0.42, 0.14, 0.74), vec3(0.68, 0.14, 0.50), vnoise(vec2(u / 260.0 + 4.4, n + 2.2)));
      float much = k == 0 ? 1.0 : k == 1 ? 0.6 : 0.45;
#ifndef STEADY_AURORA
      much *= 1.0 - 0.35 * lively + 1.9 * surge;
      // In a surge the light reaches higher and gets a pink edge under the green; a strong one has red over all of it.
      violet *= 1.0 + surge;
      high = mix(high, vec3(0.95, 0.10, 0.16), 0.6 * lively * lively * smoothstep(70.0, 150.0, up));
      sum += vec3(0.95, 0.30, 0.62) * (0.8 * surge * smoothstep(-10.0, -6.0, up) * (1.0 - smoothstep(-5.0, 2.0, up)) * core * cover * much);
      if (k == 2 && pulsing > 0.0) {
        float seen = pulsing / (1.0 + (d1 - d0) * (d1 - d0) / 900.0);
        veil *= mix(1.0, 0.35 + 2.4 * aurora_pulse(vec2(u, q0.y), t), seen);
      }
#endif
      sum += (vec3(0.26, 1.0, 0.36) * green + high * (violet * (0.16 + 0.5 * ray * strength))) * (core * cover * much * (0.3 + 0.7 * ray)) +
             (vec3(0.16, 0.85, 0.45) * veil_green + high * (veil_violet * 0.35)) * (veil * (0.2 + 0.8 * cover) * much * 0.3);
    }
    h0 = h1;
    d0 = d1;
    q0 = q1;
  }
  return sum * exp(-vec3(0.05, 0.09, 0.22) / max(rd.y + 0.02, 0.03)) * (0.65 * (0.3 + 0.7 * strength))
#ifndef STEADY_AURORA
         * lull
#endif
      ;
}
#endif
#endif
#if !defined(NO_AURORA) && !defined(NO_AURORA_GLOW)
// Diffuse light from the northern sky, chosen full-moon scale and southward falloff.
vec3 aurora_cloud_light(vec3 rd, float night_amount) {
  float strength = wind_fog_b.w;
  float north = 0.625 + 0.375 * rd.z;
  return vec3(0.30, 1.0, 0.42) * (0.13 * strength * strength * north * night_amount * aurora_lull(eye.w));
}
#endif
vec3 sky_color(vec3 rd) {
  float rd_px = length(fwidth(rd));
#ifndef OLD_NIGHT_SKY
  vec3 ray_dx = dFdx(rd), ray_dy = dFdy(rd);
#endif
  float up = clamp(rd.y, 0.0, 1.0);
  vec3 sky = mix(low_haze(), horizon_color.rgb, smoothstep(0.0, 0.1, up));
  sky = mix(sky, mid_color.rgb, smoothstep(0.1, 0.5, up));
  sky = mix(sky, zenith_color.rgb, smoothstep(0.5, 1.0, up));
  float night_amount = sun_color.w;
  float sun_cos = dot(rd, normalize(sun_dir.xyz));
  if (phys.x > 0.5) {
    vec3 day_sky = g_phys_day.x >= 0.0 ? g_phys_day : phys_sky(normalize(vec3(rd.x, max(rd.y, 0.0), rd.z)), normalize(sun_dir.xyz));
//@ext sky.common_rest.1 begin
    // (Under the weather it greys as the palette does: toward the painted sky, which the palette's grey has made.)
    sky = mix(mix(day_sky, sky, layers.w * 0.75), sky, night_amount);
//@ext end
    sky += sun_color.rgb * sun_dir.w * 0.3 * pow(max(sun_cos, 0.0), 400.0) * g_sun_keep;
  } else {
    sky += sun_color.rgb * sun_dir.w * (0.18 * pow(max(sun_cos, 0.0), 8.0) + 0.6 * pow(max(sun_cos, 0.0), 400.0) * g_sun_keep);
  }
  float sun_edge = max(fwidth(sun_cos), 0.000006);
  float sun_disc = smoothstep(cos(radians(2.0)) - sun_edge, cos(radians(2.0)) + sun_edge, sun_cos);
  sky += sun_color.rgb * sun_disc * 6.0 * sun_dir.w * g_sun_keep;
  if (night_amount > 0.0) {
    float vis = smoothstep(0.02, 0.3, rd.y) * night_amount * night_amount;
#ifndef OLD_NIGHT_SKY
    vec3 star_light = vec3(0.0);
    if (vis > 0.0 && g_star_keep > 0.0) star_light = night_stars(rd, rd_px, ray_dx, ray_dy) * vis * g_star_keep;
    sky += star_light;
#else
    sky += stars(rd) * vis * g_star_keep;
#endif
#ifndef NO_AURORA
#ifdef NEAR_AURORA
    if (wind_fog_b.w > 0.0 && rd.y > 0.004) sky += aurora(rd, wind_fog_b.w) * smoothstep(0.004, 0.06, rd.y) * night_amount * night_amount;
#else
    if (wind_fog_b.w > 0.0 && rd.y > sin(radians(13.0))) sky += aurora(rd, wind_fog_b.w, rd_px) * night_amount * night_amount;  // chosen
#endif
#endif
#ifndef OLD_NIGHT_SKY
    vec3 md = normalize(night_moon.w >= 0.5 ? night_face.xyz : moon_dir.xyz);
#else
    vec3 md = normalize(moon_dir.xyz);
#endif
    float moon_cos = dot(rd, md);
    float edge = max(fwidth(moon_cos), 0.000004);
    float disc = smoothstep(cos(radians(1.5)) - edge, cos(radians(1.5)) + edge, moon_cos);
    vec3 moon_tex = vec3(0.0);
#ifndef OLD_NIGHT_SKY
    bool real_moon = night_moon.w >= 0.5 && textureSize(moonTex, 0).x > 1;
    float lit = real_moon ? clamp(0.5 - 0.5 * dot(md, normalize(sun_dir.xyz)), 0.0, 1.0) : 1.0;
    if (rd.y <= 0.0) disc = 0.0;
#endif
    if (disc > 0.0) {
      vec3 right = normalize(cross(abs(md.y) > 0.98 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0), md));
#ifndef OLD_NIGHT_SKY
      if (real_moon) right = normalize(cross(night_moon.xyz, md));
#endif
      vec3 top = cross(md, right);
      vec2 muv = vec2(dot(rd, right), dot(rd, top)) / sin(radians(1.5));
#ifndef OLD_NIGHT_SKY
      if (real_moon) moon_tex = night_lunar_surface(muv, right, top, md, rd_px);
      else
#endif
      moon_tex = lunar_surface(muv);
    }
#ifndef OLD_NIGHT_SKY
    // The atmosphere is in front of the Moon. Its dark side blocks the stars without drawing a grey face.
    if (real_moon) sky += disc * (moon_tex * (1.35 * night_amount) - star_light);
    else sky = mix(sky, moon_tex * 1.35, disc * night_amount);
    // Chosen: let the halo fall away towards a thin crescent without outlining the dark limb.
    sky += moon_color.rgb * (0.10 * pow(max(moon_cos, 0.0), 400.0) + 0.035 * pow(max(moon_cos, 0.0), 24.0)) * night_amount * lit * lit;
#else
    sky = mix(sky, moon_tex * 1.35, disc * night_amount);
    sky += moon_color.rgb * (0.10 * pow(max(moon_cos, 0.0), 400.0) + 0.035 * pow(max(moon_cos, 0.0), 24.0)) * night_amount;
#endif
  }
  g_open_sky = sky;
#if !defined(OLD_HIGH_CLOUDS) && !defined(OLD_CLOUD_LAYERS) && !defined(OLD_CIRRUS)
  // D655: D654's layers drawn anew: the cirrus as cirrus_at's plumes, the middle clouds round again, each lit by its
  // own height (layer_light).
  if (rd.y > 0.01 && moon_dir.w > 0.0 && eye.y < 10000.0) {
    float gap = 10000.0 - eye.y, veil = cloud_high.y, far = gap / rd.y;
    vec2 hit = eye.xz + rd.xz * far + drift.xy * 0.6;
    float c = cirrus_at(hit * 0.001, rd_px * far * 0.001 / sqrt(rd.y), moon_dir.w);
    // (The veil: a thin sheet over the share of the sky, the plumes faint in it.)
    if (veil > 0.0) {
      float there = smoothstep(cloud_high.w - 0.05, cloud_high.w + 0.09, texture(weatherTex, hit / 130000.0 + vec2(0.21, 0.67)).r);
      c = mix(c, there * (0.34 + 0.30 * c), veil);
    }
    c *= smoothstep(0.01, 0.15, rd.y) * smoothstep(0.0, 300.0, gap);
    if (c > 0.0) {
      // Ice throws the sun's light forward: bright toward the sun, faint away from it; its thick parts a little grey.
      float toward = max(sun_cos, 0.0);
      float broad = pow(toward, 4.0), tight = pow(toward, 24.0);
      vec3 lit = layer_light(10000.0, broad) * (0.82 + 0.28 * sun_dir.w + (0.25 * broad + 0.55 * tight) * max(sun_dir.w, 0.3));
      lit *= 1.0 - 0.22 * c * c * (1.0 - tight);
#ifndef OLD_NIGHT_HIGH_CLOUDS
      // D659: at night the moon's light on it, as on the low clouds, and forward through the ice round the moon; the
      // night sky's own without a moon. (A flat neutral grey before: brown beside the moonlit low clouds.)
      vec3 glow_dir = moon_dir.xyz;
#ifndef OLD_NIGHT_SKY
      if (night_moon.w >= 0.5) glow_dir = night_face.xyz;
#endif
      float by_moon = pow(max(dot(rd, normalize(glow_dir)), 0.0), 8.0);
      lit = max(lit, (moon_light.rgb * (0.65 + 1.2 * by_moon) + mid_color.rgb * 0.8) * night_amount);
#if !defined(NO_AURORA) && !defined(NO_AURORA_GLOW)
      if (wind_fog_b.w > 0.0) lit += 0.65 * aurora_cloud_light(rd, night_amount);
#endif
#else
      lit = max(lit, vec3(0.07) * night_amount);
#endif
      // A sun dog in a plume 22 degrees to either side of a low sun, red toward it; the veil's whole ring, fainter.
      vec3 s = normalize(sun_dir.xyz);
      if (sun_dir.w > 0.0 && sun_cos > 0.85 && sun_cos < 0.97) {
        vec3 ring = (degrees(acos(sun_cos)) - vec3(21.7, 22.3, 23.0)) / vec3(0.6, 0.7, 1.0);
        ring = exp(-ring * ring);
        float level_with = degrees(asin(clamp(rd.y, -1.0, 1.0)) - asin(clamp(s.y, -1.0, 1.0))) / 1.6;
        float dog = exp(-level_with * level_with) * (1.0 - smoothstep(0.5, 0.8, s.y));
        lit += ring * lit * sun_dir.w * (0.45 * dog + 0.16 * veil);
      }
      sky = mix(sky, lit * mix(1.0, layers.y, 0.5), c * 0.86);
    }
  }
  if (rd.y > 0.01 && layers.x > 0.0 && eye.y < 5000.0) {
    float gap = 5000.0 - eye.y, sheet = cloud_high.x;
    vec2 hit = eye.xz + rd.xz * (gap / rd.y) + drift.xy * 0.35;
    float there = smoothstep(cloud_high.z - 0.05, cloud_high.z + 0.07, texture(weatherTex, hit / 60000.0 + vec2(0.13, 0.57)).g);
    float c = there * smoothstep(0.01, 0.12, rd.y) * smoothstep(0.0, 300.0, gap);
    if (c > 0.0) {
      // (Bent by smooth noise: by the map itself, D654, the heaps were drawn out into streaks.)
      vec2 at = hit + (vec2(layer_noise(hit / 8000.0 + 3.7), layer_noise(hit / 8000.0 + 17.3)) - 0.5) * 5000.0;
      mat2 turn = mat2(0.7986, 0.6018, -0.6018, 0.7986);
      vec2 near_at = turn * at;
      // (Far off, where a pixel covers more than the small heaps, their mean: they sparkled low over the horizon.)
      float soft = smoothstep(40.0, 220.0, rd_px * gap / (rd.y * sqrt(rd.y)));
      float small = mix(texture(weatherTex, near_at / 2300.0 + 0.41).g, 0.49, soft);
      float cells = texture(weatherTex, at / 7300.0).r * 0.55 + small * 0.45;
      vec2 to_sun = normalize(sun_dir.xz + vec2(1e-4));
      float lit = mix(texture(weatherTex, (near_at - turn * to_sun * 130.0) / 2300.0 + 0.41).g, 0.49, soft);
      float shade = clamp(0.6 + (small - lit) * 2.5, 0.25, 1.0);
      float bands = smoothstep(0.3, 0.6, texture(weatherTex, vec2(dot(hit, vec2(0.8, 0.6)) / 34000.0, dot(hit, vec2(-0.6, 0.8)) / 15000.0)).r);
      c *= mix(smoothstep(0.40, 0.53, cells) * 0.85, 0.74 + 0.22 * bands, sheet);
      shade = mix(shade, 0.62 - 0.3 * bands, sheet);
      float round_sun = pow(max(sun_cos, 0.0), 40.0) * sun_dir.w;
      vec3 grey = mix(fog_color.rgb, mid_color.rgb, 0.5) * 0.9;
      vec3 top = layer_light(5000.0, pow(max(sun_cos, 0.0), 4.0)) * (0.80 + 0.30 * sun_dir.w + 0.5 * round_sun);
#ifndef OLD_NIGHT_HIGH_CLOUDS
      top = max(top, (moon_light.rgb * 0.75 + mid_color.rgb * 0.8) * night_amount);  // D659
#if !defined(NO_AURORA) && !defined(NO_AURORA_GLOW)
      if (wind_fog_b.w > 0.0) top += 0.75 * aurora_cloud_light(rd, night_amount);
#endif
#else
      top = max(top, vec3(0.08) * night_amount);
#endif
      sky = mix(sky, mix(grey, top, shade) * layers.y, c);
    }
  }
#elif !defined(OLD_HIGH_CLOUDS) && !defined(OLD_CLOUD_LAYERS)
  // D654: the high and the middle clouds, each of two kinds by the weather (sky.cpp, ws_cloud_layers): streaks of cirrus
  // or a thin veil 10 km up, small heaps in patches or a grey sheet 5 km up. Where a layer is follows the weather map
  // from the level its cover asks for, so the cover is the share of the sky it takes. The farther first; each fades over
  // the last 300 m to it.
  if (rd.y > 0.01 && moon_dir.w > 0.0 && eye.y < 10000.0) {
    float gap = 10000.0 - eye.y, veil = cloud_high.y;
    vec2 hit = eye.xz + rd.xz * (gap / rd.y) + drift.xy * 0.6;
    float there = smoothstep(cloud_high.w - 0.05, cloud_high.w + 0.09, texture(weatherTex, hit / 130000.0 + vec2(0.21, 0.67)).r);
    float c = there * smoothstep(0.01, 0.15, rd.y) * smoothstep(0.0, 300.0, gap);
    if (c > 0.0) {
      // The streaks lie along the upper wind, bent by a slow swirl, finer ones in them.
      vec2 bend = texture(weatherTex, hit / 46000.0 + vec2(0.83, 0.11)).rg - 0.45;
      vec2 at = hit + bend * 9000.0;
      vec2 along = vec2(-0.97063, -0.24054);
      vec2 cuv = vec2(dot(at, along) / 52000.0, dot(at, vec2(-along.y, along.x)) / 11000.0);
      float n = texture(weatherTex, cuv).r * 0.6 + texture(weatherTex, cuv * vec2(2.3, 4.1) + 0.31).r * 0.4;
      float streaks = smoothstep(0.34, 0.62, n);
      c *= mix(streaks * 0.65, 0.30 + 0.28 * streaks, veil);
      // (Ice lets the sun through and gathers its light round it.)
      float round_sun = pow(max(dot(rd, normalize(sun_dir.xyz)), 0.0), 24.0) * sun_dir.w;
      vec3 lit = high_cloud_light(10000.0) * (0.8 + 0.3 * sun_dir.w + 0.5 * round_sun) * (1.0 - 0.93 * night_amount);
      sky = mix(sky, lit * mix(1.0, layers.y, 0.5), c);
    }
  }
  if (rd.y > 0.01 && layers.x > 0.0 && eye.y < 5000.0) {
    float gap = 5000.0 - eye.y, sheet = cloud_high.x;
    vec2 hit = eye.xz + rd.xz * (gap / rd.y) + drift.xy * 0.35;
    float there = smoothstep(cloud_high.z - 0.05, cloud_high.z + 0.07, texture(weatherTex, hit / 60000.0 + vec2(0.13, 0.57)).g);
    float c = there * smoothstep(0.01, 0.12, rd.y) * smoothstep(0.0, 300.0, gap);
    if (c > 0.0) {
      // (The small heaps' reads turned against each other and bent by a broad one, or the map's tile repeated in rows
      // toward the horizon, run sky_b.)
      vec2 at = hit + (texture(weatherTex, hit / 21000.0 + vec2(0.37, 0.91)).rg - 0.45) * 5000.0;
      mat2 turn = mat2(0.7986, 0.6018, -0.6018, 0.7986);
      vec2 near_at = turn * at;
      float small = texture(weatherTex, near_at / 2300.0 + 0.41).g;
      float cells = texture(weatherTex, at / 7300.0).r * 0.55 + small * 0.45;
      vec2 to_sun = normalize(sun_dir.xz + vec2(1e-4));
      float lit = texture(weatherTex, (near_at - turn * to_sun * 130.0) / 2300.0 + 0.41).g;
      float shade = clamp(0.6 + (small - lit) * 2.5, 0.25, 1.0);
      // The sheet: nearly whole, thicker and thinner in broad soft bands.
      float bands = smoothstep(0.3, 0.6, texture(weatherTex, vec2(dot(hit, vec2(0.8, 0.6)) / 34000.0, dot(hit, vec2(-0.6, 0.8)) / 15000.0)).r);
      c *= mix(smoothstep(0.40, 0.53, cells) * 0.85, 0.74 + 0.22 * bands, sheet);
      shade = mix(shade, 0.62 - 0.3 * bands, sheet);
      float round_sun = pow(max(dot(rd, normalize(sun_dir.xyz)), 0.0), 40.0) * sun_dir.w;
      vec3 grey = mix(fog_color.rgb, mid_color.rgb, 0.5) * 0.9;
      vec3 top = high_cloud_light(5000.0) * (0.75 + 0.35 * sun_dir.w + 0.5 * round_sun) * (1.0 - 0.92 * night_amount);
      sky = mix(sky, mix(grey, top, shade) * layers.y, c);
    }
  }
#elif !defined(OLD_HIGH_CLOUDS)
  // D651: Draw the farther layer first. Fade each away over the last 300 m.
  float cirrus = moon_dir.w;
  if (rd.y > 0.01 && cirrus > 0.0 && eye.y < 10000.0) {
    float gap = 10000.0 - eye.y;
    vec2 hit = eye.xz + rd.xz * (gap / rd.y) + drift.xy * 0.6;
    vec2 along = normalize(vec2(-0.97, -0.24));
    vec2 cuv = vec2(dot(hit, along) / 60000.0, dot(hit, vec2(-along.y, along.x)) / 9000.0);
    float n = texture(weatherTex, cuv).r * 0.65 + texture(weatherTex, cuv * 3.7 + 0.31).r * 0.35;
    float c = smoothstep(1.0 - cirrus, 1.0 - cirrus + 0.35, n);
    c *= smoothstep(0.01, 0.15, rd.y) * smoothstep(0.0, 300.0, gap);
    if (c > 0.0) {
      vec3 lit = high_cloud_light(10000.0) * (0.8 + 0.3 * sun_dir.w) * (1.0 - 0.93 * night_amount);
      sky = mix(sky, lit, c * 0.55);
    }
  }
  if (rd.y > 0.01 && layers.x > 0.0 && eye.y < 5000.0) {
    float gap = 5000.0 - eye.y;
    vec2 hit = eye.xz + rd.xz * (gap / rd.y) + drift.xy * 0.35;
    float clump = smoothstep(0.35, 0.75, texture(weatherTex, hit / 26000.0 + 0.13).g);
    float cells = texture(weatherTex, hit / 2400.0).r * 0.55 + texture(weatherTex, hit / 700.0 + 0.41).g * 0.45;
    float c = smoothstep(1.0 - layers.x, 1.0 - layers.x + 0.18, cells) * clump;
    vec2 to_sun = normalize(sun_dir.xz + vec2(1e-4));
    float lit = texture(weatherTex, (hit - to_sun * 60.0) / 700.0 + 0.41).g;
    float shade = clamp(0.55 + (cells - lit) * 3.0, 0.25, 1.0);
    c *= smoothstep(0.01, 0.12, rd.y) * smoothstep(0.0, 300.0, gap);
    if (c > 0.0) {
      vec3 grey = mix(fog_color.rgb, mid_color.rgb, 0.5) * 0.9;
      vec3 top = high_cloud_light(5000.0) * (0.75 + 0.35 * sun_dir.w) * (1.0 - 0.92 * night_amount);
      sky = mix(sky, mix(grey, top, shade) * layers.y, c * 0.85);
    }
  }
#else
  // D211: altocumulus, a mid-level layer 5 km up (the user, 19 Nov 2026: "Clouds should be able to form on multiple
  // altitude layers, including cirrus high above"): small rounded cells in patches (two of the weather map's scales),
  // drifting slower than the low clouds, their tops lit toward the sun, grey beneath.
  if (rd.y > 0.01 && layers.x > 0.0) {
    vec2 hit = rd.xz / rd.y * 5000.0 + drift.xy * 0.35;
    float clump = smoothstep(0.35, 0.75, texture(weatherTex, hit / 26000.0 + 0.13).g);
    float cells = texture(weatherTex, hit / 2400.0).r * 0.55 + texture(weatherTex, hit / 700.0 + 0.41).g * 0.45;
    float c = smoothstep(1.0 - layers.x, 1.0 - layers.x + 0.18, cells) * clump;
    vec2 to_sun = normalize(sun_dir.xz + vec2(1e-4));
    float lit = texture(weatherTex, (hit - to_sun * 60.0) / 700.0 + 0.41).g;
    float shade = clamp(0.55 + (cells - lit) * 3.0, 0.25, 1.0);
    c *= smoothstep(0.01, 0.12, rd.y);
    vec3 grey = mix(fog_color.rgb, mid_color.rgb, 0.5) * 0.9;
    vec3 top = vec3(1.0) * (0.75 + 0.35 * sun_dir.w) * (1.0 - 0.92 * night_amount);
    sky = mix(sky, mix(grey, top, shade) * layers.y, c * 0.85);
  }
#endif
  // D212: the hurricane's wall seen from outside it: the low layer's own clouds fade into the horizon's haze a few
  // degrees up, so a storm a few kilometres off did not show. Toward the storm, over the angle its dense part takes,
  // its towers at the eyewall (3 km tall as it forms, 10 km at full strength; the anvil's flat top): dark blue-grey
  // in the sky's own colours, the top lit, the foot in the haze. Only while the eye is outside the dense part.
  // A thunderstorm's only since D234: a hurricane's deck is drawn by the clouds themselves now, low and wide, and this
  // dome painted behind it showed under the deck's middle as dark blocks of streaks (runs st_final_storm, rp_a; with
  // the far rain shafts off, run rp_b, the same; gone without it, run d234v).
  if (storm_b.z > 0.5 && storm_b.z < 1.5 && rd.y > -0.02) {
    vec2 to = storm_a.xy - eye.xz;
    float dist = length(to);
    float dense = storm_a.w * 0.75;
    if (dist > dense * 0.9) {
      float edge = max(dist - 1.1 * storm_a.z, 400.0);  // to the eyewall, where the towers stand (D226: 1.8 eyes before)
      vec2 dir = normalize(rd.xz + vec2(1e-5));
      float off = acos(clamp(dot(dir, to / dist), -1.0, 1.0));
      float span = asin(clamp(dense / dist, 0.0, 1.0));
      float across = off / max(span, 1e-3);
      if (across < 1.0) {
        float az = atan(dir.y, dir.x);
        // Its towers 0.6 km tall as the storm forms, 2 km at full strength (D213: 3 and 10 km before, too large for the
        // game's levels); an anvil's broad flat top.
        float tall = 600.0 + 1400.0 * smoothstep(0.25, 1.0, storm_b.x * smoothstep(0.0, 1.0, 1.0 - dist / (4.0 * storm_a.w)));
        float top = atan(tall / edge) * sqrt(max(1.0 - pow(across, 4.0), 0.0));
        top *= 0.75 + 0.25 * texture(weatherTex, vec2(az * 3.0, 0.37)).r + 0.15 * texture(weatherTex, vec2(az * 17.0, 0.71)).g;
        float el = asin(clamp(rd.y, -1.0, 1.0));
        if (el < top) {
          float h = clamp(el / max(top, 1e-3), 0.0, 1.0);
          // Billows: the weather map at two scales, alike across and up (stretched up it streaked like a curtain).
          float body = texture(weatherTex, vec2(az, el) * 5.0 + 0.1).r * 0.6 + texture(weatherTex, vec2(az, el) * 15.0 + 0.37).g * 0.4;
          // In the sky's own colours: a dark blue-grey body, its top lit near the horizon's brightness.
          vec3 base = mix(fog_color.rgb, horizon_color.rgb, 0.5);
          vec3 dark = base * mix(0.32, 0.5, body) * vec3(0.85, 0.92, 1.05);
          vec3 lit = horizon_color.rgb * 1.05;
          vec3 wall = mix(dark, lit, smoothstep(0.75, 1.0, h) * (0.4 + 0.6 * body));
          // (D225: its foot a curtain of rain, not a flat slab: falling streaks, lighter and hazier toward the horizon,
          // so under a near deck, where only its lowest degrees show, it reads as rain beyond, run stypec1.)
          float shafts = texture(weatherTex, vec2(az * 24.0, el * 1.5 + 0.13)).r;
          float foot = 1.0 - smoothstep(0.0, 0.08, el);
          wall = mix(wall, mix(fog_color.rgb, base * 0.6, 0.35 + 0.4 * shafts), foot * 0.75);
          wall *= 1.0 - 0.9 * night_amount;
          // (D225: its sides fade over 40% of its width, 15% before; and it shows only out from under the storm, from
          // its rain shield's edge: under the shield's deck only a strip of it showed at the horizon, a flat dark slab
          // with hard ends, run stypeb0.)
#ifndef OLD_STORM_EDGE
          float amount = storm_b.x * (1.0 - smoothstep(0.6, 1.0, across)) * (1.0 - smoothstep(top * 0.93, max(top, 1e-6), el));
#else
          float amount = storm_b.x * smoothstep(1.0, 0.6, across) * smoothstep(top, top * 0.93, el);
#endif
          // (D226: none from near the cloud base up: drawn as from the ground, it stood from a plane over the clouds
          // as a dark slab out of the deck, run hurrup_a; up there the clouds below show the storm themselves.)
          float base_h = cloud.z * max(misc.z, 1e-3);
          amount *= 1.0 - smoothstep(base_h * 0.7, base_h * 1.05, eye_world.y - eye_world.w);
          float haze = 1.0 - exp(-edge / 30000.0);
          sky = mix(sky, mix(wall, fog_color.rgb, haze * 0.8), amount * smoothstep(storm_a.w * 0.95, storm_a.w * 1.35, dist));
        }
      }
    }
  }
#ifdef OLD_HIGH_CLOUDS  // (D651: drawn before the nearer layers now, above)
  // Cirrus: the ray to a plane 10 km up, the weather map stretched along the upper wind into streaks.
  float cirrus = moon_dir.w;
  if (rd.y > 0.01 && cirrus > 0.0) {
    vec2 hit = rd.xz / rd.y * 10000.0 + drift.xy * 0.6;
    vec2 along = normalize(vec2(-0.97, -0.24));
    vec2 cuv = vec2(dot(hit, along) / 60000.0, dot(hit, vec2(-along.y, along.x)) / 9000.0);
    float n = texture(weatherTex, cuv).r * 0.65 + texture(weatherTex, cuv * 3.7 + 0.31).r * 0.35;
    float c = smoothstep(1.0 - cirrus, 1.0 - cirrus + 0.35, n);
    c *= smoothstep(0.01, 0.15, rd.y);
    sky = mix(sky, vec3(1.0) * (0.8 + 0.3 * sun_dir.w) * (1.0 - 0.93 * night_amount), c * 0.55);
  }
#endif
  return sky;
}
