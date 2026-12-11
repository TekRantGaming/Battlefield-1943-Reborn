// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/debug_ps_array.glsl: BF1943 NativeXRenderer fluid.cpp's kDebugPSArray:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 0) uniform sampler2DArray g_view;
layout(std140, set = 0, binding = 1) uniform DebugConstants { vec4 g_params; };
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
void main() {
  float v = texture(g_view, vec3(v_uv, g_params.x)).r;
  o_color = vec4(mix(vec3(0.04, 0.05, 0.08), vec3(0.95, 0.97, 1.0), v), 0.9);
}
