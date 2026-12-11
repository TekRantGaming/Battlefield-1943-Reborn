// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/froxel.glsl: BF1943 NativeXRenderer sky.cpp's kFroxelCS (with vulkan/sky/froxel_cs.head.glsl, vulkan/sky/froxel_cs.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.
// Lines "//@ext <name>" are extension points: the program's own pieces go there when it embeds the file
// (cmake/embed_glsl.cmake). With none given, a lone line is left out and a "//@ext <name> begin" ... "//@ext end"
// block keeps its lines, WeatherSphere's own (a piece for the point takes the whole block's place).

vec3 FroxelRay(vec2 uv) {  // (as kFogShared's ViewRay: the world at the view depth w is the eye + w * the ray)
  vec3 c = vec3(uv * to_ndc.xy + to_ndc.zw, 1.0);
  return vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c));
}
// D296: (as kSkyPS's air_through and air_many, D288: keep in step) what the air lets through from a height h toward a
// direction mu (its cosine with the way up), and the light scattered more than once there by the sun's height mu_s.
const float kAirRg = 6360000.0, kAirRt = 6460000.0, kAirTopH = 100000.0, kAirHH = 1132254.4;
vec3 AirThroughAt(float h, float mu) {
  h = clamp(h, 0.0, kAirTopH);
  float r = kAirRg + h, rho2 = h * (2.0 * kAirRg + h);
  if (mu < 0.0 && r * r * mu * mu > rho2) return vec3(0.0);
  float rho = sqrt(rho2);
  float d = max(-r * mu + sqrt(max(r * r * mu * mu + (kAirTopH - h) * (kAirRt + r), 0.0)), 0.0);
  float d_min = kAirTopH - h, d_max = rho + kAirHH;
  vec2 f = clamp(vec2((d - d_min) / max(d_max - d_min, 1.0), rho / kAirHH), 0.0, 1.0);
  vec3 t = textureLod(airThroughTex, (f * vec2(255.0, 63.0) + 0.5) / vec2(256.0, 64.0), 0.0).rgb;
  return pow(clamp(t, vec3(0.0), vec3(1.0)), vec3(max(phys.w, 0.0)));
}
vec3 AirManyAt(float h, float mu_s) {
  mu_s = clamp(mu_s, -1.0, 1.0);
  vec2 f = vec2(0.5 + 0.5 * sign(mu_s) * sqrt(abs(mu_s)), clamp(h / kAirTopH, 0.0, 1.0));
  return max(textureLod(airManyTex, (f * vec2(63.0, 31.0) + 0.5) / vec2(64.0, 32.0), 0.0).rgb, vec3(0.0)) * (1.0 / 1024.0);
}
// D296: the sky at the horizon this way (rd), as the sky pass draws it (sky_color at a height of 0: the table's lowest
// row mixed with the painted horizon under the weather and by night; the painted sky's glows without the table).
vec3 AirHorizon(vec3 rd) {
  vec3 painted = mix(horizon_color.rgb * 1.06, fog_color.rgb, 1.0 - exp(-fog_a.x * 1500.0));  // (kCommon's low_haze)
  vec2 sf = dot(sun_dir.xz, sun_dir.xz) > 1e-8 ? normalize(sun_dir.xz) : vec2(1.0, 0.0);
  vec2 fl = dot(rd.xz, rd.xz) > 1e-10 ? normalize(rd.xz) : sf;
  float night = clamp(sun_color.w, 0.0, 1.0);
  vec2 mf = dot(moon_dir.xz, moon_dir.xz) > 1e-8 ? normalize(moon_dir.xz) : sf;
  float mc = max(dot(fl, mf), 0.0) * length(normalize(moon_dir.xyz).xz);
  vec3 moon = moon_color.rgb * (0.10 * pow(mc, 400.0) + 0.035 * pow(mc, 24.0)) * night;
  if (phys.x > 0.5 && air_b.w > 0.5) {
    float f = acos(clamp(dot(fl, sf), -1.0, 1.0)) / 3.14159265;
    vec3 day = textureLod(skyTableTex, vec2((f * 191.0 + 0.5) / 192.0, 0.5 / 128.0), 0.0).rgb;
    if (any(isnan(day)) || any(isinf(day))) day = painted;
//@ext sky.froxel_cs.1 begin
    return mix(mix(max(day, vec3(0.0)), painted, layers.w * 0.75), painted, night) + moon;
//@ext end
  }
  float sc = max(dot(fl, sf), 0.0) * length(normalize(sun_dir.xyz).xz);
  return painted + sun_color.rgb * sun_dir.w * 0.18 * pow(sc, 8.0) + moon;
}
// D296: of the air's light this way, the share that is the sun's own (scattered once, toward rd), each colour.
vec3 AirSunShare(vec3 rd, float h) {
  vec3 s = normalize(sun_dir.xyz);
  if (sun_color.w >= 0.999 || s.y < -0.2) return vec3(0.0);
  float c = dot(rd, s);
  float ph_r = 0.0596831 * (1.0 + c * c);
  const float g = 0.8, g2 = 0.64;
  float ph_m = 0.1193662 * (1.0 - g2) * (1.0 + c * c) / ((2.0 + g2) * pow(1.0 + g2 - 2.0 * g * c, 1.5));
  vec3 sr = vec3(5.802e-6, 13.558e-6, 33.1e-6), sm = vec3(3.996e-6 * max(phys.y, 0.0));
  if (air_b.w < 0.5) return vec3(0.55) * smoothstep(-0.05, 0.1, s.y) * (1.0 - sun_color.w);  // (without the tables)
  vec3 one = (sr * ph_r + sm * ph_m) * AirThroughAt(h, s.y);
  vec3 many = (sr + sm) * AirManyAt(h, s.y);
  return clamp(one / max(one + many, vec3(1e-12)), 0.0, 1.0) * (1.0 - sun_color.w);
}
