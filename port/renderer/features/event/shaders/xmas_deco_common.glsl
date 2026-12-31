#version 450
layout(std140, set = 0, binding = 0) uniform XmasConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_scale, k_offset, k_uv;
  vec4 k_height;
  vec4 k_sun, k_key, k_sky, k_gain;
};
