// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/fluid/debug_ps_2d.glsl: BF1943 NativeXRenderer fluid.cpp's kDebugPS2D:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 0) uniform sampler2D g_view;
layout(std140, set = 0, binding = 1) uniform DebugConstants { vec4 g_params; };
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
void main() {
  vec4 q = texture(g_view, v_uv);
  vec3 c = mix(vec3(0.04, 0.05, 0.08), vec3(1.0, 0.35, 0.2), clamp(q.r, 0.0, 1.0));
  o_color = vec4(c, 0.9);
}
