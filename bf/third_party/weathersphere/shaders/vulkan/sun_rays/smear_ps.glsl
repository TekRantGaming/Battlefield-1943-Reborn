// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sun_rays/smear_ps.glsl: BF1943 NativeXRenderer sun_rays.cpp's kSmearPS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 1) uniform sampler2D raysTex;
layout(location = 0) out vec4 out_color;
void main() {
  const vec2 v = gl_FragCoord.xy / view.zw;
  vec2 to_sun = sun.xy - v;
  // No ray longer than smear.z of the height, however far off the sun is.
  const float len = length(to_sun * vec2(sun.w, 1.0)) * smear.w;
  to_sun *= smear.x * min(1.0, smear.z / max(len, 1e-5));
  vec3 sum = vec3(0.0);
  float weight = 1.0, total = 0.0;
  for (int i = 0; i < 8; ++i) {
    const vec2 at = v + to_sun * (float(i) / 8.0);
    // Past the view's edge there is nothing known: no light from there.
    if (all(greaterThanEqual(at, vec2(0.0))) && all(lessThanEqual(at, vec2(1.0))))
      sum += textureLod(raysTex, at, 0.0).rgb * weight;
    total += weight;
    weight *= smear.y;
  }
  out_color = vec4(sum / total, 1.0);
}
