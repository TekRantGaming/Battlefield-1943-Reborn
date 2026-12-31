#version 450
// The four brightest places of the effects' layer as lights in the world, into a 4 x 2 texture (../night.h): place and
// range, then colour. NativeXRenderer 0.4.8.12's (night.h; MIT, Copyright (c) 2026 Gustavo Garcia:
// ../LICENSE-NativeXRenderer).
layout(local_size_x = 256) in;
//@include night_common.glsl
layout(set = 0, binding = 3) uniform sampler2D glowTex;
layout(set = 0, binding = 4) uniform sampler2D effectLightsTex;  // last frame's
layout(set = 0, binding = 5, rgba32f) uniform writeonly image2D effectLightsOut;

shared float s_best[256];
shared int s_at[256];
shared ivec2 s_picked[4];
shared float s_energy[4];
shared vec4 s_row0[4], s_row1[4];

vec3 GlowAt(ivec2 p, int lod) { return max(NightSafe(texelFetch(glowTex, p, lod)).rgb, vec3(0.0)); }

void main() {
  int me = int(gl_LocalInvocationIndex);
  if (glowp.x < 0.5 || inv_t.w < 0.5) {
    if (me < 8) imageStore(effectLightsOut, ivec2(me % 4, me / 4), vec4(0.0));
    return;
  }
  int lod = int(glow2.x + 0.5);
  ivec2 size = textureSize(glowTex, lod);
  int count = size.x * size.y;
  // The brightest texel, then the brightest away from it, four times: each thread its share, the shares then by halves.
  for (int k = 0; k < 4; ++k) {
    float best = 0.0;
    int at = 0x7fffffff;
    for (int i = me; i < count; i += 256) {
      int x = i % size.x, y = i / size.x;
      bool taken = false;
      for (int j = 0; j < k; ++j) {
        if (max(abs(x - s_picked[j].x), abs(y - s_picked[j].y)) <= 4) taken = true;
      }
      if (taken) continue;
      vec3 e = GlowAt(ivec2(x, y), lod);
      float w = dot(e, vec3(0.2126, 0.7152, 0.0722)) * Hot(e);
      if (w > best) best = w, at = i;
    }
    s_best[me] = best;
    s_at[me] = at;
    barrier();
    for (int stride = 128; stride > 0; stride >>= 1) {
      if (me < stride) {
        float b = s_best[me + stride];
        int a = s_at[me + stride];
        if (b > s_best[me] || (b == s_best[me] && a < s_at[me])) s_best[me] = b, s_at[me] = a;
      }
      barrier();
    }
    if (me == 0) {
      s_picked[k] = s_best[0] > 0.0 ? ivec2(s_at[0] % size.x, s_at[0] / size.x) : ivec2(-1);
      s_energy[k] = s_best[0];
    }
    barrier();
  }
  // Each stands on the nearest surface round its texel, a little toward the eye.
  vec4 row0 = vec4(0.0), row1 = vec4(0.0);
  ivec2 at = me < 4 ? s_picked[me] : ivec2(-1);
  float energy = me < 4 ? s_energy[me] : 0.0;
  if (me < 4 && at.x >= 0 && energy >= 0.004) {
    vec2 euv = (vec2(at) + 0.5) / vec2(size);
    vec2 cell = 1.0 / vec2(size);
    float depth = 0.0;
    for (int j = -2; j <= 2; ++j) {
      for (int i = -2; i <= 2; ++i) depth = max(depth, DepthAt((euv + vec2(i, j) * cell * 0.75) / glowp.zw));
    }
    if (depth >= 2e-5) {
      vec3 P = WorldAt(euv / glowp.zw, depth);
      vec3 toward = eye.xyz - P;
      P += toward * min(0.35, length(toward) * 0.3) / max(length(toward), 1e-3);
      float power = min(energy * exp2(2.0 * float(lod)) / (float(textureSize(glowTex, 0).x) * 0.25), 2.5);
      vec3 colour = GlowAt(at, lod);
      colour /= max(max(colour.r, max(colour.g, colour.b)), 1e-4);
      float range = clamp(3.5 + sqrt(power) * 5.0, 3.5, 16.0);
      row0 = vec4(P, range);
      row1 = vec4(colour * power * glow2.y, 0.0);
    }
  }
  if (me < 4) s_row0[me] = row0, s_row1[me] = row1;
  barrier();
  if (me >= 4) return;
  // D530: eased from last frame's light at the same place, and one that is gone fades.
  if (extra.x > 0.5) {
    int best = -1;
    float best_d = 1e9;
    for (int j = 0; j < 4 && row0.w > 0.0; ++j) {
      vec4 p0 = NightSafe(texelFetch(effectLightsTex, ivec2(j, 0), 0));
      if (p0.w <= 0.0) continue;
      float d = distance(p0.xyz, row0.xyz);
      if (d < max(1.5, 0.5 * row0.w) && d < best_d) best_d = d, best = j;
    }
    if (best >= 0) {
      vec4 p0 = NightSafe(texelFetch(effectLightsTex, ivec2(best, 0), 0));
      vec4 p1 = NightSafe(texelFetch(effectLightsTex, ivec2(best, 1), 0));
      row0 = vec4(mix(p0.xyz, row0.xyz, 0.35), mix(p0.w, row0.w, 0.35));
      float now = max(row1.r, max(row1.g, row1.b)), was = max(p1.r, max(p1.g, p1.b));
      row1.rgb = now >= was ? row1.rgb : mix(p1.rgb, row1.rgb, 0.35);
    } else if (row0.w <= 0.0) {
      vec4 p0 = NightSafe(texelFetch(effectLightsTex, ivec2(me, 0), 0));
      vec4 p1 = NightSafe(texelFetch(effectLightsTex, ivec2(me, 1), 0));
      bool taken = false;
      for (int k = 0; k < 4; ++k) {
        if (s_row0[k].w > 0.0 && distance(s_row0[k].xyz, p0.xyz) < max(1.5, 0.5 * s_row0[k].w)) taken = true;
      }
      if (p0.w > 0.0 && !taken && max(p1.r, max(p1.g, p1.b)) * 0.65 > 0.02) row0 = p0, row1 = vec4(p1.rgb * 0.65, 0.0);
    }
  }
  imageStore(effectLightsOut, ivec2(me, 0), row0);
  imageStore(effectLightsOut, ivec2(me, 1), row1);
}
