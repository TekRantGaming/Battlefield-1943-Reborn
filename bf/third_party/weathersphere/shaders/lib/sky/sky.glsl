// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/sky.glsl: BF1943 NativeXRenderer sky.cpp's kSkyPS (with vulkan/sky/sky_ps.head.glsl, vulkan/sky/sky_ps.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.

// D277: the sky's table: across it the angle round from the sun (0 to 180 degrees: the sky is alike on both sides),
// up it the square root of the height's sine (more of its texels near the horizon, where the sky changes fastest).
const vec2 kSkyTable = vec2(192.0, 128.0);
vec2 sun_flat() {
  vec2 s = sun_dir.xz;
  return dot(s, s) > 1e-8 ? normalize(s) : vec2(1.0, 0.0);
}
// D288 (the user, 2 Dec 2026, of a list of techniques for the sky, the clouds and the weather: "Let's go down the whole
// suggested order"; its first: the atmosphere from tables): the sky's table was marched with six coarse steps toward
// the sun at each of its sixteen and a constant for the light scattered more than once. Two small tables now, drawn
// by this pass before the sky's (Sky::DrawSkyTable) whenever the haze or the air's depth toward a low sun has changed,
// after Hillaire 2020 ("A Scalable and Production Ready Sky and Atmosphere Rendering Technique"), written here:
//  - what the air lets through from a place to the top of the air (256 x 64: across it the direction, from straight
//    up to the horizon's, up it the height; 40 steps), laid out as Bruneton and Neyret 2008 lay theirs;
//  - the light scattered more than once (64 x 32: across it the sun's height, the square of a sine's root so a
//    quarter of the texels lie within six degrees of the horizon, where it falls a hundredfold; up it the place's):
//    the second scattering summed over 64 directions of 16 steps each (short near the place, where the haze is), the
//    ground's return in it (a third), and all the later ones taken as its series.
// The sky's table is then 24 steps, each with the sun's light from the first table and the rest from the second.
// With the view in 16 bit floats only; NXR_SKY_DEFINES=OLD_AIR: the march as before, without the tables.
const float kAirTop = PS_RT - PS_RG;
const float kAirH = 1132254.4;  // sqrt(PS_RT^2 - PS_RG^2)
const vec2 kAirThrough = vec2(256.0, 64.0), kAirMany = vec2(64.0, 32.0);
// (The second table stored this many times brighter: in a twilight it holds millionths, which a 16 bit float keeps
// only as denormals, to a few bits.)
const float kAirManyStored = 1024.0;
// What the air lets through from a height `h` (metres over the ground) toward a direction whose cosine with the
// way up is `mu`: nothing where the ground is in the way.
vec3 air_through(float h, float mu) {
  h = clamp(h, 0.0, kAirTop);
  float r = PS_RG + h, rho2 = h * (2.0 * PS_RG + h);
  if (mu < 0.0 && r * r * mu * mu > rho2) return vec3(0.0);
  float rho = sqrt(rho2);
  float d = max(-r * mu + sqrt(max(r * r * mu * mu + (kAirTop - h) * (PS_RT + r), 0.0)), 0.0);
  float d_min = kAirTop - h, d_max = rho + kAirH;
  vec2 f = clamp(vec2((d - d_min) / max(d_max - d_min, 1.0), rho / kAirH), 0.0, 1.0);
  vec3 t = textureLod(airThroughTex, (f * (kAirThrough - 1.0) + 0.5) / kAirThrough, 0.0).rgb;
  return pow(max(t, vec3(0.0)), vec3(phys.w));  // (D277: the air deeper toward a low sun)
}
// A height over the ground from the square of a place's distance from the planet's middle less the ground's.
float air_height(float over2) { return over2 / (sqrt(PS_RG * PS_RG + over2) + PS_RG); }
vec3 air_many(float h, float mu_s) {
  mu_s = clamp(mu_s, -1.0, 1.0);
  vec2 f = vec2(0.5 + 0.5 * sign(mu_s) * sqrt(abs(mu_s)), clamp(h / kAirTop, 0.0, 1.0));
  return textureLod(airManyTex, (f * (kAirMany - 1.0) + 0.5) / kAirMany, 0.0).rgb * (1.0 / kAirManyStored);
}
vec3 air_through_table(vec2 uv) {
  vec2 f = clamp((uv * kAirThrough - 0.5) / (kAirThrough - 1.0), 0.0, 1.0);
  float rho = kAirH * f.y, rho2 = rho * rho, h = air_height(rho2), r = PS_RG + h;
  float d_min = kAirTop - h, d_max = rho + kAirH, d = d_min + f.x * (d_max - d_min);
  float mu = d < 1.0 ? 1.0 : clamp((kAirH * kAirH - rho2 - d * d) / (2.0 * r * d), -1.0, 1.0);
  vec3 od = vec3(0.0);
  const int kSteps = 40;
  float dt = d / float(kSteps);
  for (int i = 0; i < kSteps; ++i) {
    float t = (float(i) + 0.5) * dt;
    od += ps_extinction(ps_air(air_height(max(rho2 + t * t + 2.0 * r * t * mu, 0.0)))) * dt;
  }
  return exp(-od);
}
vec3 air_many_table(vec2 uv) {
  vec2 f = clamp((uv * kAirMany - 0.5) / (kAirMany - 1.0), 0.0, 1.0);
  float across = f.x * 2.0 - 1.0, mu_s = across * abs(across);
  float h = max(f.y * kAirTop, 1.0), r = PS_RG + h, rho2 = h * (2.0 * PS_RG + h);
  vec3 sun = vec3(sqrt(max(1.0 - mu_s * mu_s, 0.0)), mu_s, 0.0);
  vec3 second = vec3(0.0), again = vec3(0.0);
  for (int k = 0; k < 64; ++k) {
    float mu = 1.0 - 2.0 * (float(k >> 3) + 0.5) / 8.0, turn = 6.2831853 * (float(k & 7) + 0.5) / 8.0;
    float flat_ = sqrt(max(1.0 - mu * mu, 0.0));
    vec3 dir = vec3(flat_ * cos(turn), mu, flat_ * sin(turn));
    // How far: to the ground if it is in the way, else to the top of the air.
    float b = r * mu, disc_g = b * b - rho2;
    bool ground = mu < 0.0 && disc_g > 0.0;
    float far = ground ? -b - sqrt(disc_g) : -b + sqrt(max(b * b + (kAirTop - h) * (PS_RT + r), 0.0));
    const int kSteps = 16;
    vec3 through = vec3(1.0);
    float t0 = 0.0;
    for (int i = 0; i < kSteps; ++i) {
      // (Steps by the square: the first of 16 a 256th of the way, so the haze's kilometre or two is not stepped over.)
      float q = float(i + 1) / float(kSteps), t1 = far * q * q, dt = t1 - t0, t = 0.5 * (t0 + t1);
      t0 = t1;
      float over2 = max(rho2 + t * t + 2.0 * r * t * mu, 0.0), ht = air_height(over2), rt = PS_RG + ht;
      // (The sun's cosine with the way up there: the place is the start's, moved t along dir.)
      float mu_here = clamp((r * mu_s + t * dot(dir, sun)) / rt, -1.0, 1.0);
      vec3 a = ps_air(ht);
      vec3 scat = vec3(5.802e-6, 13.558e-6, 33.1e-6) * a.x + vec3(3.996e-6) * (a.y * phys.y);
      vec3 ext = max(ps_extinction(a), vec3(1e-12));
      vec3 step_t = exp(-ext * dt);
      vec3 part = (vec3(1.0) - step_t) / ext;  // the step's own light, summed through its own thinning
      second += through * scat * air_through(ht, mu_here) * (0.0795775 * 0.015625) * part;
      again += through * scat * 0.015625 * part;
      through *= step_t;
    }
    if (ground) {
      float mu_g = clamp((r * mu_s + far * dot(dir, sun)) / PS_RG, -1.0, 1.0);
      second += through * air_through(0.0, mu_g) * max(mu_g, 0.0) * (0.3 / 3.14159265) * 0.015625;
    }
  }
  return second / max(vec3(1.0) - again, vec3(0.05)) * kAirManyStored;
}
vec3 air_sky(vec3 rd, vec3 s) {
  float h0 = max(eye.y, 2.0) + 20.0, r0 = PS_RG + h0, rho2 = h0 * (2.0 * PS_RG + h0);
  float mu = rd.y, mu_s0 = s.y, across = dot(rd, s);
  float len = -r0 * mu + sqrt(max(r0 * r0 * mu * mu + (kAirTop - h0) * (PS_RT + r0), 0.0));
  float ph_r = 0.0596831 * (1.0 + across * across);
  float g = 0.8, g2 = g * g;
  float ph_m = 0.1193662 * (1.0 - g2) * (1.0 + across * across) / ((2.0 + g2) * pow(1.0 + g2 - 2.0 * g * across, 1.5));
  vec3 light = vec3(0.0), through = vec3(1.0);
  float t0 = 0.0;
  for (int i = 0; i < 24; ++i) {
    float f = float(i + 1) / 24.0, t1 = len * f * f, dt = t1 - t0, t = 0.5 * (t0 + t1);
    float ht = air_height(max(rho2 + t * t + 2.0 * r0 * t * mu, 0.0)), rt = PS_RG + ht;
    float mu_here = clamp((r0 * mu_s0 + t * across) / rt, -1.0, 1.0);
    vec3 a = ps_air(ht);
    vec3 sr = vec3(5.802e-6, 13.558e-6, 33.1e-6) * a.x, sm = vec3(3.996e-6) * (a.y * phys.y);
    vec3 ext = max(ps_extinction(a), vec3(1e-12));
    vec3 step_t = exp(-ext * dt);
    vec3 in_s = (sr * ph_r + sm * ph_m) * air_through(ht, mu_here) + (sr + sm) * air_many(ht, mu_here);
    light += through * in_s * (vec3(1.0) - step_t) / ext;
    through *= step_t;
    t0 = t1;
  }
  vec3 x = light * AIR_SKY_SCALE;
  return x / (1.0 + 0.7 * x) * 1.15;
}
