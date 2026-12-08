// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-WeatherSphere.md.
//
// NativeXRenderer - WeatherSphere's host for this renderer: see weathersphere_host.h.

#include "weathersphere_host.h"

#include <chrono>
#include <cstdlib>

#include <rex/logging.h>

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

WeatherSphereHost& TheWeatherSphereHost() {
  static WeatherSphereHost host;
  return host;
}

}  // namespace native_x_renderer
