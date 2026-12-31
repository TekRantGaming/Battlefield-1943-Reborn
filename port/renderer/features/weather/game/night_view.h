// The night's lamps as a view shows them: the camera of the night's pass, how a lamp looks now, and which lamps are
// nearest and in view (../../night/night.h).
//
// NativeXRenderer 0.4.8.12's BuildNightCamera and NightToNdc (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia:
// LICENSE-NativeXRenderer).
#pragma once

#include <cmath>
#include <vector>

#include "../../api/api.h"
#include "../../night/night.h"
#include "scene_view.h"

namespace bf::render::weather {

struct NightView {
  SceneCamera camera;
  float width = 0.0f, height = 0.0f;  // the view's, in its targets' pixels
  // The size of the picture's texture over the part of it the view fills.
  float to_u = 1.0f, to_v = 1.0f;
};

// Which lamps a view can show: those whose light reaches into it, and those whose glass stands in it.
class LampsInView {
 public:
  explicit LampsInView(const float (&wvp)[4][4]);

  bool lights(const float at[3], float range) const {
    for (int p = 0; p < 5; ++p) {
      const float side = plane_[p][0] * at[0] + plane_[p][1] * at[1] + plane_[p][2] * at[2] + plane_[p][3];
      if (length_[p] > 0.0f && side < -range * length_[p]) return false;
    }
    return true;
  }
  // Where the view's picture has it: x and y over the last, which is how far ahead it is. Its glow is shown up to a
  // tenth outside the picture.
  bool shows(const float at[3], float (&clip)[3]) const {
    for (int i = 0; i < 3; ++i) clip[i] = row_[i][0] * at[0] + row_[i][1] * at[1] + row_[i][2] * at[2] + row_[i][3];
    return clip[2] > 0.2f && !(std::abs(clip[0] / clip[2]) > 1.1f) && !(std::abs(clip[1] / clip[2]) > 1.1f);
  }
  // Never no for a lamp that is one of the two: the test for a giver of many (extra_lamps.h), before it makes them.
  bool may_show(const float at[3], float range) const {
    const float ahead = row_[2][0] * at[0] + row_[2][1] * at[1] + row_[2][2] * at[2] + row_[2][3];
    const float beside = 0.11f * std::abs(ahead);
    for (int p = 0; p < 5; ++p) {
      const float side = plane_[p][0] * at[0] + plane_[p][1] * at[1] + plane_[p][2] * at[2] + plane_[p][3];
      if (length_[p] > 0.0f && side < -1.01f * range * length_[p] - beside) return false;
    }
    return true;
  }

 private:
  float row_[3][4];               // the camera's rows x, y and w
  float plane_[5][4], length_[5];  // the view's four sides and the eye's plane
};

// The camera's part of the pass's inputs; false when it is no camera.
bool night_camera(const NightView& view, NightFrame& f);

// How the lamps look at `seconds` of a clock: a flame flickers, a beacon turns, and the community's night gives them its
// colours.
void light_lamps(std::vector<api::NightLamp>& lamps, float seconds, const api::Disco& disco);

// The lights whose reach the view holds, the nearest first, and the lamps shown on the picture with their glow and
// flare. `f` has the camera.
void choose_lamps(const NightView& view, const NightFrame& f, const std::vector<api::NightLamp>& lamps,
                  std::vector<NightLight>& lights, std::vector<NightSprite>& sprites);

}  // namespace bf::render::weather
