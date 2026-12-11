// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// The weather state, and its encoding for the sync between a match's host and every player's game. A thin C++ face over
// WeatherSphere's Rust core (crates/weathersphere-core/src/codec.rs; C: ws_encode_change, ws_decode_world_answer,
// ws_decode_change, ws_encode_answer_body and the rest in weathersphere.h): link weathersphere::port, which brings
// weathersphere::ffi. The caller owns the sockets, the framing it shares with other messages, and its own flags.
//
// The wire (big endian; each part added later stands last, so a peer from before it sends and reads none):
//   ask     "BF43WRLD", version 1, flags (1: a change follows), the player's name and a key (each a length byte and
//           text), the caller's own fields; for a change (EncodeChange): day and night (a byte), then floats: hour, a
//           day's minutes, cloud cover, cloud rate, weather, distance fog, ground fog, wind; the cloud base's height
//           (a float, metres); the dynamic storm (a byte, 1 on); the storm's type (a byte, 0 a thunderstorm, 1 a
//           hurricane); the ground fog's depth and how sparse it is (floats). The caller may add its own after.
//   answer  "BF43WRLR", version 1, flags (1 day and night, 32 the weather system on, 64 the host says whether it is;
//           the caller's own in the other bits), then (EncodeAnswerBody) the same eight floats as they are now, the
//           clouds' two clocks as doubles (drift seconds, forming), the cloud base's height (a float), the dynamic
//           storm (a byte), the match's rules (tickets and the time limit in minutes, 16 bits each, 0 the level's own
//           and none; the round's seconds left, a float, -1 none), the storm's type (a byte), and the ground fog's
//           depth and sparseness (floats).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace weathersphere {

// What a match's host keeps, and what an admin sets.
struct WeatherSettings {
  bool day_night = false;      // the light, the shadows and the sky follow the clock
  float hour = 16.0f;          // the time of day, 0 to 24
  float day_minutes = 0.0f;    // minutes a whole day and night take; 0: the time stands still
  float cloud_cover = 0.35f;   // 0 to 1
  float cloud_rate = 0.33f;    // how fast the clouds form and change, 0 to 1
  float weather = 0.0f;        // 0 fair to 1 a storm: overcast, mist, far rain shafts, lightning
  float fog = 0.0f;            // the distance fog, 0 to 1
  float ground_fog = 0.0f;     // the ground fog, 0 to 1
  float ground_fog_height = 0.5f;   // the surface fog's depth, metres
  float ground_fog_sparse = 0.7f;   // how sparse its patches are, 0 everywhere to 1 a few
  float wind = 0.3f;           // 0 calm to 1 a gale: how far the rain leans
  float cloud_height = 250.0f; // the cloud base over the sea, metres
  bool dynamic_storm = false;  // the host builds a storm over the match and eases it (it sets the weather)
  int storm_type = 0;          // 0 a thunderstorm, 1 a hurricane
};

// Big endian floats and doubles; a value read that is not finite is taken as 0.
void PutF32(std::string& b, float v);
void PutF64(std::string& b, double v);
float GetF32(const uint8_t* p);
double GetF64(const uint8_t* p);

// ---- a player's game

// A change's fields, appended to an ask.
void EncodeChange(std::string& ask, const WeatherSettings& s);

// An answer, decoded. Fields an older host does not send keep their defaults.
struct WorldAnswer {
  uint8_t flags = 0;            // the flags byte as sent (the caller reads its own bits)
  WeatherSettings now;          // as it is now
  bool weather_told = false;    // the host says whether the weather system is on
  bool weather_system = false;  // and it is (true when not told)
  double cloud_seconds = 0.0, cloud_evolve = 0.0;  // the clouds' clocks
  int tickets = 0;              // each team's tickets at a round's start; 0: the level's own
  int time_limit = 0;           // minutes a round lasts; 0: none
  float time_left = -1;         // seconds left in the round; -1: no limit or no round running
};
// False when `buf` (n bytes) is not a world answer this understands.
bool DecodeWorldAnswer(const uint8_t* buf, int n, WorldAnswer& out);

// ---- a match's host

// A change asked for, read from `data` at `at` (just after the day and night byte's place): returns where reading
// stopped (std::string::npos once it ran past the end). Fields the asker did not send keep the values `c` came with.
struct HostChange {
  int day_night = 0;
  double hour = 0, minutes = 0, cover = 0, rate = 0, weather = 0, fog = 0, ground_fog = 0, wind = 0;
  double cloud_height = 250;   // clamped to 100 to 1500 when sent
  bool storm = false;
  int storm_type = 0;          // clamped to 0 or 1 when sent
  double fog_height = 0.5, fog_sparse = 0.7;  // clamped to 0.2 to 5 and 0 to 1 when sent
};
size_t DecodeChange(const std::string& data, size_t at, HostChange& c);

// The world as the host keeps it, for an answer.
struct HostWorld {
  double hour = 16, day_minutes = 0, cover = 0.35, rate = 0.33, weather = 0, fog = 0, ground_fog = 0, wind = 0.3;
  double seconds = 0, evolve = 0;  // the clouds' clocks
  double cloud_height = 250, ground_fog_height = 0.5, ground_fog_sparse = 0.7;
  bool storm = false;
  int storm_type = 0;
  int tickets = 0, time_limit = 0;
  float seconds_left = -1;
};
// The answer's flag bits this module owns: 1 day and night, 32 the weather system on, 64 told.
uint8_t AnswerFlags(bool day_night, bool weather_system);
// Everything after the answer's flags byte, appended.
void EncodeAnswerBody(std::string& reply, const HostWorld& w);

}  // namespace weathersphere
