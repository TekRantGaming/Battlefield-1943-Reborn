// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/snow_trail_cs.glsl: BF1943 NativeXRenderer's kSnowTrailCS (after vulkan/version.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, and its main.

// D501: the snow's trail field (AtmosphereKit docs/runtime.md section 10 and surface-weather.md section 8; measured in
// the original: an 8-bit 4000 x 4000 target of 2.5 cm texels, 100 m round the camera, resting at 0.749). Its r is the
// snow's height: resting untouched, pressed lower where something went through it, raised at a print's rim. One
// program, four jobs by params.mode.x:
//   0 move: the field's contents shifted by whole texels (params.mode.zw) as the eye moves on, the edge left resting;
//   1 stamp: the capsules in params.cap (the kit's brush: its smoothing, noise, compression bowl and piled rims);
//   2 fade: the kit's timed pass (a 16-tap blur halving the difference to the neighbourhood, then back toward resting
//     by +0.015 / -0.005, resting within 0.01);
//   3 clear: all resting (no cover left).
// Each reads the field as it was (fieldIn) and writes the other (fieldOut) over params.area.
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
#define TRAIL_CAPS 16
layout(std140, set = 0, binding = 0) uniform TrailParams {
  vec4 mode;   // x the job; y resting (0.749); zw (move) the shift in texels: the old texel is the new one + zw
  vec4 area;   // xy the first texel written, zw how many (the dispatch's)
  vec4 field;  // x its size in texels, y a texel's width (m), zw its corner (texel 0's world x and z over a texel's width)
  vec4 count;  // x how many capsules in cap (stamp); y the fade's blur unit (texels)
  vec4 cap[TRAIL_CAPS * 3];  // per capsule: (from x, from z, to x, to z) in texels; (width, quad scale, curve, noise);
                             // (piling, smooth, fraction, noise offset)
} params;
layout(set = 0, binding = 1) uniform sampler2D fieldIn;
layout(set = 0, binding = 2, r8) uniform writeonly image2D fieldOut;

float TrailHash(vec2 p) {
  p = fract(p * vec2(0.1031, 0.1030));
  p += dot(p, p.yx + 33.33);
  return fract((p.x + p.y) * p.x);
}
// A smooth value noise of period 1 (the kit's cloud noise stands in for: a 1.2 m tile).
float TrailValue(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  float a = TrailHash(i), b = TrailHash(i + vec2(1.0, 0.0)), c = TrailHash(i + vec2(0.0, 1.0)), d = TrailHash(i + vec2(1.0, 1.0));
  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
float At(ivec2 t) {
  int n = int(params.field.x);
  return texelFetch(fieldIn, clamp(t, ivec2(0), ivec2(n - 1)), 0).r;
}
void main() {
  ivec2 id = ivec2(gl_GlobalInvocationID.xy);
  if (id.x >= int(params.area.z) || id.y >= int(params.area.w)) return;
  ivec2 t = ivec2(params.area.xy) + id;
  int n = int(params.field.x);
  if (t.x < 0 || t.y < 0 || t.x >= n || t.y >= n) return;
  int job = int(params.mode.x + 0.5);
  float rest = params.mode.y;
  float h = At(t);
  if (job == 0) {
    ivec2 from = t + ivec2(params.mode.zw);
    h = from.x < 0 || from.y < 0 || from.x >= n || from.y >= n ? rest : At(from);
  } else if (job == 1) {
    // The world place (m) for the noise, so a print's noise stays where it was put.
    vec2 w = (params.field.zw + vec2(t) + 0.5) * params.field.y;
    // (The blur: four taps 1.5 and 3 cm off at the kit's angles, weighed by their radius.)
    float r1 = 0.015 / params.field.y, r2 = 0.03 / params.field.y;
    float blur = (r1 * (At(t + ivec2(round(r1 * vec2(-1.0, 0.0)))) + At(t + ivec2(round(r1 * vec2(1.0, 0.0))))) +
                  r2 * (At(t + ivec2(round(r2 * vec2(cos(3.618 * 3.14159), sin(3.618 * 3.14159))))) +
                        At(t + ivec2(round(r2 * vec2(cos(4.618 * 3.14159), sin(4.618 * 3.14159))))))) /
                 (2.0 * (r1 + r2));
    float fade_edge = clamp(min(min(float(t.x), float(t.y)), min(float(n - 1 - t.x), float(n - 1 - t.y))) / (float(n) / 30.0), 0.0, 1.0);
    int caps = int(params.count.x + 0.5);
    for (int c = 0; c < caps && c < TRAIL_CAPS; ++c) {
      vec4 seg = params.cap[c * 3], shape = params.cap[c * 3 + 1], more = params.cap[c * 3 + 2];
      vec2 a = seg.xy, b = seg.zw, p = vec2(t) + 0.5;
      vec2 dir = b - a;
      float len = length(dir);
      dir = len > 1e-4 ? dir / len : vec2(1.0, 0.0);
      float width = max(shape.x, 1.0);
      float ql = (width + len) * shape.y, qw = width * shape.y;  // the quad, round the segment's middle
      vec2 d = p - 0.5 * (a + b);
      float U = dot(d, dir) / ql + 0.5, V = dot(d, vec2(-dir.y, dir.x)) / qw + 0.5;
      if (U < 0.0 || U > 1.0 || V < 0.0 || V > 1.0) continue;
      float x = clamp((1.0 - 2.0 * abs(U - 0.5)) * (ql / qw), 0.0, 1.0) * 0.5 - 0.5, y = V - 0.5;
      float dist = sqrt(x * x + y * y);
      float sm = h + clamp(5.0 - 15.0 * dist, 0.0, 1.0) * (blur - h) * more.y;
      vec2 nw = w + more.w * 100.0;
      float cloud = 0.65 * TrailValue(nw / 1.2) + 0.35 * TrailValue(nw / 0.6 + 7.3);
      float white = TrailHash(floor(nw / params.field.y));
      float nz = (mix(cloud * cloud, white * white, 0.2) - 0.1) * shape.w;
      float tt = (nz + dist) * 5.0;
      float bowl = min(sm, pow(clamp(tt, 0.0, 1.0), shape.z) * max(sm, 0.75));
      float rim = tt > 1.0 ? pow(clamp(tt - 1.0, 0.0, 1.0), 0.7) : -0.5;
      float pile = more.x * 0.3 * (1.0 - clamp(2.0 * abs(rim - 0.5), 0.0, 1.0));
      float o = bowl >= 0.74 ? max(bowl, 0.75 + pile) : bowl;
      h = mix(h, o, clamp(more.z, 0.0, 1.0) * fade_edge);
    }
  } else if (job == 2) {
    // (16 taps at radii 1 to 4 x the unit, a quarter turn a tap and 1.618 more a ring, weighed by their radius.)
    float sum = 0.0, wsum = 0.0;
    for (int ring = 1; ring <= 4; ++ring) {
      for (int k = 0; k < 4; ++k) {
        float ang = 1.5707963 * float(k) + 1.618 * float(ring);
        float r = float(ring) * params.count.y;
        sum += float(ring) * At(t + ivec2(round(r * vec2(cos(ang), sin(ang)))));
        wsum += float(ring);
      }
    }
    h += 0.5 * (sum / max(wsum, 1e-4) - h);
    h = h < rest ? min(h + 0.015, rest) : max(h - 0.005, rest);
    if (abs(h - rest) < 0.01) h = rest;
  } else {
    h = rest;
  }
  imageStore(fieldOut, t, vec4(clamp(h, 0.0, 1.0)));
}
