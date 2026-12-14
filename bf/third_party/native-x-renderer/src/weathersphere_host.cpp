// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-WeatherSphere.md.
//
// NativeXRenderer - WeatherSphere's host for this renderer: see weathersphere_host.h.

#include "weathersphere_host.h"

#include <chrono>
#include <cstdlib>

#include <rex/logging.h>

#include "weathersphere.h"  // ws_version, ws_notice_id: WeatherSphere's core (its C interface)

namespace native_x_renderer {
namespace renderer {
void SkySectionBegin(int part);  // renderer.cpp: the sky's parts' GPU times
void SkySectionEnd(int part);
}  // namespace renderer

double WeatherSphereHost::Seconds() const {
  std::lock_guard lock(mutex_);
  return seconds_;
}
double WeatherSphereHost::WallSeconds() const {
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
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
  if (level == ws::LogLevel::kError) REXLOG_ERROR("[native_x_renderer] WeatherSphere: {}", message);
  else if (level == ws::LogLevel::kWarning) REXLOG_WARN("[native_x_renderer] WeatherSphere: {}", message);
  else REXLOG_INFO("[native_x_renderer] WeatherSphere: {}", message);
}
const char* WeatherSphereHost::Env(const char* name) const { return name ? std::getenv(name) : nullptr; }
void WeatherSphereHost::SectionBegin(int part) const { renderer::SkySectionBegin(part); }
void WeatherSphereHost::SectionEnd(int part) const { renderer::SkySectionEnd(part); }

// WeatherSphere's NOTICE (its LICENSE's condition: kept with every copy; the build stops without it), named once in
// the log when the host is first asked for, with WeatherSphere's version and the notice's ID.
static bool AnnounceWeatherSphere() {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("BF1943 host"));
  REXLOG_INFO("WeatherSphere {} \xE2\x80\x94 {} \xE2\x80\x94 used with permission by Battlefield 1943 Reborn; see NOTICE",
              ws_version(), ws_notice_id());
  return true;
}

WeatherSphereHost& TheWeatherSphereHost() {
  static WeatherSphereHost host;
  static const bool announced = AnnounceWeatherSphere();
  (void)announced;
  return host;
}

}  // namespace native_x_renderer
