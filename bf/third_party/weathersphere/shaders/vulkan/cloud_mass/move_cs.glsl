// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// vulkan/cloud_mass/move_cs.glsl: BF1943 NativeXRenderer cloud_mass.cpp's kMoveCS (with vulkan/cloud_mass/move_cs.head.glsl, lib/cloud_mass/move.glsl):
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.

void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= uint(c_wind.z)) return;
  float tile = c_grid.z, now = c_grid.y;
  uint across = uint(c_grid.w), tiles = across * across;
  uint slot = i % tiles, k = i / tiles;
  ivec2 square = ivec2(floor(c_now.xy / tile + 0.5)) + ivec2(int(slot % across), int(slot / across));
  // Its own life and the moment it begins at, the same in every turn.
  uint own = mixed(uint(square.x) * 73856093u ^ uint(square.y) * 19349663u ^ k * 83492791u);
  uint s = own;
  float life = 240.0 + 240.0 * rnd(s);
  float at = now + rnd(s) * life;
  float turn = floor(at / life), age = at - turn * life;
  // This turn's birth.
  // (Its own numbers, apart from the life's and the moment's above: with the same ones, where it was born went by
  // when, and each square's tracers showed on one side of it: stripes, run cm_dbg.)
  s = mixed(mixed(own ^ 0xA511E9B3u) + (uint(int(turn)) + 1u) * 2654435761u);
  vec2 born = (vec2(square) + vec2(rnd(s), rnd(s))) * tile;
  // (Born anywhere, evenly: at rest the mass is even everywhere, and the sky is the sky as it was; only what carries
  // them, a storm, gathers and thins it. Born by the weather map's cloud, as at first, the grid had to stand in for
  // the map and could not: thin flat scraps and cones, the user, 21 Nov 2026: "The clouds don't look anything like
  // clouds yet".)
  // (A little more where the sky's weather map has cloud, at the time: its banks are heavier, and a storm that draws
  // them in is made of them, sheared into its bands. On average 55 in a hundred are born.)
  float cover = textureLod(g_weather, (born * c_map.z + c_map.xy + c_wind.xy * c_map.z * age) * c_map.w, 0.0).r;
  if (rnd(s) >= clamp(0.55 + 0.9 * (cover - 0.5), 0.1, 1.0)) return;
  float unused = 0.0;
  // Carried: the wind for its age; round and into a storm's low (fastest at its rain shield's radius).
  vec2 x = born + c_wind.xy * age + unused;
  if (c_storm.w > 0.01) {
    // The storm made of the clouds (the user, 21 Nov 2026: "Can we have the storm just build FROM the clouds, instead
    // of it being it's own thing?"): its low draws the air in from kilometres round, the faster the nearer (its speed
    // inward and round both as the rain shield's radius over the distance: a vortex), as far in as the eye's wall,
    // where it piles up (the wall) and none goes further (the eye, clear). Worked out for the tracer's age at once:
    // with that speed the distance squared falls evenly, and the turn is a logarithm of how far it has come in; at
    // the wall it goes on round.
    vec2 r = x - c_storm.xy;
    float d0 = max(length(r), 1.0), R = max(c_storm.z, 1.0);
    float wall = max(1.25 * c_eye.x, 0.12 * R);
    float inward = 7.0 * c_storm.w, round_speed = 26.0 * c_storm.w;  // m/s at the rain shield's radius
    // (Each comes in as far as a distance of its own between the wall and the rain shield's edge, more of them far
    // in: the storm's cloud fills its rain shield, thickest at the wall. All of them to the wall made one dense dot
    // 460 m across: run cm_storm3.)
    float rest = mix(wall, 0.95 * R, pow(rnd(s), 1.4));
    float d2 = d0 * d0 - 2.0 * inward * R * age;
    float d = sqrt(max(d2, rest * rest));
    float angle = 0.0;
    if (d0 > rest) {
      angle = round_speed / (2.0 * max(inward, 1e-3)) * log(d0 * d0 / (d * d));
      // (There since: on round it.)
      if (d2 < rest * rest) angle += round_speed * R / (rest * rest) * (age - (d0 * d0 - rest * rest) / (2.0 * inward * R));
    } else if (d0 > wall) {
      d = d0;  // (born nearer than where it would rest: it stays, going round)
      angle = round_speed * R / (d0 * d0) * age;
    } else {
      d = d0;  // (born inside the wall: it stays, thinly: the eye is not swept clean at once)
      angle = round_speed * R / (d0 * d0) * age;
    }
    float cs = cos(angle), sn = sin(angle);
    r = vec2(r.x * cs - r.y * sn, r.x * sn + r.y * cs) * (d / d0);
    x = c_storm.xy + r;
    if (d0 <= wall && rnd(s) < 0.85 * c_storm.w) return;  // (few are born in the eye)
  }
  vec2 rel = (x - c_now.xy) / c_now.z;
  if (any(lessThan(rel, vec2(0.0))) || any(greaterThanEqual(rel, vec2(1.0)))) return;
  float shows = smoothstep(0.0, 25.0, age) * (1.0 - smoothstep(life - 40.0, life, age));
  ivec2 cell = ivec2(rel * c_grid.x);
  atomicAdd(g_cnt[uint(cell.x) + uint(cell.y) * uint(c_grid.x)], uint(shows * 256.0 + 0.5));
}
