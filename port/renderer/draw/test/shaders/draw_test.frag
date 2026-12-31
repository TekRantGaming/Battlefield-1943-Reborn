// A pixel shader for test_host_draw, in the translator's layout (shader_info.h): set 1 the pixel float constants,
// set 3 the texture and sampler of fetch constant 1. Color target 0 gets the texture's texel times the x of float
// constant 0 (the packed one), plus interpolator 0.
#version 450

layout(set = 1, binding = 2, std140) uniform XeFloatConstantsPixel {
  vec4 c[1];
} xe_float_pixel;

layout(set = 3, binding = 0) uniform texture2DArray xe_texture1_2d_u;
layout(set = 3, binding = 1) uniform sampler xe_sampler1_ppp_a0;

layout(location = 0) in vec4 xe_interpolator0;
layout(location = 0) out vec4 xe_color0;

void main() {
  vec4 texel = texture(sampler2DArray(xe_texture1_2d_u, xe_sampler1_ppp_a0), vec3(0.25, 0.25, 0.0));
  xe_color0 = texel * xe_float_pixel.c[0].x + xe_interpolator0;
}
