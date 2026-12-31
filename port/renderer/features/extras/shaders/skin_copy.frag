#version 450
// The skinned copy of a gun's texture as kPSHead, kStorm and kPS draw it (NativeXRenderer's weapon_skin.cpp; MIT,
// Copyright (c) 2026 Gustavo Garcia: the notice stands in skin_spirv.inc), with the corners of the storm's noises and
// the flashes that are alight read from skin_cells.frag's table. What has no part in a texel is not worked out for it:
// the storm under the gold where nothing flashes, the gold on the metal, the bolt where no stroke is near.
layout(std140, set = 0, binding = 0) uniform SkinConstants {
  vec4 k;            // as skin_cells.frag has them
  vec4 k2;
  ivec4 k_at[17];
  ivec4 k_rect[17];
};
layout(set = 0, binding = 1) uniform sampler2DArray srcTex;
layout(set = 0, binding = 2) uniform sampler2D cellTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
//@noise
// fbm by the table: `first` is the window of its first octave.
float fbm_at(vec2 p, int first) {
  float s = 0.0, a = 0.5;
  for (int i = 0; i < 4; ++i) {
    vec2 c = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    vec4 h = texelFetch(cellTex, ivec2(c) + k_at[first + i].xy, 0);
    s += a * mix(mix(h.x, h.y, u.x), mix(h.z, h.w, u.x), u.y);
    p = p * 2.03 + vec2(17.1, 9.2);
    a *= 0.5;
  }
  return s;
}
// The flashes' light at a place of the surface, and their strokes'.
vec2 flashes(vec2 cp) {
  vec2 cell = floor(cp), sum = vec2(0.0);
  ivec2 list = ivec2(int(cell.x) * 9, int(cell.y)) + k_at[16].xy;
  for (int i = 0; i < 9; ++i) {
    vec4 a = texelFetch(cellTex, list + ivec2(i, 0), 0);
    if (a.z <= 0.0) break;
    vec2 to = cp - (cell + a.xy);
    float fall = exp(-dot(to, to) / a.w);
    // A stroke is 0.7 or 1, what glows on after it 0.45 at most.
    sum += vec2(fall, a.z > 0.5 ? fall * fall : 0.0) * a.z;
  }
  return sum;
}
float Warmth(vec3 c) { return (c.r - c.b) / (max(c.r, max(c.g, c.b)) + 0.03); }
void main() {
  vec4 c = texture(srcTex, vec3(v_uv, 0.0));
  float lum = dot(c.rgb, vec3(0.299, 0.587, 0.114));
  vec3 c1 = textureLod(srcTex, vec3(v_uv, 0.0), 1.0).rgb, c4 = textureLod(srcTex, vec3(v_uv, 0.0), 4.0).rgb;
  float wood = smoothstep(0.24, 0.38, 0.6 * Warmth(c4) + 0.4 * Warmth(c1));
  float lum4 = dot(c4, vec3(0.299, 0.587, 0.114));
  float detail = clamp(lum / (lum4 + 0.02), 0.0, 2.0);
  float t = k.x;
  vec2 p = v_uv * k.yz / 1024.0 * 3.2;
  vec2 flash = flashes(p * 0.85);
  vec3 color = vec3(0.0), glow = vec3(0.0);
  if (wood < 1.0 || flash.x > 1e-3) {
    // StormAt.
    vec2 warp = vec2(fbm_at(p * 0.7 + vec2(t * 0.020, 3.1), 0), fbm_at(p * 0.7 + vec2(8.7, -t * 0.017), 4)) - 0.5;
    vec2 q = p + warp * 1.6 + vec2(t * 0.012, -t * 0.008);
    vec2 q2 = p * 2.1 + warp * 2.4 + vec2(-t * 0.022, t * 0.015) + 11.0;
    float top = 1.0 - abs(2.0 * fbm_at(q2, 12) - 1.0);
    float h = fbm_at(q, 8) * 0.62 + top * 0.42;
    float cloud = smoothstep(0.40, 0.80, h);
    float h_lit = fbm_at(q + vec2(0.07, 0.05), 8) * 0.62 +
                  (1.0 - abs(2.0 * fbm_at(q2 + vec2(0.147, 0.105), 12) - 1.0)) * 0.42;
    float shade = clamp(0.5 + (h - h_lit) * 5.0, 0.0, 1.0);
    float through = 0.22 + 1.2 * (1.0 - smoothstep(0.25, 0.9, top)) + 0.7 * shade;
    glow = vec3(0.42, 0.66, 1.0) * flash.x * through * (0.55 + 0.6 * cloud);
    // The bolt. The four pixels of a quad ask at one place, their middle, so that each has its neighbours' noise for
    // the line's width.
    if (flashes((floor(gl_FragCoord.xy * 0.5) * 2.0 + 1.0) / 1024.0 * 3.2 * 0.85).y > 1e-4) {
      float tick = floor(t * 30.0);
      vec2 lq = q * 1.9 + 0.04 * (vec2(vnoise(p * 19.0 + tick * 7.13), vnoise(p * 19.0 + tick * 3.71 + 19.0)) - 0.5);
      float n = fbm(lq);
      float off = abs(n - 0.5) / max(fwidth(n), 1e-5);
      float near_stroke = clamp(flash.y * 1.6, 0.0, 1.0);
      glow += vec3(0.25, 0.5, 1.0) * exp(-off / 6.0) * near_stroke * 0.5 +
              vec3(0.9, 0.96, 1.0) * (1.0 - smoothstep(0.0, 1.4, off)) * near_stroke * 1.6;
    }
    // The metal (kPS).
    vec3 sky = mix(vec3(0.010, 0.013, 0.022), vec3(0.090, 0.100, 0.130), cloud * (0.25 + 0.75 * shade));
    color = sky * (0.45 + 0.75 * detail) + vec3(0.09) * pow(lum, 3.0);
  }
  if (wood > 0.0) {
    // The gold.
    float brushed = vnoise(vec2(v_uv.x * k.y * 0.035, v_uv.y * k.z * 0.9)) * 0.6 +
                    vnoise(vec2(v_uv.x * k.y * 0.08, v_uv.y * k.z * 2.3)) * 0.4;
    float sheen = clamp(0.55 * detail + 0.55 * brushed - 0.25, 0.0, 1.0);
    sheen = sheen * sheen * (3.0 - 2.0 * sheen);
    vec3 gold = mix(vec3(0.33, 0.19, 0.035), vec3(1.25, 0.98, 0.50), sheen) * (0.55 + 0.75 * lum4);
    color = mix(color, gold, wood);
  }
  out_color = vec4(min(color + glow * k.w * mix(1.0, 0.25, wood), vec3(k2.x)), wood);
}
