#version 450
// The samples of a multisampled picture side by side, the first one's on the left (runs.h).
layout(set = 0, binding = 0) uniform sampler2DMS g_samples;
layout(location = 0) out vec4 o_color;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  int width = textureSize(g_samples).x;
  o_color = texelFetch(g_samples, ivec2(at.x % width, at.y), at.x / width);
}
