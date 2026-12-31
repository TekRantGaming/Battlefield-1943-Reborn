//@include xmas_models_common.glsl
layout(std430, set = 0, binding = 2) readonly buffer ModelInstances { vec4 g_i[]; };
layout(std430, set = 0, binding = 7) readonly buffer ModelVertices { vec4 g_m[]; };
layout(location = 0) out vec3 v_world;
layout(location = 1) out vec3 v_n;
layout(location = 2) out vec2 v_uv;
layout(location = 3) flat out vec4 v_tint;
void main() {
  vec4 c0 = g_m[gl_VertexIndex * 2], c1 = g_m[gl_VertexIndex * 2 + 1];
  vec3 a_pos = c0.xyz, a_n = vec3(c0.w, c1.xy);
  vec2 a_uv = c1.zw;
  int i = (int(m_first.x) + gl_InstanceIndex) * 4;
  vec4 r0 = g_i[i], r1 = g_i[i + 1], r2 = g_i[i + 2];
  vec4 p = vec4(a_pos, 1.0);
  vec4 w = vec4(dot(r0, p), dot(r1, p), dot(r2, p), 1.0);
  v_world = w.xyz;
  v_n = vec3(dot(r0.xyz, a_n), dot(r1.xyz, a_n), dot(r2.xyz, a_n));
  v_uv = a_uv;
  v_tint = g_i[i + 3];
  vec4 clip = vec4(dot(k_wvp[0], w), dot(k_wvp[1], w), dot(k_wvp[2], w), dot(k_wvp[3], w));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
}
