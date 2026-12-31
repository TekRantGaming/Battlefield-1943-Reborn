#version 450

layout(push_constant, std140) uniform BlurConstants {
  mat4 reprojection;  // clip, this frame -> clip, the last frame
  vec4 size;          // the view in the colour: width, height; in the depth: width, height
  vec4 depth;         // the depth at the near plane, at the far plane; 1 with a camera reprojection; 1 with worldTex
  vec4 blur;          // the motion's scale (exposure), the longest blur in colour pixels, the taps, unused
};
