// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/cloud_mass/clear_cs.glsl: BF1943 NativeXRenderer cloud_mass.cpp's kClearCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i < uint(c_grid.x * c_grid.x)) g_cnt[i] = 0u;
}
