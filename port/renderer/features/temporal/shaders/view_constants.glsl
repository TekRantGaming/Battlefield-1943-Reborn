#version 450
layout(push_constant, std140) uniform ViewConstants {
  mat4 reprojection;  // clip, this frame -> clip, the last frame
  vec4 size;          // the view's width and height in pixels; 1 with a reprojection; unused
  vec4 slice;         // the depth at the near plane and at the far one of the reprojection's camera; the jitter in pixels
};
layout(set = 0, binding = 1) uniform sampler2D depthTex;
