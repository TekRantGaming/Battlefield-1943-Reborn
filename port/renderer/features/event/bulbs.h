// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas.cpp of 1943 Reborn 0.4.8.12 (D539; MIT, LICENSE-NativeXRenderer beside this file).
//
// The event's bulbs as lamps of the night's pass: they light what is near them, each in its own colour, at any hour, and
// beat as their glass does. A level has over a thousand and a view shows few, so only those are made that the view of
// the frame can show.
#pragma once

#include <cstdint>
#include <vector>

#include "../weather/game/night_view.h"
#include "common.h"

namespace bf::render::event {

struct Bulb {
  float at[3];
  uint8_t colour;  // 0 red, 1 gold, 2 blue, 3 green
  float glow;      // its glass's (kPS of decorations.cpp), which holds its beat
};

// A point light at each of the tinsel's bulbs: `strength` times its twinkle at `seconds` of the glass's clock, reaching
// `range` metres. Its glass has the pass's bloom of `halo`: at dusk its light on the ground is faint.
void bulb_lamps(const std::vector<Bulb>& bulbs, const weather::LampsInView& view, float seconds, float strength,
                float range, float halo, std::vector<NightLamp>& out);

// The palms' strings of bulbs, which are drawn on the trunks (palms.h), as `count` lights up each trunk, from a metre up
// to `height` metres along its up axis, each a little off the trunk on another side, with a colour and a beat of its own
// (from where the palm stands). `places`: each palm's foot and up axis, 6 floats.
void palm_lamps(const std::vector<float>& places, const weather::LampsInView& view, float seconds, float strength,
                float range, float height, int count, std::vector<NightLamp>& out);

}  // namespace bf::render::event
