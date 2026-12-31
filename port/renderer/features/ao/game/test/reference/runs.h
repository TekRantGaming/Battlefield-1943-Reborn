// The cases of the comparison with NativeXRenderer's own occlusion and light (run.py --reference), for our program
// (test_effects.cpp) and for theirs (reference.cpp).
#pragma once
#include <cstdint>

namespace ao_reference {

struct Case {
  const char* name;
  const char* settings;  // the cvars' names and values
  uint32_t frames;       // the last one's picture counts
  bool vote;             // the camera's vote is there: the noise turns and last frame's result is used
};

// The menu's presets, each effect alone, the menu's other choices, and what a renderer with a vote would do.
constexpr Case kCases[] = {
    {"medium", "native_ao_mode=1,native_ao_samples=1,native_ao_quality=half,native_gi_mode=1,native_gi_quality=1,native_gi_distance=1", 1, false},
    {"high", "native_ao_mode=1,native_ao_samples=2,native_ao_quality=auto,native_gi_mode=1,native_gi_quality=2,native_gi_distance=2", 1, false},
    {"ultra", "native_ao_mode=1,native_ao_samples=3,native_ao_quality=full,native_gi_mode=1,native_gi_quality=3,native_gi_distance=3", 1, false},
    {"occlusion", "native_ao_mode=1,native_ao_samples=3,native_ao_quality=full,native_gi_mode=0", 1, false},
    {"occlusion_light", "native_ao_mode=1,native_ao_samples=2,native_ao_quality=full,native_ao_strength=1,native_gi_mode=0", 1, false},
    {"occlusion_middle", "native_ao_mode=1,native_ao_samples=1,native_ao_quality=full,native_ao_strength=2,native_gi_mode=0", 1, false},
    {"light", "native_ao_mode=0,native_gi_mode=1,native_gi_quality=3,native_gi_distance=3", 1, false},
    {"light_near", "native_ao_mode=0,native_gi_mode=1,native_gi_quality=2,native_gi_distance=1", 1, false},
    {"high_vote", "native_ao_mode=1,native_ao_samples=2,native_ao_quality=auto,native_gi_mode=1,native_gi_quality=2,native_gi_distance=2", 5, true},
    {"ultra_vote", "native_ao_mode=1,native_ao_samples=3,native_ao_quality=full,native_gi_mode=1,native_gi_quality=3,native_gi_distance=3", 5, true},
};
constexpr int kTimed = 3;  // the first ones, the presets
constexpr uint32_t kTimedFrames = 200;

// What scene.txt says: the targets' size, the render scale, the projection as in gtao.h, the viewport's depth range, the
// frame number each case began with and the occlusion's radius that the renderer works out of the depth's curve.
struct Scene {
  uint32_t width = 0, height = 0;
  float scale = 1.0f, px = 0.0f, py = 0.0f, a = 0.0f, b = 0.0f, z_min = 1.0f, z_max = 0.0f;
};

}  // namespace ao_reference
