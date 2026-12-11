// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/hash_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kHashCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  uint key = key_of(cell_of(g_pred[i].xyz));
  g_key[i] = key;
  atomicAdd(g_counts[key], 1u);
}
