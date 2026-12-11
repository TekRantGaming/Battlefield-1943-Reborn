// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/rain_map_cs.glsl: BF1943 NativeXRenderer sky.cpp's kRainMapCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
void main() {
  ivec2 n = imageSize(rainOut);
  ivec2 id = ivec2(gl_GlobalInvocationID.xy);
  if (id.x >= n.x || id.y >= n.y) return;
  float cell = max(rain_map.z, 1.0);
  vec2 mid = (rain_map.xy + vec2(id) + 0.5) * cell;  // this texel's middle in the world (x, z)
  float ws = max(misc.z, 1e-3);
  vec3 cam = eye.xyz / ws;
  // (160 of the layer's units over its base: over every column's foot, whose base wanders 150 either way, and under
  // the shallowest raining column's top.)
  float y = cloud.z + 160.0;
  float cols = 0.0;
  for (int j = 0; j < 3; ++j)
    for (int i = 0; i < 3; ++i) {
      vec2 at = mid + vec2(float(i - 1), float(j - 1)) * (0.5 * cell);
      column_out = true;
      cloud_density(vec3(at.x / ws, y, at.y / ws), cam, true);
      cols += clamp(column_rain, 0.0, 1.0);
    }
  column_out = false;
  cols /= 9.0;
  float storm_rain = smoothstep(0.55, 0.95, max(rain_map_b.x, storm_at(mid, storm_a, storm_b)));
  float r = max(storm_rain, cols * mix(0.45, 1.0, clamp(rain_cloud.x, 0.0, 1.0)));
  if (rain_map_b.y >= 0.0) r = rain_map_b.y;
  r = r >= 0.0 && r <= 1.0 ? r : (r > 1.0 ? 1.0 : 0.0);  // (and nothing that is not a number)
  ivec2 last = id + ivec2(round(rain_map.xy - rain_map_d.xy));
  bool known = rain_map_d.z > 0.5 && rain_map_c.w < 0.5 && all(greaterThanEqual(last, ivec2(0))) && all(lessThan(last, n));
  vec4 was = known ? texelFetch(rainLastTex, clamp(last, ivec2(0), n - 1), 0) : vec4(0.0);
  float dt = clamp(rain_map_c.x, 0.0, 600.0);
  // D302: the snow cover (a): what falls is snow by the temperature's share (snow.x), the rest rain; the cover grows
  // with the snow that falls (snow_b.x at the heaviest) and melts (snow_b.y: over freezing by the degrees, and in the
  // sun near it), each step by its rates (they are steady over a step: no overshoot past 0 or 1). Snow melting wets the
  // ground under it as rain would (the melt's water: as a rain of melt x 1,200 s). native_x_renderer_snow_cover sets
  // it everywhere (snow.y). With no snow (the default's warmth, NXR_SKY_DEFINES=OLD_SNOW) the cover stays 0 and the
  // wetness is as before.
  float s = clamp(snow.x, 0.0, 1.0);
  float c0 = clamp(was.a, 0.0, 1.0);
  float melt = max(snow_b.y, 0.0);
  float c = clamp(c0 + (max(snow_b.x, 0.0) * r * s - melt) * dt, 0.0, 1.0);
  if (snow.y >= 0.0) c = min(snow.y, 1.0);
  c = c >= 0.0 && c <= 1.0 ? c : 0.0;
  float melting = c0 > 0.002 ? clamp(melt * 1200.0, 0.0, 1.0) * smoothstep(-1.0, 1.0, snow.w) : 0.0;  // (not the sun's slow wearing in hard frost)
  float r_wet = max(r * (1.0 - s), melting);
  float a = max(rain_map_c.y, 0.0) * r_wet, b = max(rain_map_c.z, 0.0) * (1.0 - r_wet);
  float w_eq = a / max(a + b, 1e-7);
  float w = known ? was.g : (r_wet > 0.0 ? w_eq : 0.0);
  w = w_eq + (w - w_eq) * exp(-(a + b) * dt);
  w = w >= 0.0 && w <= 1.0 ? w : (w > 1.0 ? 1.0 : 0.0);
  imageStore(rainOut, id, vec4(r, w, cols, c));
}
