#version 450
// The reactive mask as a picture, for a test.
layout(push_constant, std140) uniform ShowConstants { vec4 texel; };
layout(set = 0, binding = 1) uniform sampler2D maskTex;
layout(location = 0) out vec4 out_color;
void main() { out_color = vec4(vec3(texture(maskTex, gl_FragCoord.xy * texel.xy).r), 1.0); }
