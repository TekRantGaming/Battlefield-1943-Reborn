//@include xmas_deco_common.glsl
layout(std430, set = 0, binding = 1) readonly buffer XmasVerts { vec4 g_v[]; };
layout(set = 0, binding = 2) uniform sampler2DArray g_height;
layout(location = 0) out vec3 v_n;
layout(location = 1) flat out int v_kind;
layout(location = 2) flat out float v_glow;
layout(location = 3) out vec3 v_w;  // D601: the world place (the photo textures': the decorations stand still)
float Texel(ivec2 p) {
  int n = max(int(k_height.y), 1);
  p = clamp(p, ivec2(0), ivec2(n - 1));
  float h = texelFetch(g_height, ivec3(p, 0), 0).r;
  if (k_height.x == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (k_height.x == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float Height(vec2 xz) {
  vec2 g = (xz - k_offset.xz) / k_scale.xz;
  vec2 t = (g * k_uv.xy + k_uv.zw) * k_height.y - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(Texel(i), Texel(i + ivec2(1, 0)), f.x);
  float b = mix(Texel(i + ivec2(0, 1)), Texel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * k_scale.y + k_offset.y;
}
void main() {
  int i = gl_VertexIndex * 3;
  vec4 a = g_v[i], b = g_v[i + 1], c = g_v[i + 2];
  vec3 anchor = b.xyz;
  vec4 p;
  if (b.w > 1.5) {
    // D318: a cleared patch's vertex, a.y over the terrain where it is; none where the blast was over 4 m off the ground
    // (in the air, on a roof).
    float hc = Height(anchor.xz);
    vec2 q = anchor.xz + a.xz;
    float h = Height(q);
    if (isnan(h) || isinf(h) || isnan(hc) || isinf(hc) || (anchor.y > -9000.0 && abs(anchor.y - hc) > 4.0)) {
      gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
      v_n = vec3(0.0), v_kind = 0, v_glow = 0.0, v_w = vec3(0.0);
      return;
    }
    p = vec4(q.x, h + a.y, q.y, 1.0);
  } else {
    if (b.w > 0.5) {
      float h = Height(anchor.xz);
      if (!isnan(h) && !isinf(h)) anchor.y = h;
    }
    p = vec4(anchor + a.xyz, 1.0);
  }
  vec4 clip = vec4(dot(k_wvp[0], p), dot(k_wvp[1], p), dot(k_wvp[2], p), dot(k_wvp[3], p));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_n = c.xyz;
  v_kind = int(a.w + 0.5);
  v_glow = c.w;
  v_w = p.xyz;
}
