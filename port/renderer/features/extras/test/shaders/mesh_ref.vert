// The reference of test_mesh: the same corners, the same position and the same interpolators 3 and 7 as
// mesh_test.vert, from a vertex buffer and push constants (the draw's NDC scale and offset, float constant 0), with
// no draw path. kOverPS drawn with it gives what draw_over must give where the kept draw's depth is still held.
#version 450

layout(push_constant) uniform Ref {
  vec4 ndc_scale;
  vec4 ndc_offset;
  vec4 c0;
} ref;

layout(location = 0) in vec4 p;
layout(location = 3) out vec4 xe_interpolator3;
layout(location = 7) out vec4 xe_interpolator7;

void main() {
  vec3 scale = ref.ndc_scale.xyz;
  vec3 offset = ref.ndc_offset.xyz;
  gl_Position = vec4(p.xyz * scale + offset * p.w, p.w);
  vec4 c0 = ref.c0;
  xe_interpolator3 = vec4(p.x * 0.3 + c0.x, p.y * 0.15 + c0.y, c0.z, 1.0);
  xe_interpolator7 = vec4(p.x * 0.5 + 0.5 + c0.w, 0.5 - p.y * 0.5, 0.0, 1.0);
}
