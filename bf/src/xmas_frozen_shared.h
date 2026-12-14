// Wake Island Frozen (docs/CHRISTMAS-FROZEN.md; TekRantGaming, 13 Dec 2026: "the map features a lagoon in the center i
// want us to freeze the water make it walkable for players"): the lagoon's ice, as the server, every player's game and
// the bots see it. No game, no guest memory here: the level's build (xmas_frozen.cpp), the soldiers' slip and the
// bots read the same table, so they agree on every PC.
#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

namespace bf1943::frozen {

// The level: a built-in level variant (level_variants.cpp) of Wake Island, built from the player's own files.
constexpr const char* kFolder = "wake_island_frozen";
constexpr const char* kBaseFolder = "wake_island_s";
constexpr const char* kLevel = "Levels/Wake_island_frozen";
constexpr const char* kBaseLevel = "Levels/Wake_island_s";
constexpr const char* kTitle = "Wake Island";  // its title everywhere (bots' data, map art, the browser): Wake Island's

// Wake Island's sea (its water mesh) and the ice's top: the ice's ground is raised to 215.4 m, 40 cm over the water, so
// the water never shows through it far off (a 24 bit depth buffer's step at 500 m is about 15 cm).
constexpr float kSea = 215.0f;
constexpr float kIceTop = 215.4f;

// Wake Island's heightfield (Wake_island_s.Heightfield-000.res): 2048 x 2048 samples over x and z -1024 to 1024 (a
// sample (r, c) at x = -1024 + c * 2048 / 2047, z = -1024 + r * 2048 / 2047; rows z, cells x). The build checks it.
constexpr int kSide = 2048;
constexpr double kMin = -1024.0, kSpan = 2048.0;

#include "xmas_frozen_area.inc"  // kIceRuns: tools/xmas_frozen/area.py

// The ice's samples as a bitmap (built once: 512 KB).
inline const std::vector<uint64_t>& IceBits() {
  static const std::vector<uint64_t> bits = [] {
    std::vector<uint64_t> b(size_t(kSide) * kSide / 64);
    for (const auto& run : kIceRuns)
      for (int c = run[1]; c <= run[2]; ++c) {
        const size_t i = size_t(run[0]) * kSide + size_t(c);
        b[i >> 6] |= uint64_t(1) << (i & 63);
      }
    return b;
  }();
  return bits;
}
inline bool IceSample(int r, int c) {
  if (r < 0 || c < 0 || r >= kSide || c >= kSide) return false;
  const size_t i = size_t(r) * kSide + size_t(c);
  return (IceBits()[i >> 6] >> (i & 63)) & 1;
}
// Whether the ground at world x, z is ice (its nearest heightfield sample).
inline bool IceAt(double x, double z) {
  const double f = (kSide - 1) / kSpan;
  return IceSample(int(std::lround((z - kMin) * f)), int(std::lround((x - kMin) * f)));
}

// ---- the soldiers' slip (docs/CHRISTMAS-FROZEN.md "Tuning"). The game moves a soldier's velocity toward the one it
// wants by a share each tick (tick_rate.cpp sub_8291A390: on the ground 0.1 to speed up, 0.8 to stop, at 30 ticks a
// second). On the ice the shares are smaller, so a soldier takes longer to get going, slides on when it stops or turns,
// and stays steerable: a speeding up share is multiplied by kIceSpeedUp, and none is over kIceMost (the stop: from a
// run, about 5 m of slide).
constexpr float kIceSpeedUp = 0.5f;   // 0.1 -> 0.05 a tick: about half a second to full speed
constexpr float kIceMost = 0.045f;    // 0.8 -> 0.045 a tick: a run's stop slides about 4 to 5 m in a second and a half
constexpr float kIceSpeedUpBelow = 0.3f;  // the shares under this are speeding up (or steering) ones
// A ground share on the ice (at the Xbox's 30 ticks a second; tick_rate.cpp scales it to the tick rate after).
inline float IceShare(float share) {
  if (!(share > 0.0f && share < 1.0f)) return share;
  const float s = share < kIceSpeedUpBelow ? share * kIceSpeedUp : share;
  return s < kIceMost ? s : kIceMost;
}

// ---- the vehicles' slip: the ice's ground material (the level's material map: Rock, which nothing else on the map
// uses then) with less grip in the level's physics materials (materials_xenon.dbx, MaterialPropertyPhysicsData).
constexpr const char* kIceMaterial = "Rock";
constexpr const char* kIceMaterialElsewhere = "Stone";  // Wake Island's few Rock cells away from the ice
constexpr float kIceFriction = 0.4f;  // the friction modifiers (1 elsewhere; 0.2 left the jeep all but unsteerable: run f11)

}  // namespace bf1943::frozen
