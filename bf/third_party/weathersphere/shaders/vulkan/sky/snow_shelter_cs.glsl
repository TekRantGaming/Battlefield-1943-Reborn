// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/snow_shelter_cs.glsl: BF1943 NativeXRenderer sky.cpp's kSnowShelterCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


// D495: the snow's shelter map (the owner, 13 Dec 2026: "Interiors under destroyed roofs build up over time; intact
// ones stay clear"). A texel of half a metre over the ground round the eye: how much snow has fallen on it since it was
// last under cover (r, in the rain map's cover's measure), the top of that cover (g), and how long it has been under
// cover now (b). What stands over the ground more than 0.9 m up (the blocker map's top, as the fog pass reads it) for
// over 20 s is cover: the snow under it starts again from nothing (a roof, a parked vehicle; not a soldier walking
// past). Open, it grows as the rain map's cover does. A place newly in the map is taken as long open (r 1: the rain
// map's cover then rules there). Where the blocker map is not read the last map is carried as it is.
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
bool ShelterTop(vec3 p, out float top) {
  top = -1e9;
  if (mod(block_a.w, 2.0) < 0.5) return false;
  float n = block_b.w;
  vec2 m = vec2(p.x + block_a.x * (p.y - block_a.z), p.z + block_a.y * (p.y - block_a.z));
  vec2 t = (m - block_b.xy) / max(block_b.z, 1e-4) + 0.5 * n;
  if (any(isnan(t)) || any(isinf(t)) || isnan(p.y) || t.x < 1.0 || t.y < 1.0 || t.x >= n - 1.0 || t.y >= n - 1.0 ||
      p.y < block_c.x || p.y > block_c.x + block_c.y)
    return false;
  float z = texelFetch(blockTex, clamp(ivec2(t), ivec2(0), ivec2(int(n) - 1)), 0).r;
  if (z > 0.0) top = block_c.x + z * block_c.y;
  return true;
}
void main() {
  ivec2 n = imageSize(shelterOut);
  ivec2 id = ivec2(gl_GlobalInvocationID.xy);
  if (id.x >= n.x || id.y >= n.y) return;
  float cell = max(snow_d.z, 0.01);
  vec2 mid = (snow_d.xy + vec2(id) + 0.5) * cell;
  ivec2 last = id + ivec2(round(snow_d.xy - snow_e.xy));
  bool known = snow_e.w > 0.0 && all(greaterThanEqual(last, ivec2(0))) && all(lessThan(last, n));
  vec4 was = known ? texelFetch(shelterLastTex, clamp(last, ivec2(0), n - 1), 0) : vec4(1.0, -1e4, 0.0, 0.0);
  if (any(isnan(was)) || any(isinf(was))) was = vec4(1.0, -1e4, 0.0, 0.0);
  bool test = snow_e.w > 999.0;  // (NXR_SHELTER_TEST: all of it under a roof 5 m up)
  float dt = clamp(test ? snow_e.w - 1000.0 : snow_e.w, 0.0, 2.0);
  float h = terr.z > 0.5 ? TerrainHeight(mid) : 0.0;
  float top;
  vec4 now = was;
  if (test && terr.z > 0.5 && abs(h) < 1e5) {
    now = vec4(0.0, h + 5.0, 600.0, 0.0);
  } else if (terr.z > 0.5 && abs(h) < 1e5 && ShelterTop(vec3(mid.x, h, mid.y), top)) {
    if (top > h + 0.9) {
      now.b = min(was.b + dt, 600.0);
      if (now.b > 20.0) now.r = 0.0, now.g = top;
    } else {
      now.b = 0.0;
      now.r = clamp(was.r + max(snow_e.z, 0.0), 0.0, 1.0);
    }
  }
  imageStore(shelterOut, id, now);
}
