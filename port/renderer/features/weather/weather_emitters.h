// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and NOTICE in this folder.
//
// The weather's emitters of a step: what the rain, its splashes, the drips and run off, the snow and the sleet ask of
// the weather's particles (particles.h) now. Written from 0.4.8.12's ApplyWeatherParticles (NativeXRenderer's
// renderer.cpp, MIT), which takes each emitter's numbers from WeatherSphere's core and changes them by the game's
// settings. Plain numbers in and out, no GPU: the test's reference program compiles this file too, so that both
// programs give their particles the same emitters.

#pragma once

#include <cstdint>

namespace bf::render::weather {

// The settings (native_x_renderer_ and the name), with 0.4.8.12's defaults.
struct ParticleSettings {
  bool rain = true;                  // particle_rain
  bool splashes = true;              // particle_splashes (with the rain)
  bool drips = true;                 // particle_drips
  bool snow = true;                  // particle_snow
  bool sleet = true;                 // particle_sleet
  bool snow_blowing = false;         // snow_blowing
  bool snow_stuck = true;            // snow_stuck
  bool opening_drips = true;         // opening_drips
  bool splash_one_event = true;      // splash_one_event
  bool splash_crisp = true;          // splash_crisp
  bool splash_dense = true;          // splash_dense
  bool splash_soft = true;           // splash_soft
  bool splash_presence = true;       // splash_presence
  bool splash_kit = true;            // splash_kit
  bool eave_drips_seen = true;       // eave_drips_seen
  bool clear_water = true;           // particle_clear_water
  bool rain_width_measured = true;   // rain_width_measured
  bool rain_kit_volume = false;      // rain_kit_volume
  bool snow_measured = true;         // snow_measured
  bool snow_look_measured = true;    // snow_look_measured
  bool snow_dense = true;            // snow_dense
  bool snow_one_look = true;         // snow_one_look
  bool snow_count_measured = false;  // snow_count_measured
  bool snow_to_ground = true;        // snow_to_ground
  double snow_count_scale = 0.5;     // snow_count_scale
  double quality = 1.0;              // particle_quality
};

// The weather at the eye as the fog pass has it (Sky::ParticleWorldNow).
struct ParticleWeather {
  bool known = false;  // the fog pass ran these two frames
  float rain = 0.0f, snow = 0.0f, wet = 0.0f;
  float wind_way[2] = {}, wind_speed = 0.0f;
  bool ground_known = false;    // the ground's height under the eye
  float eye_above_ground = 0.0f;  // metres
};

struct ParticleEmitters {
  static constexpr int kBolts = 2, kKinds = 14, kMost = kBolts + kKinds;
  float numbers[kMost][13][4] = {};  // WeatherParticles::Emitter's
  uint32_t slots[kMost] = {};
  float rates[kMost] = {};  // spawned a second (the bolts': 0, one is spawned a strike)
  int count = 0;            // 2: the bolts alone
  float gust = 1.0f;        // the wind's gust now
  float wind_speed = 0.0f;  // m/s with it
  float drift[2] = {};      // the drops' share of the wind along the world's x and z
};
ParticleEmitters particle_emitters(const ParticleWeather& weather, double seconds, const ParticleSettings& settings);

}  // namespace bf::render::weather
