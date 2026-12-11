// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/debug_ps_flow.glsl: BF1943 NativeXRenderer fluid.cpp's kDebugPSFlow:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 0) uniform sampler2D g_view;
layout(std140, set = 0, binding = 1) uniform DebugConstants { vec4 g_params; };
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
void main() {
  vec4 d = texture(g_view, v_uv);
  vec2 p = (v_uv - 0.5) * g_params.x + d.xy;
  float ch = mod(floor(p.x / 100.0) + floor(p.y / 100.0), 2.0);
  o_color = vec4(mix(vec3(0.12, 0.14, 0.2), vec3(0.85, 0.88, 0.95), ch), 0.9);
}
