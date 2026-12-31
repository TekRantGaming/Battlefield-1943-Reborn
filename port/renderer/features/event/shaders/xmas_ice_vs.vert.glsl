//@include xmas_ice_common.glsl
layout(std430, set = 0, binding = 1) readonly buffer IceVerts { vec4 g_v[]; };
layout(location = 0) out vec3 v_w;
layout(location = 1) out vec3 v_n;
layout(location = 2) out float v_v;
layout(location = 3) flat out int v_kind;
void main() {
  vec4 a = g_v[gl_VertexIndex * 2], b = g_v[gl_VertexIndex * 2 + 1];
  vec3 p = a.xyz;
  if (k_ice.z > 0.5) p.y = k_ice.x + COVER_OVER;
  vec4 q = vec4(p, 1.0);
  vec4 clip = vec4(dot(k_wvp[0], q), dot(k_wvp[1], q), dot(k_wvp[2], q), dot(k_wvp[3], q));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_w = p;
  v_n = vec3(b.x, 0.0, b.y);
  v_v = b.z;
  v_kind = int(a.w + 0.5);
}
