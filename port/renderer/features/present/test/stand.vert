#version 450
// stand.cpp, --new: one triangle over the piece of the window that the viewport names.
layout(constant_id = 0) const uint kSeed = 1;
layout(location = 0) out vec2 at;
layout(location = 1) flat out uint seed;
void main() {
  at = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1) * 2.0;
  seed = kSeed;
  gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
}
