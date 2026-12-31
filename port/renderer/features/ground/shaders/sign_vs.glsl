#version 450
// Ours (sign.h): the painted face, two triangles.
layout(std140, set = 0, binding = 0) uniform SignConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_corner, k_right, k_down;  // k_right.w: how bright the paint is
};
layout(location = 0) out vec2 v_uv;
void main() {
  vec2 uv = vec2(ivec2(0x32, 0x2C) >> gl_VertexIndex & 1);
  vec4 p = vec4(k_corner.xyz + k_right.xyz * uv.x + k_down.xyz * uv.y, 1.0);
  vec4 clip = vec4(dot(k_wvp[0], p), dot(k_wvp[1], p), dot(k_wvp[2], p), dot(k_wvp[3], p));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_uv = uv;
}
