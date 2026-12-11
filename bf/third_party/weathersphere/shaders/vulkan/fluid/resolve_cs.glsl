// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/resolve_cs.glsl: BF1943 NativeXRenderer fluid.cpp's kResolveCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 64) in;
layout(set = 0, binding = 19, r32f) uniform writeonly image3D g_density;
void main() {
  uvec3 dims = f_splat_dims.xyz;
  uint idx = gl_GlobalInvocationID.x;
  if (idx >= dims.x * dims.y * dims.z) return;
  uint x = idx % dims.x, y = (idx / dims.x) % dims.y, z = idx / (dims.x * dims.y);
  imageStore(g_density, ivec3(x, y, z), vec4(float(g_accum[idx]) / 256.0));
  g_accum[idx] = 0u;
}
