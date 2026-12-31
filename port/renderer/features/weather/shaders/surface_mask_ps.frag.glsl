#version 450
// The surface mask (../game/scene_masks.h): a draw of the view drawn again where it is the nearest thing. Its pipeline
// writes the channels the draw is kept for. As NativeXRenderer's four shaders of D447, D485, D504 and D642, whose
// alpha differs.
layout(push_constant) uniform Push {
  vec4 color;
};
layout(location = 0) out vec4 out_color;
void main() { out_color = color; }
