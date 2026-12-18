// The benchmark's scripted assault on Guadalcanal (TekRantGaming, 18 Dec 2026, on the follow cameras of version 2: "a
// tank looked like it was just driving into a rock and soldiers were just standing on the edge of a cliff. We should
// come up with predefined paths that work properly in these benchmarks. You know, a tank going along a road ... We
// need coordinated, scripted battles").
//
// One stage, shared by the server's bots (bots.cpp, the assault: who does what, when) and the player's camera
// (benchmark.cpp, the assault shots: where to film from): the dirt road from the US base's Sherman (its spawner at
// -244.7 -259.8, there every round whoever holds the flags) south out of the base, through the valley below the
// Allied bunker and up to it, its centreline every 4 m (x, ground height, z) as tools/bench/road_route.py finds it in
// the level's own ground material map (TerrainMaterialMap's "Dirt") and heights (Heightfield-000): 260 m, 3 to 5 m to
// the road's edge. A bot takes that Sherman as the round starts and drives it down the road, out of the base, to its
// park (172 m, the valley's flat floor), and waits there; at the cue it drives on up the valley (to 230 m: 58 m in
// 15 s) with five US soldiers behind it, while five Japanese soldiers hold the bunker's edge 12 m above it; every
// shell, rocket and grenade at a set time, at a set mark (the bunker's propane tanks, explosive oil drums, sandbags).
// Then it drives back to its park, and turns there to face down the road, for the next cue.
// The actors take no damage while it plays (the damage hooks in bots.cpp), so it plays the same each run.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace bf1943::bench_script {

struct P {
  float x, y, z;
};

// The road's centreline from the Sherman's spawn (x, ground y, z), 4 m apart.
inline constexpr P kRoad[] = {
    {-244.0f, 181.7f, -257.1f}, {-244.0f, 181.7f, -253.1f}, {-244.0f, 181.7f, -249.1f}, {-244.0f, 181.7f, -245.1f},
    {-244.0f, 181.7f, -241.1f}, {-244.0f, 181.7f, -237.1f}, {-244.0f, 181.7f, -233.1f}, {-244.1f, 181.6f, -229.1f},
    {-244.6f, 181.6f, -225.2f}, {-245.4f, 181.5f, -221.3f}, {-246.8f, 181.6f, -217.5f}, {-248.7f, 181.8f, -214.0f},
    {-250.9f, 182.2f, -210.6f}, {-253.0f, 182.7f, -207.3f}, {-255.2f, 183.3f, -203.9f}, {-257.4f, 183.9f, -200.6f},
    {-259.5f, 184.4f, -197.1f}, {-261.3f, 185.0f, -193.6f}, {-263.1f, 185.6f, -190.0f}, {-264.7f, 186.1f, -186.4f},
    {-266.2f, 186.7f, -182.6f}, {-267.5f, 187.3f, -178.9f}, {-268.6f, 187.8f, -175.0f}, {-269.3f, 188.2f, -171.1f},
    {-269.7f, 188.5f, -167.1f}, {-269.9f, 188.8f, -163.1f}, {-269.7f, 189.1f, -159.1f}, {-269.3f, 189.3f, -155.1f},
    {-268.7f, 189.6f, -151.2f}, {-268.0f, 189.7f, -147.2f}, {-267.3f, 189.7f, -143.3f}, {-266.3f, 189.4f, -139.4f},
    {-265.2f, 189.0f, -135.6f}, {-263.6f, 188.5f, -131.9f}, {-261.4f, 187.9f, -128.6f}, {-259.0f, 187.3f, -125.4f},
    {-256.3f, 186.7f, -122.5f}, {-253.2f, 186.1f, -120.0f}, {-249.8f, 185.5f, -117.8f}, {-246.3f, 185.0f, -115.9f},
    {-242.5f, 184.5f, -114.5f}, {-238.7f, 184.2f, -113.4f}, {-234.9f, 184.0f, -112.3f}, {-231.1f, 183.8f, -110.9f},
    {-227.6f, 183.8f, -108.9f}, {-224.4f, 184.1f, -106.6f}, {-221.5f, 184.2f, -103.8f}, {-218.9f, 184.2f, -100.8f},
    {-216.7f, 184.1f, -97.5f}, {-214.7f, 184.3f, -94.0f}, {-212.7f, 184.5f, -90.5f}, {-210.5f, 184.7f, -87.2f},
    {-208.1f, 185.2f, -84.0f}, {-205.8f, 185.7f, -80.8f}, {-203.5f, 186.3f, -77.5f}, {-201.6f, 187.0f, -73.9f},
    {-200.1f, 187.9f, -70.2f}, {-198.7f, 188.8f, -66.5f}, {-197.2f, 189.6f, -62.8f}, {-195.4f, 190.1f, -59.2f},
    {-193.6f, 190.4f, -55.7f}, {-191.8f, 190.7f, -52.1f}, {-190.2f, 191.2f, -48.4f}, {-189.0f, 191.9f, -44.6f},
    {-188.3f, 192.8f, -40.6f}, {-187.8f, 194.0f, -36.7f},
};
inline constexpr size_t kRoadPoints = sizeof(kRoad) / sizeof(kRoad[0]);

// The road's length to each point (metres).
inline float RoadS(size_t i) {
  float s = 0;
  for (size_t k = 1; k <= i && k < kRoadPoints; ++k) s += std::hypot(kRoad[k].x - kRoad[k - 1].x, kRoad[k].z - kRoad[k - 1].z);
  return s;
}
inline float RoadLength() { return RoadS(kRoadPoints - 1); }

// The place `s` metres along the road and `side` metres to its right (looking along it), on the road's ground; `dir`
// its way there (x, z). Before its start and past its end the first and last stretch go on straight.
inline void RoadAt(float s, float side, float out[3], float dir[2] = nullptr) {
  size_t i = 0;
  float at = 0;
  for (; i + 2 < kRoadPoints; ++i) {
    const float len = std::hypot(kRoad[i + 1].x - kRoad[i].x, kRoad[i + 1].z - kRoad[i].z);
    if (at + len >= s) break;
    at += len;
  }
  const P& a = kRoad[i];
  const P& b = kRoad[i + 1];
  const float len = std::max(std::hypot(b.x - a.x, b.z - a.z), 1e-3f);
  const float f = (s - at) / len, dx = (b.x - a.x) / len, dz = (b.z - a.z) / len;
  // Right of the way along it: (dz, -dx) with forward (-sin yaw, cos yaw) and right (cos yaw, sin yaw).
  const float rx = dz, rz = -dx;
  out[0] = a.x + (b.x - a.x) * f + rx * side;
  out[1] = a.y + (b.y - a.y) * std::clamp(f, 0.0f, 1.0f);
  out[2] = a.z + (b.z - a.z) * f + rz * side;
  if (dir) dir[0] = dx, dir[1] = dz;
}

// How far along the road the point nearest `p` is (metres; the nearest stretch's), and how far off it (`off`).
inline float RoadProject(const float p[3], float* off = nullptr) {
  float best = 1e9f, best_s = 0, at = 0;
  for (size_t i = 0; i + 1 < kRoadPoints; ++i) {
    const P& a = kRoad[i];
    const P& b = kRoad[i + 1];
    const float vx = b.x - a.x, vz = b.z - a.z, len2 = vx * vx + vz * vz, len = std::sqrt(len2);
    float f = len2 > 0 ? ((p[0] - a.x) * vx + (p[2] - a.z) * vz) / len2 : 0;
    if (i > 0) f = std::max(f, 0.0f);
    if (i + 2 < kRoadPoints) f = std::min(f, 1.0f);
    const float qx = a.x + vx * f, qz = a.z + vz * f, d = std::hypot(p[0] - qx, p[2] - qz);
    if (d < best) best = d, best_s = at + f * len;
    at += len;
  }
  if (off) *off = best;
  return best_s;
}

// The Sherman's spawn (its spawner's place: the one the bot takes as the round starts).
inline constexpr P kTankSpawn = {-244.7f, 181.7f, -259.8f};

// The timeline, seconds from the cue (the player's game asks for it 2 s before the first assault shot: the
// benchmark's cue.txt, AssaultCue): the soldiers spawned on their marks at 0, the tank off from its park at 1.5.
inline constexpr float kTankStart = 172.0f;  // its park: the valley's flat floor, metres along the road
inline constexpr float kTankStop = 230.0f;   // where it stops, in the valley 30 m below the bunker's edge
inline constexpr float kTankSpeed = 4.0f;    // metres a second
inline constexpr float kTankGo = 1.5f;
inline constexpr float kLength = 29.0f;      // the soldiers go back to the bots' own play after this (the shots: 2 + 26 s)

// The tank's shells, at these times, at these marks: the bunker's propane tanks and oil drums, a sandbag.
struct Shot {
  float t;
  P at;
};
inline constexpr Shot kTankShots[] = {
    {7.0f, {-176.5f, 202.3f, -38.9f}},   // a propane tank
    {12.0f, {-170.0f, 201.7f, -40.5f}},  // the oil drums
    {17.0f, {-173.0f, 202.2f, -43.8f}},  // the other propane tank
    {23.0f, {-167.9f, 201.4f, -42.7f}},  // the last oil drum
    {27.0f, {-155.9f, 201.8f, -38.8f}},  // the sandbags behind
};

// The US squad: each one's place behind the moving tank (metres behind it, metres to the road's right), its place
// once the tank has stopped (behind it, the tank its cover), its push up the road at kPush (0: stays), and what it
// carries into the fight.
enum class Role { kRifle, kAntiTank, kRifleGrenade, kAny };
struct Squad {
  float behind, side;       // following the tank
  float stop_s, stop_side;  // the tank stopped
  float push_s, push_side;  // the riflemen's push up the road at kPush (0: stays)
  Role role;
};
inline constexpr float kPush = 20.0f;
inline constexpr Squad kSquad[] = {
    {7.0f, 1.5f, 223.0f, 1.6f, 250.0f, 1.2f, Role::kRifle},
    {7.0f, -1.5f, 223.0f, -1.6f, 247.0f, -1.2f, Role::kRifle},
    {11.0f, 1.5f, 219.0f, 1.6f, 0, 0, Role::kAntiTank},
    {11.0f, -1.5f, 219.0f, -1.6f, 0, 0, Role::kRifleGrenade},
    {15.0f, 0.0f, 215.0f, 0.0f, 0, 0, Role::kAny},
};
inline constexpr size_t kSquadSize = sizeof(kSquad) / sizeof(kSquad[0]);

// The Japanese: the bunker's edge over the valley (level ground, each with a clear line to the tank's stop and the
// squad behind it: the heights' own rays).
struct Defender {
  P at;
  Role role;
};
inline constexpr Defender kDefenders[] = {
    {{-177.0f, 201.0f, -43.0f}, Role::kRifle},     // the grenade thrower
    {{-174.0f, 201.2f, -46.5f}, Role::kRifle},
    {{-180.0f, 201.3f, -37.0f}, Role::kAntiTank},  // its rockets at the tank
    {{-171.5f, 201.3f, -46.5f}, Role::kRifle},
    {{-179.0f, 201.3f, -38.0f}, Role::kAny},
};
inline constexpr size_t kDefenderCount = sizeof(kDefenders) / sizeof(kDefenders[0]);

// The heavy weapons' and grenades' times: who (squad index, or 100 + defender index), when, at what.
struct Heavy {
  int who;
  float t;
  bool grenade;  // a thrown grenade (else the anti-tank weapon or the rifle grenade the role carries)
  P at;          // the mark (when `target` is -1)
  int target;    // -1 the mark, 0..4 a squad member, 10 the tank
};
inline constexpr Heavy kHeavies[] = {
    {102, 10.0f, false, {}, 10},                          // the Japanese rocket at the Sherman
    {2, 13.0f, false, {-167.9f, 201.6f, -42.7f}, -1},     // the bazooka at the oil drum
    {3, 15.0f, false, {-177.0f, 201.6f, -43.0f}, -1},     // a rifle grenade at the edge
    {102, 21.0f, false, {}, 10},
    {3, 22.0f, false, {-174.0f, 201.8f, -46.5f}, -1},
    {2, 24.0f, false, {-155.9f, 201.9f, -38.8f}, -1},     // the bazooka at the sandbags
    {0, 24.5f, true, {-178.0f, 201.4f, -42.5f}, -1},      // the riflemen's grenades up onto the edge, from 13 m
    {1, 25.5f, true, {-175.0f, 201.4f, -45.5f}, -1},
    {100, 26.5f, true, {}, 0},                            // a Japanese grenade back down at them
};

// ---------------------------------------------------------------------------------------------- the feature flight

// Feature cost's camera (benchmark.cpp Cam::kTour): one slow lap of Guadalcanal's middle over the whole scene, so each
// feature is turned off and on while the camera glides on over another part of the island, never jumping back
// (TekRantGaming, 18 Dec 2026, of the still view it had: "It tries to pan and then bounces back"). The loop passes the
// Allied bunker, the village, the Axis bunker, the outpost and the hill; it is closed (the last point joins the first).
// From the level's ground (tools/bench/tour_route.py, 972 m): x, the camera's height (30 m over the highest ground within
// 35 m, eased over hills: 33 to 78 m over the ground under it), z, and the ground's height round it (what it looks
// down at), every 20 m.
//   python -I tools/bench/tour_route.py bf/assets "--via=-148,-24;40,-10;41,65;95,208;-60,230;-168,164;-80,54"
struct TourPoint {
  float x, y, z, ground;
};
inline constexpr TourPoint kTour[] = {
    {-148.0f, 244.1f, -24.0f, 191.7f}, {-130.0f, 242.1f, -31.6f, 190.0f}, {-110.2f, 240.1f, -33.8f, 185.7f},
    {-90.2f, 237.5f, -34.4f, 179.7f}, {-70.2f, 233.6f, -34.1f, 176.7f}, {-50.2f, 229.5f, -33.0f, 174.6f},
    {-30.3f, 225.9f, -31.0f, 172.9f}, {-10.5f, 223.2f, -28.1f, 171.5f}, {9.0f, 220.8f, -24.0f, 170.8f},
    {28.0f, 218.7f, -17.7f, 171.0f}, {43.3f, 217.0f, -5.4f, 173.6f}, {45.6f, 217.0f, 14.2f, 177.0f},
    {42.3f, 219.1f, 33.9f, 180.1f}, {40.0f, 221.5f, 53.7f, 182.8f}, {43.2f, 223.9f, 73.4f, 183.4f},
    {50.7f, 226.4f, 91.9f, 183.2f}, {59.7f, 229.0f, 109.7f, 183.1f}, {69.3f, 231.7f, 127.3f, 183.0f},
    {78.9f, 234.0f, 144.9f, 183.9f}, {87.8f, 235.2f, 162.8f, 187.2f}, {95.0f, 235.6f, 181.4f, 192.2f},
    {97.4f, 236.0f, 201.1f, 196.8f}, {86.2f, 236.3f, 216.9f, 200.1f}, {68.1f, 236.5f, 225.3f, 199.7f},
    {48.7f, 236.5f, 230.1f, 195.7f}, {28.9f, 236.5f, 232.9f, 190.5f}, {8.9f, 236.2f, 234.4f, 185.4f},
    {-11.1f, 235.1f, 234.7f, 181.0f}, {-31.0f, 234.0f, 233.8f, 177.6f}, {-50.9f, 233.6f, 231.6f, 175.4f},
    {-70.5f, 235.7f, 227.5f, 173.6f}, {-89.6f, 238.6f, 221.5f, 172.4f}, {-108.1f, 241.5f, 214.1f, 171.9f},
    {-126.0f, 244.4f, 205.2f, 171.9f}, {-143.0f, 247.6f, 194.7f, 174.9f}, {-158.1f, 251.5f, 181.6f, 178.7f},
    {-167.9f, 255.5f, 164.5f, 183.6f}, {-162.0f, 258.8f, 145.9f, 189.4f}, {-148.7f, 259.8f, 131.0f, 193.5f},
    {-134.0f, 259.8f, 117.5f, 197.0f}, {-118.9f, 259.8f, 104.4f, 198.7f}, {-104.0f, 259.0f, 91.0f, 200.1f},
    {-90.3f, 257.5f, 76.5f, 200.9f}, {-80.6f, 256.0f, 59.1f, 200.4f}, {-85.0f, 254.5f, 40.3f, 199.7f},
    {-98.2f, 253.0f, 25.3f, 196.7f}, {-113.3f, 251.4f, 12.2f, 192.9f}, {-128.9f, 249.0f, -0.3f, 193.0f},
    {-143.8f, 245.9f, -13.7f, 192.7f},
};
inline constexpr size_t kTourPoints = sizeof(kTour) / sizeof(kTour[0]);

}  // namespace bf1943::bench_script
