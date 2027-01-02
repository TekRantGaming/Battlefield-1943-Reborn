// What the passes of the sky, the weather and the night share (docs/r2d/sky.md): the clock, the log, the few settings
// they read themselves, and their shader programs by name.
#pragma once

#include <chrono>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

#include "../api/api.h"
#include "gfx/gfx.h"

namespace bf::render::weather {

// The steady clock. A test holds it and moves it by hand, so that what is smoothed over time comes out the same.
struct Clock {
  static std::chrono::steady_clock::time_point now();
  static void hold(std::chrono::steady_clock::time_point at);
  static void let_go();
};

// The clock by which a reading of the graphics card is new or old: a frame counts for a twentieth of a second at most.
// A reading comes some frames after it was asked for, so after a stop of the program, or at a few frames a second, it
// is as new as those frames make it. (NativeXRenderer takes the steady clock. There the light of a storm jumps to a
// clear day's for some frames after each stop of two seconds, and at under six frames a second again and again.)
struct FrameClock {
  static std::chrono::steady_clock::time_point now();
  static void frame();  // once a frame, on the thread that draws, whether there is weather or not
};

enum class LogLevel : uint8_t { kInfo, kWarning, kError };
using LogSink = void (*)(LogLevel level, const char* line);
void set_log_sink(LogSink sink);  // null: nowhere
void log_line(LogLevel level, const std::string& line);
template <typename... Args>
void say(std::format_string<Args...> text, Args&&... args) {
  log_line(LogLevel::kInfo, std::format(text, std::forward<Args>(args)...));
}
template <typename... Args>
void warn(std::format_string<Args...> text, Args&&... args) {
  log_line(LogLevel::kWarning, std::format(text, std::forward<Args>(args)...));
}
template <typename... Args>
void fail(std::format_string<Args...> text, Args&&... args) {
  log_line(LogLevel::kError, std::format(text, std::forward<Args>(args)...));
}

// The parts of a frame's weather, for whoever measures their time on the GPU: 0 the clouds' march, 1 its resolve, 2 the
// sky, 11 the sky light's cube, 12 the clouds' light cache, 14 the clouds' shadow map (the numbers of sky.cpp's own
// calls), and the parts of the fog's moment. Called while the pass records.
enum : int { kCloudsOverSection = 32, kBlockerSection, kFogSection };
struct SectionSink {
  void (*begin)(void* of, int part) = nullptr;
  void (*end)(void* of, int part) = nullptr;
  void* of = nullptr;
};
void set_section_sink(SectionSink sink);
void SkySectionBegin(int part);
void SkySectionEnd(int part);

// The settings of sky.cpp itself (features/api/settings.cpp has them all): the frame's glue sets them.
struct SkySettings {
  bool snow_rates_measured = true;  // native_x_renderer_snow_rates_measured
  bool snow_lean_measured = true;   // native_x_renderer_snow_lean_measured
  double water_level = -100000.0;   // native_x_renderer_water_level: the level's own water (m), under -10000 not known
  bool sea_of_arran = false;        // native_x_renderer_sea_of_arran: the level is the Isle of Arran (sea_water.h)
};
SkySettings& sky_settings();

// A program of shaders.py by its name. Null, with a line in the log, when there is none or the device does not take it.
gfx::RefCntAutoPtr<gfx::IShader> MakeShader(gfx::IRenderDevice* device, const char* program);

}  // namespace bf::render::weather
