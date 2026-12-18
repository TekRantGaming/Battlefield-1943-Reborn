// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// A storm's intensity wandering on a timer (D522). The user, 14 Dec 2026: "when dynamic storm is enabled, this should
// follow the atmospherekit's measured weather changes, so it can randomly curve between light, medium, heavy, and full
// based on the same timer."
//
// AtmosphereKit's weather changes (docs/runtime.md section 6, `random_interval`; the weather-spec-package.md,
// "UPDATE 2026-12-14: random weather changes"): a timer runs in real seconds; when it passes the interval, a preset
// is picked by weight, the next interval is drawn, and the weather goes from where it is now (the blended state) to
// the pick over interval x transition. What is from the reference data and what is chosen:
// - the interval, uniform 200 to 300 s [decoded; the live intervals 212, 254 and 264 s fit];
// - the change over 0.35 x the interval, 70 to 105 s, from the blended state [decoded, live];
// - the blend's alpha linear in time; the clouds, wind and fog by quad_in_out(alpha), the rain, snow and thunder by
//   quad_in_out(alpha)^3.1, so they lag the clouds [decoded, live];
// - no filters: no avoid-repeat, no cloud-shift filter, no multipliers, so a pick may be the same step [decoded];
// - the pool, Soft and Storm - Light to Full (the user: "Yes, include Soft": Soft the calm between storms), with even
//   weights [chosen: the reference data has only full storms]. (Its rain climate was seen going Light Rain, Rain,
//   Thunderstorm; random picks only here, no sequence.)
//
// Here the presets are one storm line's Storm - Light to Storm - Full (weather_presets.h). The level said is the one
// the thunder has gone more than halfway to, so the lightning's step (D521) changes with the thunder's curve.
// Engine-independent: whoever runs the weather (a match's host) steps it and sends what it gives.
#pragma once

#include <cstdint>

#include "port/weather_presets.h"

namespace weathersphere {

struct WanderConfig {
  double interval_min = 200.0, interval_max = 300.0;  // seconds (the reference data's)
  double transition = 0.35;                           // of the interval (measured)
  float weights[kLevelCount] = {1, 1, 1, 1, 1};       // Soft and Light to Full, even (chosen)
  bool soft_ends = true;
};

class StormWander {
 public:
  // Starts on `line` (a storm line) from the weather `now`, said as `level` (a level of the line, or kLevelCustom),
  // with nothing changing until the first interval has run.
  void Start(int line, int level, const PresetValues& now, uint64_t seed, const WanderConfig& config);
  // Runs `dt` seconds; true when a new change began (its pick in To()).
  bool Step(double dt);

  bool started() const { return started_; }
  int Line() const { return line_; }
  int From() const { return from_; }
  int To() const { return to_; }
  int Level() const;                       // the level said now
  const PresetValues& Now() const { return now_; }
  double Interval() const { return interval_; }
  double Duration() const { return duration_; }  // the change's length (0: none yet)
  double Alpha() const;                    // how far the change is, 0 to 1

  // quad_in_out (AtmosphereKit): 2a^2 below a half, else 1 - (2 - 2a)^2 / 2.
  static float QuadInOut(float a);
  // The rain's precipitation (0 to 1) from the weather and back (weather_presets: weather = 0.55 + 0.4 x, where
  // smoothstep(x) is the precipitation).
  static float Precipitation(float weather);
  static float WeatherOf(float precipitation);

 private:
  double Uniform();
  int Pick();
  void Blend();

  bool started_ = false;
  int line_ = kLineCustom, from_ = kLevelCustom, to_ = kLevelCustom;
  PresetValues a_{}, b_{}, now_{};
  double timer_ = 0, interval_ = 0, duration_ = 0, since_ = 0;
  uint64_t rng_ = 0;
  WanderConfig config_;
};

}  // namespace weathersphere
