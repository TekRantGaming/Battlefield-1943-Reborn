#version 450
// How much of each lamp is seen, a texel a lamp (../night.h): x nothing nearer hides its middle, y a surface of the
// lamp's own glass is there. NativeXRenderer 0.4.8.12's (night.h; MIT, Copyright (c) 2026 Gustavo Garcia:
// ../LICENSE-NativeXRenderer).
//@include night_common.glsl
layout(location = 0) out vec4 out_seen;

float LampSeen(vec2 c, vec2 r, float bulb_depth, float tol) {
  float lamp = 0.1 / max(bulb_depth, 1e-7);
  float seen = 0.0;
  for (int k = -1; k <= 1; ++k) {
    float d = DepthAt(clamp(c + vec2(float(k) * 0.12 * r.x, 0.0), vec2(0.0), vec2(1.0)));
    float dist = d > 1e-7 ? 0.1 / d : 1e9;
    seen += smoothstep(lamp - tol - 0.6, lamp - tol, dist);
  }
  return seen / 3.0;
}
float GlassAt(vec2 c, vec2 r, vec3 bulb_at, float bulb) {
  if (inv_t.w < 0.5) return 1.0;
  float most = 0.0;
  for (int k = 0; k < 5; ++k) {
    vec2 o = k == 0 ? vec2(0.0) : vec2(k == 1 ? 1.0 : k == 2 ? -1.0 : 0.0, k == 3 ? 1.0 : k == 4 ? -1.0 : 0.0) * 0.3 * r;
    vec2 p = clamp(c + o, vec2(0.0), vec2(1.0));
    float d = DepthAt(p);
    if (d <= 2e-5) continue;
    most = max(most, 1.0 - smoothstep(bulb * 0.45, bulb * 1.5, length(WorldAt(p, d) - bulb_at)));
  }
  return most;
}
void main() {
  int i = int(gl_FragCoord.x);
  out_seen = vec4(0.0);
  if (i >= int(counts.y + 0.5)) return;
  vec4 s0 = sprites[i * 3], s1 = sprites[i * 3 + 1], s2 = sprites[i * 3 + 2];
  float bulb = s2.w - 2.0 * floor(s2.w * 0.5);
  out_seen = vec4(LampSeen(s0.xy, s0.zw, s1.w, max(3.0 * bulb, 0.3)), GlassAt(s0.xy, s0.zw, s2.xyz, bulb), 0.0, 0.0);
}
