#version 450
layout(std140, set = 0, binding = 0) uniform ModelFrame {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_sun, k_key, k_sky, k_gain;
};
layout(std140, set = 0, binding = 1) uniform ModelPart {
  vec4 m_base, m_emissive, m_pbr, m_flags;
  uvec4 m_first;
};
