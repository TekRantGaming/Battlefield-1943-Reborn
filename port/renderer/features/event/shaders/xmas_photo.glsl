layout(set = 0, binding = XMAS_PHOTO_BINDING) uniform sampler2DArray t_xmas_c;
layout(set = 0, binding = XMAS_PHOTO_BINDING + 1) uniform sampler2DArray t_xmas_n;
bool XmasPhotoReady() { return textureSize(t_xmas_c, 0).z > 1; }
// A layer's mean colour (its smallest mip): what its detail is measured against.
vec3 XmasPhotoMean(float layer) { return textureLod(t_xmas_c, vec3(0.5, 0.5, layer), 12.0).rgb; }
// A normal map's texel as its height's slopes along u and v.
vec2 XmasSlope(vec4 t) {
  vec2 s = t.rg * 2.0 - 1.0;
  float z = sqrt(max(1.0 - dot(s, s), 0.04));
  return -s / z;
}
bool XmasPhoto(float layer, vec3 q, vec3 w, float tiles, float bend, inout vec3 n, out vec4 col, out float height) {
  col = vec4(0.0), height = 0.5;
  vec3 qx = dFdx(q), qy = dFdy(q), wx = dFdx(w), wy = dFdy(w);
  // (D924: every derivative taken here, before the first return: a pixel of a quad that returned leaves its
  // neighbours' later dFdx undefined in Vulkan, AMD's own garbage. The tile place's are q's scaled: per is the
  // frame's own scale, the same over a thing.)
  const vec3 q_dx = qx, q_dy = qy;
  float qq = dot(qx, qx) + dot(qy, qy);
  if (qq < 1e-24) return false;
  float per = sqrt((dot(wx, wx) + dot(wy, wy)) / qq);  // metres in a unit of q
  vec3 r1 = cross(wy, n), r2 = cross(n, wx);
  float det = dot(wx, r1);
  if (abs(det) < 1e-24) return false;
  qx *= per / det, qy *= per / det;
  // The surface gradients of q's three coordinates (in metres): each axis's direction along the surface.
  vec3 gx = qx.x * r1 + qy.x * r2, gy = qx.y * r1 + qy.y * r2, gz = qx.z * r1 + qy.z * r2;
  // How far each axis leans out of the surface (a unit's gradient less its part along it): the sides' weights.
  vec3 out_of = sqrt(max(1.0 - vec3(dot(gx, gx), dot(gy, gy), dot(gz, gz)), 0.0));
  vec3 k = out_of * out_of;
  k *= k;
  k /= max(k.x + k.y + k.z, 1e-4);
  // (Run b25: the three sides sampled everywhere cost a close view 0.25 ms at 3200 x 1800. A side under 3 % of the
  // blend is left out, most pixels then reading one or two: their gradients from the place's own derivatives, taken
  // before the branches, so a side read by some pixels of a quad and not others is still filtered right.)
  k = max(k - 0.03, 0.0);
  k /= max(k.x + k.y + k.z, 1e-4);
  vec3 m = q * (per * tiles), mx = q_dx * (per * tiles), my = q_dy * (per * tiles);
  // Far off, where a pixel spans 32 to 64 texels (the photo's mips 5 to 6: near its mean), it fades to its mean and
  // is not read at all beyond: most of the fight's views (the tree a few hundred metres off) pay for nothing.
  float fade = 1.0 - smoothstep(0.0625, 0.125, max(length(mx), length(my)));
  if (fade <= 0.0) return false;
  vec2 sl;
  vec3 grad = vec3(0.0);
  vec4 t;
  if (k.x > 0.0) {
    col += k.x * textureGrad(t_xmas_c, vec3(m.zy, layer), mx.zy, my.zy);
    t = textureGrad(t_xmas_n, vec3(m.zy, layer), mx.zy, my.zy);
    sl = XmasSlope(t), height += k.x * (t.b - 0.5), grad += k.x * (sl.x * gz + sl.y * gy);
  }
  if (k.y > 0.0) {
    col += k.y * textureGrad(t_xmas_c, vec3(m.xz, layer), mx.xz, my.xz);
    t = textureGrad(t_xmas_n, vec3(m.xz, layer), mx.xz, my.xz);
    sl = XmasSlope(t), height += k.y * (t.b - 0.5), grad += k.y * (sl.x * gx + sl.y * gz);
  }
  if (k.z > 0.0) {
    col += k.z * textureGrad(t_xmas_c, vec3(m.xy, layer), mx.xy, my.xy);
    t = textureGrad(t_xmas_n, vec3(m.xy, layer), mx.xy, my.xy);
    sl = XmasSlope(t), height += k.z * (t.b - 0.5), grad += k.z * (sl.x * gx + sl.y * gy);
  }
  // (A slope per texture unit is a slope per tile; along the surface that is the slope itself, a tile's metres
  // cancelling: the gradients are of metres, not of the texture's units.)
  if (fade < 1.0) col = mix(textureLod(t_xmas_c, vec3(0.5, 0.5, layer), 12.0), col, fade);
  height = mix(0.5, height, fade);
  n = normalize(n - (bend * fade) * grad);
  return true;
}
