// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and its NOTICE.
//
// WeatherSphere's host for this renderer: see weathersphere_host.h. 0.4.8.14's, changed to our own GPU layer (gfx/).

#include "weathersphere_host.h"

#include <chrono>

#include "common.h"
#include "weathersphere.h"  // ws_version, ws_notice_id: WeatherSphere's core (its C interface)

namespace bf::render::weather {

double WeatherSphereHost::Seconds() const {
  std::lock_guard lock(mutex_);
  return seconds_;
}
double WeatherSphereHost::WallSeconds() const {
  return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}
uint64_t WeatherSphereHost::Frame() const {
  std::lock_guard lock(mutex_);
  return frame_;
}
bool WeatherSphereHost::GetCamera(ws::Camera* out) const {
  std::lock_guard lock(mutex_);
  if (!out || !frame_) return false;
  *out = camera_;
  return true;
}
bool WeatherSphereHost::SeaLevel(float* metres) const {
  std::lock_guard lock(mutex_);
  if (!metres || !frame_) return false;
  *metres = sea_;  // (as the sky takes it: the fog pass's reading, or its guess under the lowest eye until then)
  return true;
}
uint64_t WeatherSphereHost::Texture(ws::TextureKind kind) const {
  std::lock_guard lock(mutex_);
  const int i = int(kind);
  return i >= 0 && i < WS_HOST_TEXTURE_COUNT ? textures_[i] : 0;
}
void WeatherSphereHost::Log(ws::LogLevel level, const char* message) const {
  if (!message) return;
  if (level == ws::LogLevel::kError) fail("WeatherSphere: {}", message);
  else if (level == ws::LogLevel::kWarning) warn("WeatherSphere: {}", message);
  else say("WeatherSphere: {}", message);
}
const char* WeatherSphereHost::Env(const char*) const { return nullptr; }  // (no developer's switches here)
void WeatherSphereHost::SectionBegin(int part) const { SkySectionBegin(part); }
void WeatherSphereHost::SectionEnd(int part) const { SkySectionEnd(part); }

// WeatherSphere's NOTICE (kept with every copy; the build stops without it), named once in
// the log when the host is first asked for, with WeatherSphere's version and the notice's ID.
static bool AnnounceWeatherSphere() {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("BF1943 host"));
  say("WeatherSphere {}, {}, MIT OR Apache-2.0; see NOTICE", ws_version(), ws_notice_id());
  return true;
}

WeatherSphereHost& TheWeatherSphereHost() {
  static WeatherSphereHost host;
  static const bool announced = AnnounceWeatherSphere();
  (void)announced;
  return host;
}

}  // namespace bf::render::weather
