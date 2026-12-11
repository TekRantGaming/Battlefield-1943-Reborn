// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/sky/wind_map_cs.glsl: BF1943 NativeXRenderer sky.cpp's kWindMapCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
float WindGround(vec2 xz) {
  float h = TerrainHeight(xz);
  return fog_b.z > 0.5 ? max(h, eye_world.w) : h;
}
void main() {
  ivec2 n = imageSize(windOut);
  ivec2 id = ivec2(gl_GlobalInvocationID.xy);
  if (id.x >= n.x || id.y >= n.y) return;
  float cell = max(wind_map.z, 1.0);
  vec2 mid = (wind_map.xy + vec2(id) + 0.5) * cell;  // this texel's middle in the world (x, z)
  vec2 way = wind_b.xy;
  if (terr.z < 0.5) {
    imageStore(windOut, id, vec4(way, 0.0, 0.0));
    return;
  }
  float h0 = WindGround(mid);
  // Shelter: upwind every 16 m (a texel) from 8 m to 504 m (2 m: what stands in the wind here). (Steps growing 1.3
  // times each drew the lee over the sea in bands, a step's width apart: run d292_c_iwo_dump.)
  float sx = -1.0;
  for (int i = 0; i < 32; ++i) {
    float d = 8.0 + 16.0 * float(i);
    sx = max(sx, (WindGround(mid - way * d) - h0 - 2.0) / d);
  }
  float ring = 0.0;
  for (int i = 0; i < 8; ++i) {
    float a = float(i) * 0.785398;
    ring += WindGround(mid + vec2(cos(a), sin(a)) * 150.0);
  }
  float up = clamp(1.6 * (h0 - ring / 8.0) / 150.0, -0.35, 0.8);
  const float e = 16.0;
  vec3 nrm = normalize(vec3(WindGround(mid - vec2(e, 0.0)) - WindGround(mid + vec2(e, 0.0)), 2.0 * e,
                            WindGround(mid - vec2(0.0, e)) - WindGround(mid + vec2(0.0, e))));
  vec3 w3 = vec3(way.x, 0.0, way.y);
  vec3 t = w3 - nrm * dot(nrm, w3);
  float tl = length(t);
  vec2 along = tl > 1e-4 ? t.xz / tl : way;
  float shelter = smoothstep(0.03, 0.25, sx);
  float back = smoothstep(0.3, 0.6, sx);
  vec2 v = mix(along * (1.0 + up) * mix(1.0, 0.3, shelter), -way * 0.25, back);
  float stir = clamp(max(0.8 * shelter, back), 0.0, 1.0);
  if (!(abs(v.x) < 8.0 && abs(v.y) < 8.0)) v = way;
  if (!(stir >= 0.0 && stir <= 1.0)) stir = 0.0;
  if (!(abs(h0) < 1e6)) h0 = 0.0;
  imageStore(windOut, id, vec4(v, stir, h0));
}
