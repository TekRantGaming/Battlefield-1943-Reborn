#version 450
layout(std140, set = 0, binding = 0) uniform BossConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_sun, k_key, k_sky, k_gain;
  vec4 k_boss, k_pose, k_glow, k_arms;
  vec4 k_eye;  // the camera's place (the materials' highlights)
  vec4 k_more, k_more2;  // D426: scale, wetness, stage, flash; a stage's change, the storm
};
