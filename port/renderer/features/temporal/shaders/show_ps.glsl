#version 450
// The motion vectors as a picture, for a test. In every second stripe of 96 lines, with the picture between them, so that
// one frame says what moved and what the vectors say of it. Every 64 pixels stand for the vector in their middle: 16 bars
// of 4 pixels, black or white, which no ramp behind this can bend. The first 12 are the bits of 2048 + 16 x its pixels,
// the lowest first, the last 4 are black, white, black, white. The upper half is the motion across, the lower up and down.
layout(push_constant, std140) uniform ShowConstants { vec4 scale; };  // the target's size to the vectors'
layout(set = 0, binding = 1) uniform sampler2D motionTex;
layout(location = 0) out vec4 out_color;
void main() {
  const ivec2 at = ivec2(gl_FragCoord.xy);
  const int line = at.y % 192;
  if (line >= 96) discard;
  const vec2 middle = vec2(at.x / 64 * 64 + 32, at.y / 192 * 192 + 48);
  const vec2 motion = texelFetch(motionTex, ivec2(middle * scale.xy), 0).rg;
  const int bits = clamp(int(round((line < 48 ? motion.x : motion.y) * 16.0)) + 2048, 0, 4095) | 0xA000;
  out_color = vec4(vec3((bits >> (at.x % 64 / 4)) & 1), 1.0);
}
