#version 450
// The night's lights over the finished picture (../night.h): what the lamps and the effects light, the lighthouses'
// beams, the lights in the air, the lamps' glass and glow, the lens flare and the effects' own light. NativeXRenderer
// 0.4.8.12's (night.h; MIT, Copyright (c) 2026 Gustavo Garcia: ../LICENSE-NativeXRenderer).
//@include night_common.glsl
layout(set = 0, binding = 3) uniform sampler2D colorTex;
layout(set = 0, binding = 4) uniform sampler2D glowTex;
layout(set = 0, binding = 5) uniform sampler2D effectLightsTex;  // night_lights_cs's
layout(set = 0, binding = 6) uniform sampler2D spriteSeenTex;    // night_seen_ps's
layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 out_color;

const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);

// The surface's facing from the depth's own texels, where the depth is smaller than the picture (D1006): on each axis
// the neighbour that is nearer in depth.
vec3 TexelFacing(vec2 uv, vec2 texels) {
  vec2 t = 1.0 / texels;
  vec2 c = (floor(uv * texels) + 0.5) * t;
  float d0 = max(DepthAt(c), 2e-5);
  vec3 P0 = WorldAt(c, d0);
  float z0 = 0.1 / d0;
  vec2 cx0 = c - vec2(t.x, 0.0), cx1 = c + vec2(t.x, 0.0), cy0 = c - vec2(0.0, t.y), cy1 = c + vec2(0.0, t.y);
  float dx0 = max(DepthAt(cx0), 2e-5), dx1 = max(DepthAt(cx1), 2e-5);
  float dy0 = max(DepthAt(cy0), 2e-5), dy1 = max(DepthAt(cy1), 2e-5);
  vec3 ex = abs(0.1 / dx1 - z0) <= abs(0.1 / dx0 - z0) ? WorldAt(cx1, dx1) - P0 : P0 - WorldAt(cx0, dx0);
  vec3 ey = abs(0.1 / dy1 - z0) <= abs(0.1 / dy0 - z0) ? WorldAt(cy1, dy1) - P0 : P0 - WorldAt(cy0, dy0);
  return cross(ex, ey);
}

ivec2 TileOf(vec2 uv) { return clamp(ivec2(uv * vec2(16.0, 9.0)), ivec2(0), ivec2(15, 8)); }
// The step of 2.5 m away from the eye that a depth is in, the last with all behind it.
int StepOf(float depth) { return int(min(0.04 / max(depth, 2e-5), 31.0)); }

// The lamps' light on a surface at P facing N. `held`: the weapon in the hand, lit evenly.
vec3 LampsOn(vec3 P, vec3 N, float held, float depth) {
  vec3 lit = vec3(0.0);
  ivec2 tile = TileOf(v_texcoord);
  uvec4 mine = tiles[tile.y * 16 + tile.x] & light_steps[StepOf(depth)];
  for (int word = 0; word < 3; ++word) {
    uint bits = mine[word];
    while (bits != 0u) {
      int i = word * 32 + findLSB(bits);
      bits &= bits - 1u;
      vec4 l0 = lights[i * 3];
      vec3 L = l0.xyz - P;
      float d2 = dot(L, L), r2 = l0.w * l0.w;
      if (d2 >= r2) continue;
      vec4 l1 = lights[i * 3 + 1];
      float d = sqrt(d2);
      vec3 l = L / max(d, 1e-3);
      float fall = 1.0 - d2 / r2;
      float k = l0.w > 60.0 ? 100.0 / r2 : 0.25;
      float att = fall * fall / (1.0 + d2 * k);
      float spot = 1.0;
      if (l1.w > -1.5) {
        vec4 l2 = lights[i * 3 + 2];
        spot = smoothstep(l1.w, l2.w, dot(-l, l2.xyz));
      }
      float facing = mix(clamp(dot(N, l), 0.0, 1.0) * 0.8 + 0.2, 0.6, held);
      lit += l1.rgb * (att * spot * facing);
    }
  }
  vec3 lamps = lit * eye.w;
  return lamps / (1.0 + 1.5 * max(lamps.r, max(lamps.g, lamps.b)));
}

// The same of the effects' lights.
vec3 EffectsOn(vec3 P, vec3 N, float held) {
  vec3 flashes = vec3(0.0);
  for (int i = 0; i < 4; ++i) {
    vec4 l0 = NightSafe(texelFetch(effectLightsTex, ivec2(i, 0), 0));
    vec4 l1 = NightSafe(texelFetch(effectLightsTex, ivec2(i, 1), 0));
    if (l0.w <= 0.0) continue;
    vec3 L = l0.xyz - P;
    float d2 = dot(L, L), r2 = l0.w * l0.w;
    if (d2 >= r2) continue;
    float d = sqrt(d2);
    float fall = 1.0 - d2 / r2;
    float att = fall * fall / (1.0 + d2 * 0.6);
    float facing = mix(clamp(dot(N, L / max(d, 1e-3)), 0.0, 1.0) * 0.75 + 0.25, 0.6, held);
    flashes += l1.rgb * (att * facing);
  }
  return flashes;
}

// A turning beam in the air: the nearest place of the pixel's ray to its axis.
vec3 Beams(vec3 rdv, float Lv) {
  vec3 E = eye.xyz;
  vec3 shaft = vec3(0.0);
  for (int word = 0; word < 3; ++word) {
    uint bits = beams[word];
    while (bits != 0u) {
      int i = word * 32 + findLSB(bits);
      bits &= bits - 1u;
      vec4 l0 = lights[i * 3], l1 = lights[i * 3 + 1], l2 = lights[i * 3 + 2];
      if (l1.w < 0.985 || l0.w < 150.0 || dot(l2.xyz, l2.xyz) < 0.25) continue;
      vec3 u = normalize(l2.xyz);
      const float R = 1600.0;
      vec3 w0 = E - l0.xyz;
      float b = dot(rdv, u), dd = dot(rdv, w0), ee = dot(u, w0);
      float den = max(1.0 - b * b, 1e-4);
      float sa = clamp((ee - b * dd) / den, 0.0, R);
      float ta = clamp(dot(l0.xyz + u * sa - E, rdv), 0.0, Lv);
      sa = clamp(dot(E + rdv * ta - l0.xyz, u), 0.0, R);
      float tan_outer = sqrt(max(1.0 - l1.w * l1.w, 0.0)) / l1.w;
      float rad = max(0.6, sa * tan_outer);
      float dist = length(E + rdv * ta - (l0.xyz + u * sa));
      float core = exp(-2.0 * (dist / rad) * (dist / rad));
      float chord = min(2.0 * rad / sqrt(den), 300.0);
      float fall = exp(-sa / 650.0) * smoothstep(0.0, 4.0, sa);
      shaft += l1.rgb * core * chord * fall * 0.0005;
    }
  }
  return shaft;
}

// D529: what the lights of the lamps show in the air along the pixel's ray: for each six steps, spaced as the light falls
// off. Most of a tile's lights pass the ray by, so that is asked first and the rest is read only for the others.
vec3 LampsInTheAir(vec3 rd, float Lv, float depth) {
  vec3 glow_air = vec3(0.0);
  vec2 air_k = vec2(-1.4426950408889634 / air.y, -1.4426950408889634 / air.w);
  bool even = air.x == 0.0 && air.z == 0.0;  // alike at every height: by day, round the Christmas event's bulbs
  ivec2 tile = TileOf(v_texcoord);
  uvec4 mine = air_tiles[tile.y * 16 + tile.x] & air_steps[StepOf(depth)];
  for (int word = 0; word < 3; ++word) {
    uint bits = mine[word] & ~beams[word];
    while (bits != 0u) {
      int i = word * 32 + findLSB(bits);
      bits &= bits - 1u;
      vec4 from_eye = air_lights[i];
      vec3 w = from_eye.xyz;
      float tc = dot(w, rd);
      if (tc * tc <= from_eye.w) continue;
      vec4 l0 = lights[i * 3];
      float reach = l0.w * air2.w;
      float h2 = max(dot(w, w) - tc * tc, 0.0), r2 = reach * reach;
      if (h2 >= r2) continue;
      float c = sqrt(r2 - h2);
      float a = max(0.0, tc - c) - tc, b = min(Lv, tc + c) - tc;
      if (b <= a) continue;
      vec4 l1 = lights[i * 3 + 1];
      bool spot = l1.w > -0.5;
      if (spot) {
        // A lamp that shines down lights nothing over it, and most rays pass it there: where the way through its glow stays
        // out of its cone, each of the six steps adds 0. The nearest that the way comes to the axis is at one of its ends, or
        // where the cosine along a straight line is at its most. (The margin is for the steps' own rounding.)
        vec3 axis = lights[i * 3 + 2].xyz;
        float along = dot(rd, axis), at_nearest = along * tc - dot(w, axis);
        float most = max((at_nearest + along * a) * inversesqrt(max(a * a + h2, 1e-6)),
                         (at_nearest + along * b) * inversesqrt(max(b * b + h2, 1e-6)));
        if (at_nearest > 0.0) {
          float top = along * h2 / at_nearest;
          if (top > a && top < b) most = sqrt(at_nearest * at_nearest / max(h2, 1e-6) + along * along);
        }
        if (most < l1.w - 0.001) continue;
      }
      float k = l0.w > 60.0 ? 100.0 / (l0.w * l0.w) : 0.25;
      float sk = sqrt(k);
      float A = sqrt(1.0 + k * h2), q = sk / A, iq = A / sk;
      float ir2 = 1.0 / r2, turn, mean = 0.0;
      if (even && !spot && tc >= c && Lv >= tc + c) {
        // The whole way through the glow: the steps come in pairs, as far from the light before its middle as behind it.
        turn = 2.0 * atan(q * c);
        float tj = tan(turn / 12.0), td = 2.0 * tj / (1.0 - tj * tj);
        for (int j = 0; j < 3; ++j) {
          if (j > 0) tj = (tj + td) / max(1.0 - tj * td, 1e-6);
          float s = tj * iq;
          float d2 = s * s + h2;
          float fall = max(1.0 - d2 * ir2, 0.0);
          float mu = s * inversesqrt(max(d2, 1e-6));
          vec2 ip = inversesqrt(1.36 + vec2(1.2, -1.2) * mu);
          mean += fall * fall * (0.7 + 0.104 * dot(ip * ip, ip));
        }
        mean *= min(air2.y, 0.15);
      } else {
        float t0 = atan(q * a), t1 = atan(q * b);
        turn = t1 - t0;
        vec4 l2 = lights[i * 3 + 2];
        float rd_l = dot(rd, l2.xyz), w_l = dot(w, l2.xyz);
        float y0 = eye.y + rd.y * tc - air2.x;
        float tj = tan(t0 + turn / 12.0), td = tan(turn / 6.0);
        for (int j = 0; j < 6; ++j) {
          if (j > 0) tj = (tj + td) / max(1.0 - tj * td, 1e-6);
          float s = tj * iq;
          float d2 = s * s + h2;
          float id = inversesqrt(max(d2, 1e-6));
          float fall = max(1.0 - d2 * ir2, 0.0);
          float cone = spot ? smoothstep(l1.w, l2.w, (rd_l * (tc + s) - w_l) * id) : 1.0;
          float mu = -s * id;
          float ip = inversesqrt(1.36 - 1.2 * mu);
          float phase = 0.35 + 0.104 * ip * ip * ip;
          float h = max(y0 + rd.y * s, 0.0);
          float air_here = even ? min(air2.y, 0.15)
                                : min(air.x * exp2(h * air_k.x) + air.z * exp2(h * air_k.y) + air2.y, 0.15);
          mean += fall * fall * cone * phase * air_here;
        }
      }
      glow_air += l1.rgb * (turn * (1.0 / (sk * A)) * mean / 6.0);
    }
  }
  return glow_air * eye.w;
}

// D183: a lamp's glass lit where its own mesh is, and the bloom round it.
vec3 LampsShown(vec3 result, vec3 Pw, bool placed) {
  int tile = clamp(int(v_texcoord.y * 9.0), 0, 8) * 16 + clamp(int(v_texcoord.x * 16.0), 0, 15);
  uvec4 pair = sprite_tiles[tile >> 1];
  uvec2 mine = (tile & 1) == 0 ? pair.xy : pair.zw;
  for (int word = 0; word < 2; ++word) {
    uint bits = mine[word];
    while (bits != 0u) {
      int i = word * 32 + findLSB(bits);
      bits &= bits - 1u;
      vec4 s0 = sprites[i * 3];
      vec2 q = (v_texcoord - s0.xy) / s0.zw;
      float r2 = dot(q, q);
      if (r2 >= 1.0) continue;
      vec4 s1 = sprites[i * 3 + 1], s2 = sprites[i * 3 + 2];
      float bulb = s2.w - 2.0 * floor(s2.w * 0.5);
      float peak = max(s1.r, max(s1.g, s1.b));
      vec3 hue = mix(s1.rgb, vec3(peak), 0.12) * (min(peak * 0.9, 1.3) / max(peak, 1e-4));
      if (placed) {
        float d = length(Pw - s2.xyz);
        float lit = 1.0 - smoothstep(bulb * 0.45, bulb * 1.5, d);
        result += hue * lit * min(eye.w, 1.0);
      }
      if (night.y > 0.0) {
        // Far lamps bloom without their glass seen: it is less than a pixel.
        float far = smoothstep(60.0, 150.0, 0.1 / max(s1.w, 1e-7));
        vec2 lg = texelFetch(spriteSeenTex, ivec2(i, 0), 0).xy;
        float seen = lg.x * max(lg.y, far);
        float r = sqrt(r2), edge = 1.0 - r;
        float glare = exp(-r2 * 160.0) * 1.2 + 0.010 / (r2 + 0.010) * edge * edge * edge * 0.45;
        result += s1.rgb * glare * seen * night.y * eye.w;
      }
    }
  }
  return result;
}

// D183: the lens flare of the four brightest lamps in view.
vec3 LensFlare(vec3 result) {
  vec2 A = vec2(counts.z, 1.0);
  for (int i = 0; i < min(int(counts.y + 0.5), 4); ++i) {
    vec4 s0 = sprites[i * 3], s1 = sprites[i * 3 + 1], s2 = sprites[i * 3 + 2];
    float strength = floor(s2.w * 0.5) / 255.0;
    if (strength <= 0.0) continue;
    vec2 c = s0.xy;
    if (c.x < 0.0 || c.x > 1.0 || c.y < 0.0 || c.y > 1.0) continue;
    vec2 lg = texelFetch(spriteSeenTex, ivec2(i, 0), 0).xy;
    float seen = lg.x * lg.y;
    if (seen <= 0.0) continue;
    vec2 v = c - 0.5;
    float look = 1.0 - smoothstep(0.0, 1.0, length(v * A * 2.0 / counts.z));
    float F = strength * seen * (0.3 + 0.7 * look) * glow2.w * eye.w;
    vec3 col = s1.rgb / max(max(s1.r, max(s1.g, s1.b)), 1e-3);
    float dl = length((v_texcoord - c) * A);
    float ring1 = (dl - 0.12) / 0.010, ring2 = (dl - 0.24) / 0.020;
    vec3 add = col * (exp(-dl * dl * 30.0) * 0.022 + exp(-ring1 * ring1) * 0.006 + exp(-ring2 * ring2) * 0.0025);
    const float ts[4] = float[4](-0.42, -0.86, -1.30, 0.55);
    const float rs[4] = float[4](0.030, 0.055, 0.085, 0.020);
    const vec3 tints[4] = vec3[4](vec3(1.0, 0.72, 0.42), vec3(0.42, 0.80, 1.0), vec3(0.78, 0.55, 1.0), vec3(1.0));
    for (int g = 0; g < 4; ++g) {
      vec2 at = 0.5 + v * ts[g];
      float dg = length((v_texcoord - at) * A);
      if (dg >= rs[g]) continue;
      float disc = smoothstep(rs[g], rs[g] * 0.6, dg) * (0.7 + 0.3 * smoothstep(rs[g] * 0.5, rs[g] * 0.95, dg));
      add += col * tints[g] * disc * 0.018;
    }
    result += add * F;
  }
  return result;
}

float AirAt(float y) {
  float h = max(y - air2.x, 0.0);
  return min(air.x * exp(-h / air.y) + air.z * exp(-h / air.w) + air2.y, 0.15);
}
// The effects' own light, with a halo from its mips.
vec3 EffectsOwn(float held) {
  vec2 guv = v_texcoord * glowp.zw;
  vec3 e = max(textureLod(glowTex, guv, 0.0).rgb, vec3(0.0));
  vec3 halo = max(textureLod(glowTex, guv, 2.0).rgb * 0.3 + textureLod(glowTex, guv, 4.0).rgb * 0.2, vec3(0.0));
  vec3 add = (e * Hot(e) * (1.0 - held) + halo * Hot(halo) * (1.0 - 0.7 * held)) * glowp.y;
  if (air2.z > 0.5) {
    float thick = clamp(AirAt(eye.y) * 10.0, 0.0, 1.0);
    vec3 wide = max(textureLod(glowTex, guv, 3.0).rgb * 0.5 + textureLod(glowTex, guv, 5.0).rgb * 0.5, vec3(0.0));
    add += wide * Hot(wide) * thick * glowp.y;
  }
  return vec3(1.0) - exp(-add);
}

void main() {
  vec4 src = textureLod(colorTex, v_texcoord, 0.0);
  vec3 lin = pow(clamp(src.rgb, 0.0, 1.0), vec3(2.2));
  float luma = dot(lin, kLuma);
  float view_depth = flags.x > 0.5 ? textureLod(depthTex, v_texcoord * night.zw, 0.0).r : 0.0;
  float world_depth = flags.y > 0.5 ? textureLod(worldDepthTex, v_texcoord * flags.zw, 0.0).r : 0.0;
  float depth = max(view_depth, world_depth);
  // What the first person holds: nearer than 3 m and than the world behind it.
  float held = flags.x > 0.5 && flags.y > 0.5 && view_depth > 0.0333 && view_depth > world_depth * 1.02 ? 1.0 : 0.0;
  bool camera = inv_t.w > 0.5, sky = depth <= 2e-5;
  bool with_lights = counts.x > 0.5;
  // Where no light of this tile and nothing in its air is, the work for them is left out: it would add nothing.
  ivec2 tile = TileOf(v_texcoord);
  int at = tile.y * 16 + tile.x;
  bool on_surfaces = counts.w > 0.5 || glow2.z > 0.5 || any(notEqual(tiles[at].xyz, uvec3(0u)));
  bool in_air = any(notEqual(beams.xyz, uvec3(0u))) || (air2.z > 0.5 && any(notEqual(air_tiles[at].xyz, uvec3(0u))));
  vec3 result = lin;
  vec3 P = WorldAt(v_texcoord, max(depth, 2e-5));
  vec3 dPx = dFdx(P), dPy = dFdy(P);
  if ((with_lights || glow2.z > 0.5) && camera && !sky && on_surfaces) {
    vec2 texels = flags.x > 0.5 ? vec2(textureSize(depthTex, 0)) * night.zw : vec2(textureSize(worldDepthTex, 0)) * flags.zw;
    vec3 N = texels.x < float(textureSize(colorTex, 0).x) * 0.99 ? TexelFacing(v_texcoord, texels) : cross(dPx, dPy);
    float nlen = length(N);
    N = nlen > 1e-8 ? N / nlen : vec3(0.0, 1.0, 0.0);
    if (dot(N, eye.xyz - P) < 0.0) N = -N;
    // The surface's own colour, from what the darkened scene shows of it.
    vec3 albedo = min(lin * night.x * (0.5 / (luma * night.x + 0.2)), vec3(1.0));
    vec3 light = LampsOn(P, N, held, depth);
    if (glow2.z > 0.5) light += EffectsOn(P, N, held);
    result += albedo * light;
    if (counts.w > 0.5 && counts.w < 1.5) result = fract(P / 5.0) * 0.6;
    if (counts.w > 1.5) result = light * 0.25;
  }
  if (camera && with_lights && in_air) {
    vec3 ray = WorldAt(v_texcoord, sky ? 1e-5 : depth) - eye.xyz;
    result += Beams(ray / max(length(ray), 1e-3), sky ? 1e6 : length(ray)) * min(eye.w, 1.0);
    if (air2.z > 0.5) {
      vec3 glow_air = LampsInTheAir(normalize(ray), sky ? 1e5 : length(ray), sky ? 0.0 : depth);
      result += glow_air / (1.0 + 0.8 * max(glow_air.r, max(glow_air.g, glow_air.b)));
    }
  }
  if (counts.y > 0.5) {
    bool placed = camera && !sky;
    result = LampsShown(result, placed ? WorldAt(v_texcoord, depth) : vec3(0.0), placed);
    if (glow2.w > 0.0) result = LensFlare(result);
  }
  if (glowp.x > 0.5) result += EffectsOwn(held);
  out_color = vec4(pow(max(result, vec3(0.0)), vec3(1.0 / 2.2)), src.a);
}
