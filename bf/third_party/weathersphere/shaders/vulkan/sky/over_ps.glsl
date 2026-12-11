// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/over_ps.glsl: BF1943 NativeXRenderer sky.cpp's kOverPS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(set = 0, binding = 2) uniform sampler2D depthTex;
layout(set = 0, binding = 3) uniform sampler2D cloudTex;
layout(set = 0, binding = 4) uniform sampler2D whereTex;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
void main() {
  float depth = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;
  if (depth <= 1e-6) discard;  // the sky: the clouds are in it already
  vec2 uv = gl_FragCoord.xy / view.xy;
  vec4 clouds = textureLod(cloudTex, uv, 0.0);
  vec4 where = textureLod(whereTex, uv, 0.0);
  float opacity = 1.0 - clouds.a;
  if (opacity < 0.004 || where.z < 1e-3) discard;
  vec2 ndc = uv * to_ndc.xy + to_ndc.zw;
  vec3 c = vec3(ndc, 1.0);
  vec3 r = vec3(dot(inv0.xyz, c), dot(inv1.xyz, c), dot(inv2.xyz, c));
  float km = fog_b.x / depth * length(r) * 1e-3;
  float mean = where.x / where.z, half_km = where.y / where.z, first = where.w / where.z;
  float before = km <= first ? 0.0 : smoothstep(max(mean - half_km, first), mean + half_km, km);
  if (before <= 0.0) discard;
  out_color = vec4(clouds.rgb * before * view.z, 1.0 - opacity * before);
}
