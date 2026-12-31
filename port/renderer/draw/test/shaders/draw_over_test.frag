// The feature's fragment shader of test_draw_over (HostDraws::draw_over): the vertex shader's interpolators at their
// locations, and the feature's own set 3 (a uniform buffer at binding 0, a combined image sampler at binding 1).
// Red and green: the guest position's x and y (interpolator 1); blue: interpolator 0's x times the buffer's scale
// plus its add; alpha: interpolator 0's y plus the texture's red.
#version 450

layout(set = 3, binding = 0, std140) uniform OverConstants {
  vec4 scale;
  vec4 add;
} k;
layout(set = 3, binding = 1) uniform sampler2D over_texture;

layout(location = 0) in vec4 xe_interpolator0;
layout(location = 1) in vec4 xe_interpolator1;
layout(location = 0) out vec4 color;

void main() {
  vec4 texel = texture(over_texture, vec2(0.5, 0.5));
  color = vec4(xe_interpolator1.x, xe_interpolator1.y, xe_interpolator0.x * k.scale.x + k.add.x,
               xe_interpolator0.y + texel.r);
}
