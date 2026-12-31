#version 450
layout(push_constant, std140) uniform XeMotionConstants {
  vec4 ndc_to_pixels;  // half the viewport's width, minus half its height
};
layout(location = 24) in vec4 previous_position;
layout(location = 25) in vec4 current_position;
layout(location = 0) out vec2 out_motion;
void main() {
  out_motion = (previous_position.xy / previous_position.w - current_position.xy / current_position.w) *
               ndc_to_pixels.xy;
}
