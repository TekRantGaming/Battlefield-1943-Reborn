// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/ground_fog/predict_cs.glsl: BF1943 NativeXRenderer ground_fog.cpp's kPredictCS (with vulkan/ground_fog/predict_cs.head.glsl, lib/ground_fog/predict.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

void main() {
  ivec2 dims = imageSize(g_guess_motion);
  ivec2 t = ivec2(gl_GlobalInvocationID.xy);
  if (t.x >= dims.x || t.y >= dims.y) return;
  float cell = g_now.z / float(dims.x), dt = g_now.w;
  vec2 x = g_now.xy + (vec2(t) + 0.5) * cell;
  vec2 cn = curl_noise(x);
  // (The air's motion has the wind in it: D267, third step.)
  vec2 u = vel_last(x).xy + cn;
  u = vel_last(x - 0.5 * dt * u).xy + cn;
  vec2 back = x - u * dt;
  imageStore(g_guess_motion, t, vec4(vel_last(back).xy, cn));
  imageStore(g_guess_fog, t, fog_last(back));
  imageStore(g_guess_amount, t, amount_last(back));
}
