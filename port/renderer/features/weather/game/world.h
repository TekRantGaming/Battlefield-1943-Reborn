// The world's hour and weather as the sky shows them (NativeXRenderer 0.4.8.14's renderer.cpp: World, WorldStorm,
// SkyNoonAzimuth, SkyGameHour; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer). The storm's numbers are
// WeatherSphere's (../../sky/storm.h; NOTICE).
//
// What the match's server set (api::world_set) runs on here, eased toward a new state, with its storm over the map: the
// weather given is the weather where the camera is. With nothing set it is the plain game's: no day and night, the hour
// of the game's own light.
#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>

#include "../../api/api.h"
#include "../../sky/storm.h"

namespace bf::render::weather {

// The direction the game's shaders last got as the sun's (outdoorLightDir, the world's).
struct GameLight {
  bool known = false;
  float direction[3] = {0.0f, 1.0f, 0.0f};
};

// The hour of an afternoon whose sun stands as high as the game's; 16 when it is not known.
double game_hour(const GameLight& light);
// Where the sky's sun stands at noon, degrees from the world's +z toward +x, so that at game_hour it stands where the
// game's does. `set` (native_x_renderer_sun_azimuth) when it is at least 0. With a date (SkyDated) 0: the date gives
// the sun's place.
float noon_azimuth(const GameLight& light, double set);
// The level's middle and its reach (m): 1200 m until its points are known.
api::MapArea level_area();

class World {
 public:
  // The settings of the world (native_x_renderer_*), of use with no server's world or with world_own.
  struct Settings {
    bool world_own = false, day_night = false;
    double time_of_day = 16.0, day_length = 0.0, cloud_cover = 0.35, cloud_rate = 0.33, weather = 0.0;
    double fog = 0.0, ground_fog = 0.0, ground_fog_height = 0.5, ground_fog_sparse = 0.7, wind = 0.3, cloud_height = 450.0;
    int storm_type = 0;
    double sun_azimuth = -1.0;
  };
  // An event's own look (track event): changes what was set before it is eased. Null: none.
  using EventWorld = void (*)(api::WorldState& state);

  void set(const Settings& settings, const GameLight& light, EventWorld event = nullptr);
  // The world now. Any thread; the clocks run on by the time since the last call.
  api::WorldState now();
  static storm::Storm storm_of(const api::WorldState& state);
  float noon_azimuth() const;
  // How often the world jumped: each call of SnapWorld (a level loads, a level is in) and each state taken at once in
  // its time. The lens, the ground and the storm's sway dry at every one, also when the weather stays as it was.
  uint32_t snaps() const;

 private:
  using Time = std::chrono::steady_clock::time_point;
  mutable std::mutex mutex_;
  Settings settings_;
  GameLight light_;
  EventWorld event_ = nullptr;
  bool begun_ = false;
  Time start_{}, last_{}, eased_at_{};
  double own_evolve_ = 0.0, own_hours_ = 0.0;
  bool clocks_shown_ = false;
  double shown_seconds_ = 0.0, shown_evolve_ = 0.0;
  bool have_ = false, was_valid_ = false;
  api::WorldState shown_;
  uint32_t snaps_ = 0, calls_ = 0;
};

}  // namespace bf::render::weather
