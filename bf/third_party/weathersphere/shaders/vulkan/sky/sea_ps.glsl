// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/sea_ps.glsl: BF1943 NativeXRenderer sky.cpp's kSeaPS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


void main() {
  vec2 cell = view.xy / vec2(32.0, 18.0);
  float lowest = 1e9;
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      vec2 px = (floor(gl_FragCoord.xy) + (vec2(float(x), float(y)) + 0.5) / 4.0) * cell;
      float depth = texelFetch(depthTex, ivec2(px), 0).r;
      if (depth <= 1e-6) continue;
      vec3 r = ViewRay(px);
      float w = fog_b.x / depth;
      float dist = w * length(r);
      if (dist < 6.0 || dist > 150.0) continue;
      lowest = min(lowest, eye_world.y + r.y * w);
    }
  // The last pixel tells whether the eye is under cover (3e9) or not (2e9), for the rain on the lens and the wetness.
  // (Five places, the eye's and four 1.2 m around it: under cover when most are. One place alone took a davit's
  // arm over a carrier's deck for a roof, and nothing got wet there: run kitJ3.)
  if (ivec2(gl_FragCoord.xy) == ivec2(31, 17)) {
    vec3 at = eye_world.xyz + vec3(0.0, 0.5, 0.0);
    float under = Covered(at) + Covered(at + vec3(1.2, 0.0, 0.0)) + Covered(at - vec3(1.2, 0.0, 0.0)) +
                  Covered(at + vec3(0.0, 0.0, 1.2)) + Covered(at - vec3(0.0, 0.0, 1.2));
    lowest = under > 3.5 ? 3e9 : 2e9;
  }
  out_color = vec4(lowest, 0.0, 0.0, 1.0);
}
