// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/clear_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kClearCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint k = gl_GlobalInvocationID.x;
  if (k < uint(f_counts.z)) g_counts[k] = 0u;
}
