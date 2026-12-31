// See world.h. From NativeXRenderer 0.4.8.14's renderer.cpp (MIT, Copyright (c) 2026 Gustavo Garcia).
#include "world.h"

#include <algorithm>
#include <cmath>

#include "../../sky/sky.h"
#include "../common.h"

namespace bf::render::weather {

namespace {

constexpr double kPi = 3.14159265358979;

// How high the game's sun stands, degrees, at most 70; false: not known or down.
bool game_sun(const GameLight& light, double& up) {
  if (!light.known) return false;
  const float* d = light.direction;
  const double length = std::sqrt(double(d[0]) * d[0] + double(d[1]) * d[1] + double(d[2]) * d[2]);
  if (!(length > 1e-3 && d[1] > 0.0f)) return false;
  up = std::min(std::asin(d[1] / length) * 180.0 / kPi, 70.0);
  return true;
}

double afternoon(double up) { return 6.0 + 12.0 * (1.0 - std::asin(up / 70.0) / kPi); }

}  // namespace

double game_hour(const GameLight& light) {
  double up = 0.0;
  return game_sun(light, up) ? afternoon(up) : 16.0;
}

float noon_azimuth(const GameLight& light, double set) {
  if (SkyDated()) return 0.0f;  // SkyLight::sun_turn has the sun's whole azimuth then
  if (float(set) >= 0.0f) return float(set);
  double up = 0.0;
  if (!game_sun(light, up)) return 135.0f;
  const double azimuth =
      std::atan2(double(light.direction[0]), double(light.direction[2])) * 180.0 / kPi + 15.0 * (afternoon(up) - 12.0);
  return float(std::fmod(azimuth + 720.0, 360.0));
}

void World::set(const Settings& settings, const GameLight& light, EventWorld event) {
  std::lock_guard lock(mutex_);
  settings_ = settings;
  light_ = light;
  event_ = event;
}

float World::noon_azimuth() const {
  std::lock_guard lock(mutex_);
  return weather::noon_azimuth(light_, settings_.sun_azimuth);
}

uint32_t World::snaps() const {
  std::lock_guard lock(mutex_);
  return snaps_ + calls_;
}

api::MapArea level_area() {
  api::MapArea map = api::map_area();
  if (map.reach <= 0.0f) map.reach = 1200.0f;
  return map;
}

storm::Storm World::storm_of(const api::WorldState& w) {
  const api::MapArea map = level_area();
  storm::Storm s = storm::Of(w.storm, w.cloud_seconds, map.x, map.z, map.reach, w.storm_type);
  if (w.storm_none) s.on = false, s.gain = 0.0f;  // D636: this weather has no storm off the map
  return s;
}

api::WorldState World::now() {
  std::lock_guard lock(mutex_);
  const Time now = Clock::now();
  if (!begun_) begun_ = true, start_ = last_ = eased_at_ = now;
  const double dt = std::chrono::duration<double>(now - last_).count();
  last_ = now;
  const api::WorldSet set = api::world_set();
  calls_ = set.snaps;
  api::WorldState w = set.state;
  const Settings& own = settings_;
  if (w.valid && own.world_own) w = api::WorldState{};
  if (w.valid) {
    if (w.day_night && w.day_minutes > 0.0) w.hour += set.age / (w.day_minutes * 60.0) * 24.0;
    w.cloud_seconds += set.age;
    w.cloud_evolve += set.age * w.cloud_rate;
    // The clocks shown run on by themselves, a little faster or slower toward what was sent.
    if (!clocks_shown_ || std::abs(w.cloud_seconds - shown_seconds_) > 5.0 ||
        std::abs(w.cloud_evolve - shown_evolve_) > 5.0) {
      clocks_shown_ = true, shown_seconds_ = w.cloud_seconds, shown_evolve_ = w.cloud_evolve;
    } else {
      shown_seconds_ += dt * (1.0 + std::clamp((w.cloud_seconds - shown_seconds_) * 0.5, -0.2, 0.2));
      shown_evolve_ += dt * w.cloud_rate * storm::RateFactor(w.weather) *
                       (1.0 + std::clamp((w.cloud_evolve - shown_evolve_) * 0.5, -0.2, 0.2));
    }
    w.cloud_seconds = shown_seconds_, w.cloud_evolve = shown_evolve_;
  } else {
    w = api::WorldState{};
    w.day_night = own.day_night;
    if (own.world_own) {
      w.day_minutes = own.day_length;
      w.cloud_cover = float(own.cloud_cover);
      w.cloud_rate = float(std::clamp(own.cloud_rate, 0.0, 4.0));
      w.weather = float(own.weather);
      w.fog = float(own.fog);
      w.ground_fog = float(own.ground_fog);
      w.ground_fog_height = float(own.ground_fog_height);
      w.ground_fog_sparse = float(own.ground_fog_sparse);
      w.wind = float(own.wind);
      w.cloud_height = float(own.cloud_height);
      w.storm_type = own.storm_type;
    }
    own_evolve_ += dt * w.cloud_rate * storm::RateFactor(w.weather);
    if (w.day_night && w.day_minutes > 0.0) own_hours_ += dt / (w.day_minutes * 60.0) * 24.0;
    w.hour = (own.world_own ? own.time_of_day : 16.0) + own_hours_;
    w.cloud_seconds = std::chrono::duration<double>(now - start_).count();
    w.cloud_evolve = own_evolve_;
  }
  if (event_) event_(w);
  if (!w.day_night) w.hour = game_hour(light_);
  w.hour = std::fmod(std::fmod(w.hour, 24.0) + 24.0, 24.0);

  // A new state comes in over some seconds, a new round's at once.
  {
    const double since = std::chrono::duration<double>(now - eased_at_).count();
    eased_at_ = now;
    const bool snap = set.snap_until > 0.0;
    if (snap && have_ && w.valid == was_valid_ &&
        (std::abs(shown_.weather - w.weather) > 0.005f || std::abs(shown_.cloud_cover - w.cloud_cover) > 0.005f ||
         std::abs(shown_.fog - w.fog) > 0.005f || std::abs(shown_.ground_fog - w.ground_fog) > 0.005f)) {
      ++snaps_;
    }
    if (!have_ || w.valid != was_valid_ || since > 5.0 || snap) {
      shown_ = w, have_ = true, was_valid_ = w.valid;
    } else {
      const float k = float(1.0 - std::exp(-std::max(since, 0.0) / 8.0));
      auto ease = [&](float& s, float target, float most) {
        const float limit = most * float(since);
        s += std::clamp((target - s) * k, -limit, limit);
      };
      ease(shown_.weather, w.weather, 0.04f);
      ease(shown_.cloud_cover, w.cloud_cover, 0.04f);
      ease(shown_.fog, w.fog, 0.04f);
      ease(shown_.ground_fog, w.ground_fog, 0.04f);
      ease(shown_.ground_fog_height, w.ground_fog_height, 0.5f);
      ease(shown_.ground_fog_sparse, w.ground_fog_sparse, 0.1f);
      ease(shown_.wind, w.wind, 0.05f);
      ease(shown_.cloud_height, w.cloud_height, 25.0f);
    }
    w.weather = shown_.weather, w.cloud_cover = shown_.cloud_cover, w.fog = shown_.fog, w.ground_fog = shown_.ground_fog;
    w.wind = shown_.wind, w.cloud_height = shown_.cloud_height, w.ground_fog_height = shown_.ground_fog_height;
    w.ground_fog_sparse = shown_.ground_fog_sparse;
  }

  // The match's weather is the storm's stage; the weather given is the weather where the camera is.
  w.storm = w.weather;
  const storm::Storm s = storm_of(w);
  float eye[3], right[3], forward[3];
  double age = 1e9;
  if (api::ListenerView(eye, right, forward, &age) && age < 5.0) {
    w.weather = storm::WeatherAt(s, eye[0], eye[2]);
    SetStrikeWorld(s, std::round(eye[0] / 4000.0f) * 4000.0f, std::round(eye[2] / 4000.0f) * 4000.0f);
  } else if (s.on) {
    w.weather = s.outside;
  }
  return w;
}

}  // namespace bf::render::weather
