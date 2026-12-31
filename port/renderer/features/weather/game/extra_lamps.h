// Lamps another feature gives the night's pass, shining at any hour: the Christmas event's bulbs (features/event),
// as NativeXRenderer 0.4.8.12's renderer.cpp gives them (D539).
//
// One thread, the one that draws. `wanted` is for the next frame on.
#pragma once

#include <functional>
#include <vector>

#include "../../api/api.h"
#include "night_view.h"

namespace bf::render::weather {

struct ExtraLamps {
  bool wanted = false;  // the night's pass runs for them by day too
  // While they shine, every light glows in the air: the air's scatter a metre at least, and at most this share of a
  // light's range is where its glow there ends (NightSettings::air, the last two).
  float air = 0.0f, reach = 1.0f;
  // The night's pass asks for them once it has the frame's camera: they go to the end of `lamps`. A giver of many leaves
  // out those for which LampsInView::may_show says no.
  std::function<void(const LampsInView& view, std::vector<api::NightLamp>& lamps)> add;
};

inline ExtraLamps& extra_lamps() {
  static ExtraLamps lamps;
  return lamps;
}

}  // namespace bf::render::weather
