#include "common.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "shader_code.h"
#include "weathersphere_host.h"

namespace bf::render::weather {
namespace {

using Steady = std::chrono::steady_clock;
constexpr Steady::rep kRunning = Steady::duration::min().count();
std::atomic<Steady::rep> g_held{kRunning};
constexpr Steady::rep kLongestFrame = std::chrono::duration_cast<Steady::duration>(std::chrono::milliseconds(50)).count();
std::atomic<Steady::rep> g_frame_at{0}, g_not_counted{0};  // the last frame's time (0: none yet), what was too long till then
std::atomic<LogSink> g_sink{nullptr};

}  // namespace

Steady::time_point Clock::now() {
  const Steady::rep held = g_held.load(std::memory_order_relaxed);
  return held == kRunning ? Steady::now() : Steady::time_point(Steady::duration(held));
}
void Clock::hold(Steady::time_point at) { g_held.store(at.time_since_epoch().count(), std::memory_order_relaxed); }
void Clock::let_go() { g_held.store(kRunning, std::memory_order_relaxed); }

void FrameClock::frame() {
  const Steady::rep now = Clock::now().time_since_epoch().count();
  const Steady::rep last = g_frame_at.load(std::memory_order_relaxed);
  if (last && now - last > kLongestFrame) g_not_counted.fetch_add(now - last - kLongestFrame, std::memory_order_relaxed);
  g_frame_at.store(now, std::memory_order_relaxed);
}
Steady::time_point FrameClock::now() {
  const Steady::rep now = Clock::now().time_since_epoch().count(), last = g_frame_at.load(std::memory_order_relaxed);
  const Steady::rep in_frame = last ? std::min(now, last + kLongestFrame) : now;
  return Steady::time_point(Steady::duration(in_frame - g_not_counted.load(std::memory_order_relaxed)));
}

void set_log_sink(LogSink sink) {
  g_sink.store(sink, std::memory_order_release);
  // WeatherSphere's NOTICE: the program names it at every start, also when no map asks for its weather.
  if (sink) TheWeatherSphereHost();
}
void log_line(LogLevel level, const std::string& line) {
  if (const LogSink sink = g_sink.load(std::memory_order_acquire)) sink(level, line.c_str());
}

static SectionSink g_sections;  // (set and read on the thread that draws)
void set_section_sink(SectionSink sink) { g_sections = sink; }
void SkySectionBegin(int part) {
  if (g_sections.begin) g_sections.begin(g_sections.of, part);
}
void SkySectionEnd(int part) {
  if (g_sections.end) g_sections.end(g_sections.of, part);
}

SkySettings& sky_settings() {
  static SkySettings settings;
  return settings;
}

// BF_SKY_FIRST_START=1, for a test of a PC's first start: the driver has never seen these programs, whatever it keeps of
// the runs before. The word of a program that names the tool it was written with means nothing, and is a new one in each run.
static uint32_t first_start_word() {
  static const uint32_t word = [] {
    const char* const wanted = std::getenv("BF_SKY_FIRST_START");
    const auto now = std::chrono::system_clock::now().time_since_epoch() / std::chrono::milliseconds(1);
    return wanted && *wanted == '1' ? 0x7f000000u | (uint32_t(now) & 0xffffffu) : 0u;
  }();
  return word;
}

gfx::RefCntAutoPtr<gfx::IShader> MakeShader(gfx::IRenderDevice* device, const char* program) {
  gfx::RefCntAutoPtr<gfx::IShader> shader;
  for (const ShaderCode& code : weather_shaders()) {
    if (std::strcmp(code.name, program)) continue;
    gfx::ShaderCreateInfo info;
    info.Desc.Name = code.name;
    info.Desc.ShaderType = code.type;
    info.ByteCode = code.words;
    info.ByteCodeSize = code.bytes;
    std::vector<uint32_t> unseen;
    if (first_start_word() && code.bytes >= 20) {
      unseen.assign(code.words, code.words + code.bytes / 4);
      unseen[2] = first_start_word();
      info.ByteCode = unseen.data();
    }
    device->CreateShader(info, &shader);
  }
  if (!shader) fail("the shader program {} is missing", program);
  return shader;
}

}  // namespace bf::render::weather
