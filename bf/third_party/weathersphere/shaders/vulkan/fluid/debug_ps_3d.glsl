// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/debug_ps_3d.glsl: BF1943 NativeXRenderer fluid.cpp's kDebugPS3D:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 0) uniform sampler3D g_view;
layout(std140, set = 0, binding = 1) uniform DebugConstants { vec4 g_params; };
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
void main() {
  float v = texture(g_view, vec3(v_uv.x, 0.5, v_uv.y)).r;
  float t = v / (v + 4.0);
  o_color = vec4(mix(vec3(0.04, 0.05, 0.08), vec3(0.95, 0.97, 1.0), t), 0.85);
}
