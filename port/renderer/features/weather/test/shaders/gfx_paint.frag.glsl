#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 colour;
layout(binding = 0) uniform PaintConstants { vec4 add; vec4 pick; } b;  // pick: level, volume, cube, unbound
layout(binding = 1) uniform sampler2D g_flat;
layout(binding = 2) uniform sampler3D g_volume;
layout(binding = 3) uniform samplerCube g_cube;
layout(binding = 4) uniform sampler2D g_not_bound;
void main() {
  vec4 c = textureLod(g_flat, uv, b.pick.x);
  if (b.pick.y > 0.5) c = vec4(textureLod(g_volume, vec3(uv, 0.625), 0.0).x);
  if (b.pick.z > 0.5) c = textureLod(g_cube, vec3(-1.0, uv.y * 0.1, uv.x * 0.1), 0.0);
  if (b.pick.w > 0.5) c = vec4(textureLod(g_not_bound, uv, 0.0).xyz, 0.0);
  colour = c + b.add;
}
