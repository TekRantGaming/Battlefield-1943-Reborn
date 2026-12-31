#version 450
// The scene's boxes seen from above, for the rain's cover: a list of corners through the map's matrix (its rows).
layout(std140, binding = 0) uniform BlockerConstants { vec4 rows[4]; } k;
layout(std430, binding = 1) readonly buffer Corners { vec4 corner[]; };
void main() {
  const vec4 p = corner[gl_VertexIndex];
  gl_Position = vec4(dot(k.rows[0], p), dot(k.rows[1], p), dot(k.rows[2], p), dot(k.rows[3], p));
}
