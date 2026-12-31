layout(set = 0, binding = 2) uniform sampler2D g_field;
float Hash(vec2 p) {
  vec3 p3 = fract(vec3(p.xyx) * 0.1031);
  p3 += dot(p3, p3.yzx + 33.33);
  return fract((p3.x + p3.y) * p3.z);
}
float Noise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  vec2 u = f * f * (3.0 - 2.0 * f);
  return mix(mix(Hash(i), Hash(i + vec2(1.0, 0.0)), u.x), mix(Hash(i + vec2(0.0, 1.0)), Hash(i + vec2(1.0, 1.0)), u.x), u.y);
}
// x the metres to the ice's edge (inside positive), y how near the open sea is (1 at it, 0 from 12 m off).
vec2 IceField(vec2 xz) {
  vec2 t = texture(g_field, (xz - k_field.xy) * k_field.zw).rg;
  return vec2((t.r * 255.0 - 128.0) / 8.0, t.g);
}
// The same with the edge made ragged (less so along the open sea, where the slab's side stands).
float IceEdge(vec2 xz, out float open) {
  vec2 f = IceField(xz);
  open = f.y;
  float n = Noise(xz / 3.1) * 0.65 + Noise(xz / 0.9 + 17.0) * 0.35 - 0.5;
  return f.x + n * mix(1.4, 0.3, open);
}
