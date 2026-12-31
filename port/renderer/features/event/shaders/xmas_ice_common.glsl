#version 450
#define COVER_OVER 1.950
layout(std140, set = 0, binding = 0) uniform IceConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_field, k_ice, k_eye;
  vec4 k_sun, k_key, k_sky, k_gain;
  vec4 k_cover[9];
};
