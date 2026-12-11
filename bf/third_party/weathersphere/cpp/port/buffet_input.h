// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// Rough air in cloud on a pad's sticks (the buffeting): a vehicle's sticks nudged as the bumps come while it is inside
// a cloud. The caller reads the pad and the cloud's density at the eye, calls BuffetSticks, and writes the sticks back.
// A thin C++ face over WeatherSphere's Rust core (crates/weathersphere-core/src/buffet.rs; C: ws_buffet_sticks in
// weathersphere.h): link weathersphere::port, which brings weathersphere::ffi.
#pragma once

#include <cstdint>

namespace weathersphere {

// A pad's two sticks, as XInput gives them (-32768 to 32767).
struct Sticks {
  int16_t lx = 0, ly = 0;  // the left stick
  int16_t rx = 0, ry = 0;  // the right stick
};

// The sticks with the buffeting added. `t`: seconds on a steady clock (any start); `rough`: how rough the air is,
// 0 to 1 (the cloud's density at the eye). At `rough` of 0.02 or less the sticks come back as they are.
//
// The left stick: a slow wander of up to a tenth of its travel and, every second or two, a bump of up to a third of it
// for a fifth of a second. The right stick (on a plane its elevator and ailerons): the same kind of wander and bumps at
// their own pace; a game takes nothing from a stick within about a quarter of its travel of the middle, so on a stick
// at rest the nudge starts from that edge (0.265, XInput's own dead zone for the right stick), and on a stick held
// past it the nudge is added as it is.
Sticks BuffetSticks(const Sticks& in, double t, float rough);

}  // namespace weathersphere
