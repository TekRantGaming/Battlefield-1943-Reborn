// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/froxel_cs.glsl: BF1943 NativeXRenderer sky.cpp's kFroxelCS (with vulkan/sky/froxel_cs.head.glsl, lib/sky/froxel.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

void main() {
  ivec3 size = imageSize(froxelOut);
  ivec2 cell = ivec2(gl_GlobalInvocationID.xy);
  if (cell.x >= size.x || cell.y >= size.y || size.z < 1) return;
  int n = size.z;
  float reach = max(frox.y, 1.0);
  float ws = max(misc.z, 1e-3);
  float eye_h = eye_world.y - eye_world.w;
  vec3 sl0 = normalize(sun_dir.xyz);
  vec3 l2 = normalize(vec3(sl0.x, max(sl0.y, 0.12), sl0.z));  // (as the map was drawn)
  bool sunny = shadow_map.w > 0.5 && sl0.y > 0.05 && layers.z > 0.5 && sun_color.w < 0.5;
  vec2 per = 1.0 / vec2(size.xy);
  vec3 rc = FroxelRay((vec2(cell) + 0.5) * per);            // the column's middle: the sums along it
  vec3 rj = FroxelRay((vec2(cell) + frox_jit.xy) * per);    // this frame's place across each cell
  float rl = length(rc);
  bool blend = frox_eye.w > 0.5;
  vec3 lo = 0.5 / vec3(size), hi = 1.0 - lo;
  float t_f = 0.0, t_h = 0.0, s_f = 0.0, s_h = 0.0;
  // D296: the air's colour this way, the sun's part and the sky's (under the clouds as drawn).
  const vec3 kLum = vec3(0.2126, 0.7152, 0.0722);
  vec3 rd = rc / max(rl, 1e-6);
  // (Under an overcast (air_b.x) the air's light other than the sun's is the overcast's: the palette's horizon, which
  // D295 greys by the same measure, in place of the clear sky's; the sun's own is the same light wherever it gets
  // through, so a gap's beam stands out of the grey.)
  float overcast = clamp(air_b.x, 0.0, 1.0);
  vec3 air_c = AirHorizon(rd);
  vec3 share = AirSunShare(rd, max(eye_h, 2.0) + 20.0);
  vec3 painted = mix(horizon_color.rgb * 1.06, fog_color.rgb, 1.0 - exp(-fog_a.x * 1500.0));
  vec3 air_sun = air_c * share, air_sky = mix(air_c * (1.0 - share), painted, overcast);
  // (AIR_GLOW, the user's "Try a stronger sun glow": the haze's forward glow toward the sun on top of the table's, in
  // the sun's colour, the fog pass's own glow's shape (pow 8 of the cosine), lit or shaded cell by cell like the rest
  // of the sun's part; past the volume and at the horizon the sky's own.)
#ifndef AIR_GLOW
#define AIR_GLOW 0.0
#endif
  vec3 air_glow = sun_color.rgb * max(sun_dir.w, 0.0) * (1.0 - clamp(sun_color.w, 0.0, 1.0)) * AIR_GLOW * pow(max(dot(rd, sl0), 0.0), 8.0);
  // (Past the volume the sun's part as much as the clouds round the eye let the sun through (air_b.y, D295's probe):
  // D295's world light keeps 15% of the sun for the world's lighting, which in the far air toward the sun stood as a
  // bright band under the grey.)
  vec3 far_c = air_sky + air_sun * clamp(air_b.y, 0.0, 1.0) * (1.0 - overcast);
  // (Under a heavy cover the sun in a gap lights less of the air than the clear sky's table has it: at a few
  // hundredths of the sun let through, the haze's bright forward glow stood as a golden band at the horizon toward a
  // low sun under a grey deck, run d289_f_70_1710.)
  air_sun *= mix(1.0, 0.3, overcast);
  air_glow *= 1.0 - overcast;
  bool air_on = air_a.x > 0.5;
  if (air_on)
    imageStore(airColOut, cell, vec4(far_c, clamp(dot(air_sun, kLum) / max(dot(air_c, kLum), 1e-6), 0.0, 1.0) * (1.0 - overcast)));
  vec3 a_l = vec3(0.0), a_t = vec3(1.0);
  float s_a = 0.0;
  const vec3 kRayleigh = vec3(5.802e-6, 13.558e-6, 33.1e-6);
#ifndef AIR_NEAR
#define AIR_NEAR 40.0
#endif
  for (int i = 0; i < n; ++i) {
    float a = float(i) / float(n), b = float(i + 1) / float(n);
    float w0 = reach * a * a, w1 = reach * b * b;
    float vis = 1.0;
    if (sunny) {
      float sj = (float(i) + frox_jit.z) / float(n);
      vec3 q = (eye.xyz + rj * (reach * sj * sj)) / ws;
      // (The shafts are the air under the clouds: in the layer and over it the air counts as lit, as the fog pass
      // had it, the clouds drawn there being what is seen.)
      float under = 1.0 - smoothstep(cloud.z - 150.0, cloud.z, q.y);
      if (under > 0.0) {
        q.y = min(q.y, cloud.z);
        float in_map;
        float thr = CloudShadowThrough(q, l2, in_map);
        vis = mix(1.0, thr, in_map * under);
      }
    }
    float sm = (float(i) + 0.5) / float(n);
    float wm = reach * sm * sm;
    if (blend) {
      vec3 d = eye_world.xyz + rc * wm - frox_eye.xyz;
      vec3 c = vec3(dot(frox_m0.xyz, d), dot(frox_m1.xyz, d), dot(frox_m2.xyz, d));
      if (c.z > 1e-3) {
        vec3 tc = vec3((c.xy / c.z - frox_ndc.zw) / frox_ndc.xy, sqrt(c.z / reach));
        if (all(greaterThanEqual(tc, vec3(0.0))) && all(lessThanEqual(tc, vec3(1.0)))) {
          float last = textureLod(froxelLastTex, clamp(tc, lo, hi), 0.0).b;
          if (!isnan(last) && !isinf(last)) vis = mix(clamp(last, 0.0, 1.0), vis, frox_jit.w);
        }
      }
    }
    vis = clamp(vis, 0.0, 1.0);
    // The haze in the cell (at its middle's height) and the share of its light that reaches the eye.
    float hm = max(eye_h + rc.y * wm, 0.0);
    float d0 = rl * w0, d1 = rl * w1;
    float dt_f = fog_a.x > 0.0 ? fog_a.x * exp(-hm / max(fog_a.y, 1.0)) * (d1 - d0) : 0.0;
    float dt_h = exp(-hm / 1200.0) / 6000.0 * max(d1 - max(d0, 400.0), 0.0);
    s_f += exp(-t_f) * (1.0 - exp(-dt_f)) * (1.0 - vis);
    s_h += exp(-t_h) * (1.0 - exp(-dt_h)) * (1.0 - vis);
    t_f += dt_f, t_h += dt_h;
    if (air_on) {
      // D296: the air in the cell (thinner over the first tens of metres: what is near stays clean) and its light.
      float near_f = smoothstep(0.0, AIR_NEAR, 0.5 * (d0 + d1));
      vec3 tau = (kRayleigh * exp(-hm / 8000.0) + vec3(max(air_a.y, 0.0) * exp(-hm / max(air_a.z, 1.0)))) * (d1 - d0) * near_f;
      vec3 step_t = exp(-tau);
      float t_lum = dot(a_t, kLum);
      // (The sun in the air as D295 has it for the world: whole where 35% gets through, none under 3%. The map's few
      // hundredths under a whole overcast, times the haze's bright forward glow, lit the air toward a low sun under a
      // grey deck, run d289_e_shaft85_1710.)
      float lit = smoothstep(0.03, 0.35, vis);
      s_a += t_lum * (1.0 - dot(step_t, kLum)) * (1.0 - lit);
      a_l += a_t * (air_sky + (air_sun + air_glow) * lit) * (1.0 - step_t);
      a_t *= step_t;
      imageStore(airOut, ivec3(cell, i), vec4(a_l, dot(a_t, kLum)));
    }
    imageStore(froxelOut, ivec3(cell, i), vec4(s_f, air_on ? s_a : s_h, vis, 1.0));
  }
}
