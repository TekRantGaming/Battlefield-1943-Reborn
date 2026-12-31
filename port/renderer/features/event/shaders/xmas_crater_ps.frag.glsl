// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer (MIT, LICENSE-NativeXRenderer beside this folder's parent). D318: a cleared patch in the
// snow's blocker map: its edge ragged (v_n.xz the place over its radius, v_glow its seed).
//@include xmas_deco_common.glsl
layout(location = 0) in vec3 v_n;
layout(location = 1) flat in int v_kind;
layout(location = 2) flat in float v_glow;
layout(location = 0) out vec4 o_color;
void main() {
  float r = length(v_n.xz);
  float a = atan(v_n.z, v_n.x);
  float edge = 0.8 + 0.09 * sin(a * 5.0 + v_glow) + 0.06 * sin(a * 11.0 + v_glow * 2.7);
  if (r > edge) discard;
  o_color = vec4(1.0);
}
