#version 450
// The world's depth as it stands, texel for texel, into an image the passes after the first person weapon read.
layout(set = 0, binding = 0) uniform sampler2D depthTex;
layout(location = 0) out float depth;
void main() { depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r; }
