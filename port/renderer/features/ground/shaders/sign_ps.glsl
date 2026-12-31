#version 450
// Ours (sign.h): twice this times the scene's colour (the blend), so a half leaves what the game drew there.
layout(std140, set = 0, binding = 0) uniform SignConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_corner, k_right, k_down;
};
layout(set = 0, binding = 1) uniform sampler2D t_sign;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
void main() {
  vec4 paint = texture(t_sign, v_uv);
  o_color = vec4(mix(vec3(0.5), paint.rgb * k_right.w, paint.a), 1.0);
}
