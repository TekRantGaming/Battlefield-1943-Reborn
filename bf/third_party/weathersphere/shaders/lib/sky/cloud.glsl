// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// lib/sky/cloud.glsl: BF1943 NativeXRenderer sky.cpp's kCloudPS (with vulkan/sky/cloud_ps.glsl):
// functions only (no bindings, no main); they read the constant block's fields and the textures the
// entry binds by name.


float hg(float cos_t, float g) {
  float g2 = g * g;
  return (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * cos_t, 1.5));
}
float ign(vec2 px) { return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715)))); }
// D272: how far toward the light the march's j-th light step reads (the layer's m).
float light_step_at(int j) { return j <= 0 ? 0.0 : j == 1 ? 25.0 : j == 2 ? 70.0 : j == 3 ? 150.0 : j == 4 ? 290.0 : 480.0; }
// D292: the clouds' light cache (Sky::DrawCloudLight, kCloudLightCS): how much cloud lies toward the light from `from`
// m along it on to the cache's top, in `od` (as the march sums it: density times metres); returned, how much of it is
// to be taken (1 within its reach, 0 out of it: the march's own steps there). Its columns are the light's ways down
// from the cache's top (the layer's top) at a slant of 7 degrees at the least, as the shadow map's are; a texel holds
// what lies over its height along its column. Where a point's column entered gives the texel across, its height (the
// point `from` toward the light) the slice. The near volume where it reaches, giving way to the far one, coarser,
// round it.
#ifndef CLOUD_LIGHT_NEAR
#define CLOUD_LIGHT_NEAR 2
#endif
// (Read 60 m further on than the last near step, that step's density standing for those 60 m: read at once past the
// step, a lit side's cache texels took in the cloud under its surface, and the sunlit sides were darker, at 17:10 the
// brightest hundredth of the sky by 7%, runs lc_d_45_1710, lc_e_s0; so, as before, lc_e_b60. CLOUD_LIGHT_BIAS.)
#ifndef CLOUD_LIGHT_BIAS
#define CLOUD_LIGHT_BIAS 60.0
#endif
float CloudLightRead(vec3 p, vec3 ls, float from, out float od) {
  od = 0.0;
  float y_lo = cloud_light_b.x, span = max(cloud_light_b.y, 1.0);
  vec3 l2 = normalize(vec3(ls.x, max(ls.y, 0.12), ls.z));
  vec2 e = p.xz + l2.xz * ((y_lo + span - p.y) / l2.y);
  float wz = clamp((p.y + from * l2.y - y_lo) / span, 0.0, 1.0);
  float c0 = max(cloud_light.z, 1.0);
  vec2 o0 = abs(e - cloud_light_b.zw * c0);
  float w0 = 1.0 - smoothstep(cloud_light_c.z, cloud_light_c.z + max(cloud_light_c.w, 1.0), max(o0.x, o0.y));
  float v0 = 0.0, v1 = 0.0, w1 = 0.0;
  if (w0 > 0.0) v0 = textureLod(cloudLightTex, vec3(e / (max(cloud_light.y, 1.0) * c0), wz), 0.0).r;
  if (w0 < 1.0) {
    float c1 = max(cloud_light_d.x, 1.0);
    vec2 o1 = abs(e - cloud_light_d.zw * c1);
    w1 = 1.0 - smoothstep(cloud_light_d.y, cloud_light_d.y + max(cloud_light.w, 1.0), max(o1.x, o1.y));
    if (w1 > 0.0) v1 = textureLod(cloudLightFarTex, vec3(e / (float(max(textureSize(cloudLightFarTex, 0).x, 1)) * c1), wz), 0.0).r;
  }
  float w = w0 + (1.0 - w0) * w1;
  if (w <= 0.0) return 0.0;
  float v = (w0 * v0 + (1.0 - w0) * w1 * v1) / w;
  if (isnan(v) || isinf(v)) return 0.0;
  od = max(v, 0.0);
  return w;
}
// D652 (the user, 16 Dec 2026: "The shadow striping is still in the clouds"): under a low sun the light's way from one
// of the cache's slices to the next is long (52 m of height are 430 m along it at 7 degrees), and reading between two of
// them laid a share of the cloud behind a lit face over it, none at a slice's height and most half way: a stripe a
// slice. How much the cache is read another way then: as it is (0) to a way of 80 m between slices, all (1) from 160.
float CloudLightSlant(vec3 ls) {
  return smoothstep(80.0, 160.0, cloud_light_b.y / float(max(textureSize(cloudLightTex, 0).z, 1)) / normalize(vec3(ls.x, max(ls.y, 0.12), ls.z)).y);
}
// That other way: the next slice toward the light alone, at its own height, and in `gap` how far along the light it lies
// past `from` (what is between, the march reads itself). Where the near volume gives way to the far one, one of the two
// by `pick` (0 to 1, another each frame). The same reach as CloudLightRead's, which the caller has.
float CloudLightNext(vec3 p, vec3 ls, float from, float pick, out float gap) {
  float y_lo = cloud_light_b.x, span = max(cloud_light_b.y, 1.0);
  vec3 l2 = normalize(vec3(ls.x, max(ls.y, 0.12), ls.z));
  vec2 e = p.xz + l2.xz * ((y_lo + span - p.y) / l2.y);
  float c0 = max(cloud_light.z, 1.0);
  vec2 o0 = abs(e - cloud_light_b.zw * c0);
  bool near = pick < 1.0 - smoothstep(cloud_light_c.z, cloud_light_c.z + max(cloud_light_c.w, 1.0), max(o0.x, o0.y));
  float n = float(max(near ? textureSize(cloudLightTex, 0).z : textureSize(cloudLightFarTex, 0).z, 1));
  float h = p.y + from * l2.y, k = max(ceil((h - y_lo) / span * n - 0.5), 0.0);
  float y_k = k < n ? y_lo + (k + 0.5) * span / n : y_lo + span;  // (over the highest slice's middle: to the top, none past it)
  gap = max(y_k - h, 0.0) / l2.y;
  if (k >= n) return 0.0;
  float wz = (k + 0.5) / n;
  float v = near ? textureLod(cloudLightTex, vec3(e / (max(cloud_light.y, 1.0) * c0), wz), 0.0).r
                 : textureLod(cloudLightFarTex, vec3(e / (float(max(textureSize(cloudLightFarTex, 0).x, 1)) * max(cloud_light_d.x, 1.0)), wz), 0.0).r;
  return isnan(v) || isinf(v) ? 0.0 : max(v, 0.0);
}
// Where the ray crosses the cloud layer; false when it does not.
bool cloud_shell(vec3 cam, vec3 rd, out float t0, out float t1) {
  float base_altitude = cloud.z, top = cloud.w + 400.0;
  float cam_alt = altitude(cam, cam);
  vec2 lo = sphere_hits(cam, rd, PLANET_R + base_altitude);
  vec2 hi = sphere_hits(cam, rd, PLANET_R + base_altitude + top);
  if (cam_alt < base_altitude) {
    t0 = lo.y;
    t1 = hi.y;
  } else if (cam_alt > base_altitude + top) {
    t0 = hi.x;
    t1 = lo.x > 0.0 ? lo.x : hi.y;
  } else {
    t0 = 0.0;
    t1 = lo.x > 0.0 ? lo.x : hi.y;
  }
  t0 = max(t0, 0.0);
  return t1 > t0;
}
// D234: the planes' wakes (the user, 23 Nov 2026: "if a plane were to fly through a cloud, it should punch out the
// other side pulling a short wisp trail like it realistically would"). Pieces of their paths (renderer.cpp WakeInputs)
// carve a hole along them, 28 m round growing a metre a second, held 15 s and closing by 45 s; and for half a
// minute the cloud a plane came out of is drawn out after it past the far side as a tongue that thins. Which pieces a
// pixel's ray passes near is found once (a bit each), so the march's samples look at none of them unless it does.
// (28 m and a metre a second: 22 m and half a metre were hardly seen from outside a cloud, run wk2.)
float wake_radius(float age) { return 28.0 + 1.0 * age; }
uint wake_mask(vec3 cam, vec3 rd, float world_scale) {
  uint mask = 0u;
  int n = min(int(wake_n.x + 0.5), 24);
  for (int i = 0; i < n; ++i) {
    vec4 wa = wake_seg[i * 2], wb = wake_seg[i * 2 + 1];
    vec3 sea = vec3(0.0, eye_world.w, 0.0);  // (the layer's heights are over the sea's)
    vec3 a = (wa.xyz - sea) / world_scale, ab = (wb.xyz - sea) / world_scale - a, w0 = cam - a;
    float aa = max(dot(ab, ab), 1e-6), bb = dot(rd, ab), dd = dot(rd, w0), ee = dot(ab, w0);
    float den = aa - bb * bb;
    float s = den > 1e-6 ? clamp((ee - bb * dd) / den, 0.0, 1.0) : 0.0;
    float t = max(dot(a + ab * s - cam, rd), 0.0);
    s = clamp(dot(cam + rd * t - a, ab) / aa, 0.0, 1.0);
    vec3 dv = cam + rd * t - (a + ab * s);
    float reach = (wake_radius(max(wa.w, wb.w)) * 1.3 + 30.0) / world_scale;
    if (dot(dv, dv) < reach * reach) {
      mask |= 1u << uint(i);
    }
  }
  return mask;
}
float wake_density(vec3 p, vec3 cam, uint mask, float world_scale) {
  float keep = 1.0, tongue = 0.0;
  vec3 pull = vec3(0.0);
  int n = min(int(wake_n.x + 0.5), 24);
  for (int i = 0; i < n; ++i) {
    if ((mask & (1u << uint(i))) == 0u) continue;
    vec4 wa = wake_seg[i * 2], wb = wake_seg[i * 2 + 1];
    vec3 sea = vec3(0.0, eye_world.w, 0.0);
    vec3 a = (wa.xyz - sea) / world_scale, ab = (wb.xyz - sea) / world_scale - a;
    float aa = max(dot(ab, ab), 1e-6);
    float s = clamp(dot(p - a, ab) / aa, 0.0, 1.0);
    float r = length(p - a - ab * s) * world_scale;
    float age = mix(wa.w, wb.w, s);
    // (Its edge torn, not a bored tube: a perfectly round tunnel with smooth walls, run st_wake3. Torn by the detail's
    // own 3D noise at two scales: a 2D noise with the height added in layered it every 13 m, and from outside the hole's
    // walls stood in ribs like contour lines, runs wk4, wk5.)
    vec3 q = p * world_scale;
    float torn = textureLod(detailTex, q / 45.0, 0.0).r * 0.65 + textureLod(detailTex, q / 17.0 + 0.37, 0.0).g * 0.35;
    float rad = wake_radius(age) * (0.6 + 0.8 * torn);
    keep = min(keep, mix(smoothstep(0.55 * rad, 1.15 * rad, r), 1.0, smoothstep(15.0, 45.0, age)));
    float g = exp(-(r * r) / (0.6 * rad * rad)) * (1.0 - smoothstep(4.0, 30.0, age));
    if (g > tongue) {
      tongue = g;
      pull = ab * inversesqrt(aa) * (40.0 + 3.0 * age) / world_scale;
    }
  }
  float d = cloud_density(p, cam, false);
  float here = d * keep;
  // (Only out of the cloud: inside it the hole stays a hole.)
  if (tongue > 0.01 && d < 0.05) here += cloud_density(p - pull, cam, false) * 0.7 * tongue * (1.0 - d / 0.05);
  return here;
}
