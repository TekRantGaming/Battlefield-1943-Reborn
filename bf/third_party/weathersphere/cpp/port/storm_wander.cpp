// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// A storm's intensity wandering on a timer (D522): storm_wander.h.
#include "port/storm_wander.h"

#include <algorithm>
#include <cmath>

namespace weathersphere {

float StormWander::QuadInOut(float a) {
  a = std::clamp(a, 0.0f, 1.0f);
  return a < 0.5f ? 2.0f * a * a : 1.0f - (2.0f - 2.0f * a) * (2.0f - 2.0f * a) / 2.0f;
}

float StormWander::Precipitation(float weather) {
  const float x = std::clamp((weather - 0.55f) / 0.4f, 0.0f, 1.0f);
  return x * x * (3.0f - 2.0f * x);
}

float StormWander::WeatherOf(float precipitation) {
  // The smoothstep's inverse: x = 0.5 - sin(asin(1 - 2p) / 3).
  const float p = std::clamp(precipitation, 0.0f, 1.0f);
  const float x = 0.5f - std::sin(std::asin(1.0f - 2.0f * p) / 3.0f);
  return 0.55f + 0.4f * std::clamp(x, 0.0f, 1.0f);
}

double StormWander::Uniform() {
  // splitmix64
  uint64_t z = (rng_ += 0x9e3779b97f4a7c15ull);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  z ^= z >> 31;
  return double(z >> 11) / double(1ull << 53);
}

int StormWander::Pick() {
  // By weight, repeats allowed (the reference data has no avoid-repeat filter).
  float total = 0;
  for (int l = 0; l < kLevelCount; ++l) total += std::max(0.0f, config_.weights[l]);
  if (total <= 0) return kLevelFull;
  double r = Uniform() * total;
  for (int l = 0; l < kLevelCount; ++l) {
    r -= std::max(0.0f, config_.weights[l]);
    if (r < 0) return l;
  }
  return kLevelFull;
}

void StormWander::Start(int line, int level, const PresetValues& now, uint64_t seed, const WanderConfig& config) {
  started_ = true;
  line_ = line, from_ = to_ = level;
  a_ = b_ = now_ = now;
  rng_ = seed;
  config_ = config;
  if (config_.interval_max < config_.interval_min) std::swap(config_.interval_min, config_.interval_max);
  config_.interval_min = std::max(1.0, config_.interval_min);
  config_.transition = std::clamp(config_.transition, 0.0, 1.0);
  timer_ = 0, duration_ = 0, since_ = 0;
  interval_ = config_.interval_min + (config_.interval_max - config_.interval_min) * Uniform();
}

double StormWander::Alpha() const { return duration_ > 0 ? std::clamp(since_ / duration_, 0.0, 1.0) : 1.0; }

int StormWander::Level() const {
  if (from_ == to_) return to_;
  return QuadInOut(float(Alpha())) >= std::pow(0.5f, 1.0f / 3.1f) ? to_ : from_;  // the thunder past halfway
}

void StormWander::Blend() {
  const float a = QuadInOut(float(Alpha()));
  const float rain = std::pow(a, 3.1f);
  auto mix = [](float x, float y, float t) { return x + (y - x) * t; };
  now_.cloud_cover = mix(a_.cloud_cover, b_.cloud_cover, a);
  now_.wind = mix(a_.wind, b_.wind, a);
  now_.fog = mix(a_.fog, b_.fog, a);
  now_.temperature = mix(a_.temperature, b_.temperature, a);
  now_.dust = mix(a_.dust, b_.dust, a);
  // The rain by its own curve, in precipitation (a dust storm has none: its weather stays as it is).
  if (a_.weather < 0.55f && b_.weather < 0.55f) {
    now_.weather = mix(a_.weather, b_.weather, a);
  } else {
    now_.weather = WeatherOf(mix(Precipitation(a_.weather), Precipitation(b_.weather), rain));
    if (config_.soft_ends)
      now_.weather -= mix(std::max(0.55f - a_.weather, 0.0f), std::max(0.55f - b_.weather, 0.0f), a);
  }
}

bool StormWander::Step(double dt) {
  if (!started_ || dt <= 0) return false;
  timer_ += dt, since_ += dt;
  bool began = false;
  if (timer_ >= interval_) {
    timer_ = 0;
    a_ = now_;  // from the blended state
    from_ = Level();
    to_ = Pick();
    b_ = Values(line_, to_);
    interval_ = config_.interval_min + (config_.interval_max - config_.interval_min) * Uniform();
    duration_ = interval_ * config_.transition;
    since_ = 0;
    began = true;
  }
  if (duration_ > 0) Blend();
  return began;
}

}  // namespace weathersphere
