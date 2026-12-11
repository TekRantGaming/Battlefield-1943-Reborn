// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/shadow_blur_ps.glsl: BF1943 NativeXRenderer sky.cpp's kShadowBlurPS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 2) uniform sampler2D shadowInTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  bool across = shadow_map.w < 2.5;
  ivec2 stride = across ? ivec2(1, 0) : ivec2(0, 1);
  vec3 l0 = normalize(sun_color.w > 0.5 ? moon_dir.xyz : sun_dir.xyz);
  float l2y = normalize(vec3(l0.x, max(l0.y, 0.12), l0.z)).y;
  vec2 sum = vec2(0.0);
  for (int i = -3; i <= 3; ++i) {
    vec4 s = texelFetch(shadowInTex, p + stride * i, 0);
    vec2 v = across ? vec2(exp(-max(s.b, 0.0) * 0.012 * l2y), max(s.b, 0.0)) : s.rg;
    sum += v * exp(-0.5 * float(i * i));
  }
  out_color = vec4(sum / 2.50596, 0.0, 1.0);  // (the seven weights' sum)
}
