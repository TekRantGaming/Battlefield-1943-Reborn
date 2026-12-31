//@include xmas_ice_common.glsl
//@include xmas_ice_field.glsl
layout(location = 0) in vec3 v_w;
layout(location = 1) in vec3 v_n;
layout(location = 2) in float v_v;
layout(location = 3) flat in int v_kind;
layout(location = 0) out vec4 o_color;
void main() {
  float open;
  float d = IceEdge(v_w.xz, open);
  float drift = mix(5.0, 1.0, open) + 6.0 * Noise(v_w.xz / 14.0 + 5.3) + 1.5 * Noise(v_w.xz / 3.3 + 1.7);
  if (d < drift) discard;
  o_color = vec4(1.0);
}
