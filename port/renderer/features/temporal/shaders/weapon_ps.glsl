#version 450
// The held weapon, for which the game clears the depth: its depth, one over the distance as the world's is, and no motion
// where its draws have none of their own, since it goes with the eye.
layout(set = 0, binding = 1) uniform sampler2D depthTex;
layout(location = 0) out vec2 out_motion;
layout(location = 1) out float out_depth;
void main() {
  out_depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
  if (out_depth <= 0.0) discard;  // nothing of it here
  out_motion = vec2(0.0);
}
