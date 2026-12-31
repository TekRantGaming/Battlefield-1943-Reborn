#version 450
layout(set = 0, binding = 1) uniform sampler2D depthTex;
layout(location = 0) out float out_depth;
void main() { out_depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r; }
