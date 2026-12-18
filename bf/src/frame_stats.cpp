// Frame statistics: how many frames the game presented (VdSwap, once per frame) and the frame times (average, 99th
// percentile, longest, and how many took over 50 ms), logged every 5 seconds with BF_FRAME_STATS=1 (the frame rate
// and optimisation work) and otherwise every 30 seconds, so a player's log shows when and how the frame rate fell
// (TekRantGaming's 7 Nov 2026 play test: 14 FPS on a map, nothing in the log to say why).
// Every frame's time also goes into a ring for the Performance metrics overlay (perf_overlay.cpp).

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <mutex>
#include <optional>
#include <vector>

#include <rex/system/interfaces/graphics.h>
#include <rex/logging.h>

#include "benchmark.h"  // the benchmark: each frame measured
#include "diagnostics.h"
#include <rex/ppc/context.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <ctime>
#endif
#include "compat/sdk_module.h"

namespace bf1943 {
uint64_t TakeLimitWaitedUs();  // frame_rate.cpp: our limit's waits since the last call
uint64_t TakeThrottleWaitedUs();  // frame_rate.cpp: the game's D3D throttle's waits since the last call
uint32_t TakeTickCount();  // tick_blend.cpp: the client ticks since the last call
}

namespace {

PPCFunc* RuntimeExport(const char* name) {
#if defined(_WIN32)
  static HMODULE runtime = bf1943::SdkModule("rexkernel");  // v0.11: the kernel and XAM exports (__imp__*) are rexkernel's
  return reinterpret_cast<PPCFunc*>(GetProcAddress(runtime, name));
#else
  return reinterpret_cast<PPCFunc*>(dlsym(RTLD_NEXT, name));
#endif
}

bool StatsOn() {
  // Every 5 s with Settings > Diagnostics > Rendering (diagnostics.h) too: as it is now (a row can change in the game).
  static const bool env = [] {
    const char* v = std::getenv("BF_FRAME_STATS");
    return v && *v && *v != '0';
  }();
  return env || bf1943::diagnostics::Want(bf1943::diagnostics::Area::kRender, bf1943::diagnostics::Level::kNormal);
}

using Clock = std::chrono::steady_clock;

// BF_HITCH_MS=<ms>: a game frame (VdSwap to VdSwap) longer than that is logged, for play tests (stutter on the
// game's own thread, next to NativeXRenderer's hitch lines from its render thread).
void NoteHitch() {
  static const double env = [] {
    const char* v = std::getenv("BF_HITCH_MS");
    return v && *v ? std::atof(v) : -1.0;
  }();
  // Settings > Diagnostics > Rendering: the game's own frames over 100 ms (the renderer's from 50 ms, its own lines).
  const double threshold = env >= 0 ? env : bf1943::diagnostics::On(bf1943::diagnostics::Area::kRender) ? 100.0 : 0.0;
  if (threshold <= 0) return;
  static Clock::time_point last{};
  static uint64_t frame = 0;
  const auto now = Clock::now();
  ++frame;
  if (last.time_since_epoch().count()) {
    const double ms = std::chrono::duration<double, std::milli>(now - last).count();
    if (ms > threshold) REXLOG_INFO("BF hitch: game frame {} took {:.1f} ms", frame, ms);
  }
  last = now;
}

// The last frames' times (ms) for the overlay, and the frame rate over the last second.
struct Recent {
  std::mutex mutex;
  std::array<float, 256> times{};
  size_t count = 0, next = 0;
  Clock::time_point last{}, second{};
  int second_frames = 0;
  double fps = 0, frame_ms = 0;
  bool have = false;
} g_recent;

void NoteRecent() {
  std::lock_guard<std::mutex> lock(g_recent.mutex);
  const auto now = Clock::now();
  if (g_recent.last.time_since_epoch().count()) {
    g_recent.times[g_recent.next] = std::chrono::duration<float, std::milli>(now - g_recent.last).count();
    g_recent.next = (g_recent.next + 1) % g_recent.times.size();
    g_recent.count = std::min(g_recent.count + 1, g_recent.times.size());
  } else {
    g_recent.second = now;
  }
  g_recent.last = now;
  ++g_recent.second_frames;
  const double elapsed = std::chrono::duration<double>(now - g_recent.second).count();
  if (elapsed >= 1.0) {  // FPS and the average frame time over the last second, as the overlay shows them
    g_recent.fps = g_recent.second_frames / elapsed;
    g_recent.frame_ms = elapsed * 1000.0 / g_recent.second_frames;
    g_recent.second_frames = 0;
    g_recent.second = now;
    g_recent.have = true;
  }
}

// The whole process's processor time so far, in seconds (every thread: the game's, the renderer's, audio...).
double ProcessCpuSeconds() {
#if defined(_WIN32)
  FILETIME created{}, exited{}, kernel{}, user{};
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0.0;
  const auto ticks = [](const FILETIME& f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
  return double(ticks(kernel) + ticks(user)) / 1e7;
#else
  timespec t{};
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
  return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
#endif
}

void NoteFrame() {
  static std::mutex mutex;
  static Clock::time_point last{}, window{};
  static std::vector<float> times;
  std::lock_guard<std::mutex> lock(mutex);
  const auto now = Clock::now();
  static double cpu_before = 0.0;  // the process's CPU time at the window's start
  if (last.time_since_epoch().count()) {
    times.push_back(std::chrono::duration<float, std::milli>(now - last).count());
    bf1943::diagnostics::NoteFrameTime(times.back());  // the scene's frames (diagnostics.h)
  } else {
    window = now, cpu_before = ProcessCpuSeconds();
  }
  last = now;
  if (now - window < std::chrono::seconds(StatsOn() ? 5 : 30) || times.empty()) return;
  // BF_FRAME_TIMES=<file>: every frame's time (ms, one a line) appended there too, for the 1% and 0.1% lows of a
  // benchmark run (tests only; nothing is written without it).
  static FILE* const times_file = [] {
    const char* path = std::getenv("BF_FRAME_TIMES");
    return path && *path ? std::fopen(path, "a") : nullptr;
  }();
  if (times_file) {
    for (float t : times) std::fprintf(times_file, "%.3f\n", t);
    std::fflush(times_file);
  }
  std::vector<float> sorted = times;
  std::sort(sorted.begin(), sorted.end());
  float sum = 0;
  size_t long_frames = 0;
  for (float t : times) sum += t, long_frames += t > 50.0f;
  const float seconds = std::chrono::duration<float>(now - window).count();
  // Our limit's wait, a frame on average: the average less this is the time the frames took (the room under the cap).
  const double waited = double(bf1943::TakeLimitWaitedUs()) / 1000.0 / double(times.size());
  // The processor time the whole process used over the same window, as cores kept busy (1.00 = one core all the time):
  // for the CPU side of A/B runs and players' logs (handhelds).
  const double cpu_now = ProcessCpuSeconds();
  const double cores = seconds > 0 ? (cpu_now - cpu_before) / seconds : 0.0;
  cpu_before = cpu_now;
  // The scene at the end (diagnostics.h): the line's start stays as tools read it ("BF FPS <fps>:").
  REXLOG_INFO("BF FPS {:.1f}: {} frames, average {:.1f} ms, 99% {:.1f} ms, longest {:.1f} ms, {} over 50 ms; our limit "
              "waited {:.1f} ms a frame; the process used {:.2f} cores{}",
              times.size() / seconds, times.size(), sum / times.size(),
              sorted[std::min(sorted.size() - 1, sorted.size() * 99 / 100)], sorted.back(), long_frames, waited, cores,
              bf1943::diagnostics::SceneTag());
  times.clear();
  window = now;
}

}  // namespace

void LimitFrame();  // frame_rate.cpp: our frame limit above 30
namespace bf1943 {
void LookFrame();       // look.cpp: this frame's turn
void TickBlendFrame();  // tick_blend.cpp: the time since the game's last tick
void NoteGuestFrame();  // crash_report.cpp: the hang watchdog's clock
void GameOptionsFrame();  // game_options.cpp: live sound volumes
#if defined(BF_DEV_TOOLS)
void LookDevLog(const uint8_t* base);  // look.cpp: BF_DEV_LOOK
#if defined(_WIN32)
void RenderDocFrame();  // dev_renderdoc.cpp: BF_RENDERDOC_AT
#endif
void DevMemDumpFrame();  // dev_mem_dump.cpp: BF_DUMP_PHYS
void DevMatScanFrame();  // dev_matscan.cpp: BF_DEV_MATSCAN
#if defined(_WIN32)
void DevProfileFrame();  // dev_profiler.cpp: BF_DEV_PROFILE's long frames
#endif
#endif
}

#if defined(BF_DEV_TOOLS)
namespace {
// Tests of the diagnostics' black box and crash reports (dev builds): BF_DEV_STALL_AT=<s>:<ms> stalls the game's thread
// that long once (a slow frame, or with 22000 ms the hang watchdog); BF_DEV_CRASH_AT=<s> writes to a null pointer
// (a crash report).
void DevStallOrCrash() {
  static const auto start = Clock::now();
  static double stall_at = -1, stall_ms = 0, crash_at = -1;
  static bool read = false, stalled = false;
  if (!read) {
    read = true;
    if (const char* v = std::getenv("BF_DEV_STALL_AT"); v && *v) {
      stall_at = std::atof(v);
      if (const char* c = std::strchr(v, ':')) stall_ms = std::atof(c + 1);
    }
    if (const char* v = std::getenv("BF_DEV_CRASH_AT"); v && *v) crash_at = std::atof(v);
  }
  const double t = std::chrono::duration<double>(Clock::now() - start).count();
  if (stall_at >= 0 && !stalled && t >= stall_at) {
    stalled = true;
    REXLOG_INFO("BF dev stall: the game's thread stops for {:.0f} ms", stall_ms);
    std::this_thread::sleep_for(std::chrono::milliseconds(int64_t(stall_ms)));
  }
  if (crash_at >= 0 && t >= crash_at) {
    REXLOG_INFO("BF dev crash: writing to a null pointer");
    *static_cast<volatile int*>(nullptr) = 1;
  }
}
}  // namespace
#endif

extern "C" REX_FUNC(__imp__VdSwap) {
  static PPCFunc* original = RuntimeExport("__imp__VdSwap");
#if defined(BF_DEV_TOOLS)
  {
    bf1943::diagnostics::OursTimer t(bf1943::diagnostics::Ours::kDevTools);  // a test stall is ours, not the game's
    DevStallOrCrash();
  }
#endif
  using bf1943::diagnostics::Ours;
  using bf1943::diagnostics::OursTimer;
  // Each part timed by name (diagnostics.h Ours): the black box's account of a game frame.
  // BF_FRAME_PARTS=<file> (opt-linux, 14 Dec 2026, tests only): each frame's time and its parts, in microseconds, one
  // frame a line: "frame limit swap throttle ticks", the throttle being the game's D3D wait for the GPU (frame_rate.cpp),
  // ticks the client ticks the main thread ran since the last line (tick_blend.cpp).
  static FILE* const parts_file = [] {
    const char* path = std::getenv("BF_FRAME_PARTS");
    return path && *path ? std::fopen(path, "a") : nullptr;
  }();
  const auto parts_t0 = std::chrono::steady_clock::now();
  { OursTimer t(Ours::kFrameLimit); LimitFrame(); }
  const auto parts_t1 = std::chrono::steady_clock::now();
  { OursTimer t(Ours::kSdkSwap); if (original) original(ctx, base); }
  if (parts_file) {
    static std::chrono::steady_clock::time_point parts_last{};
    static uint32_t parts_lines = 0;
    const auto parts_t2 = std::chrono::steady_clock::now();
    const auto us = [](auto d) { return (long long)std::chrono::duration_cast<std::chrono::microseconds>(d).count(); };
    const uint64_t throttle = bf1943::TakeThrottleWaitedUs();
    const uint32_t ticks = bf1943::TakeTickCount();
    if (parts_last.time_since_epoch().count())
      std::fprintf(parts_file, "%lld %lld %lld %llu %u\n", us(parts_t0 - parts_last), us(parts_t1 - parts_t0),
                   us(parts_t2 - parts_t1), (unsigned long long)throttle, ticks);
    if (++parts_lines % 600 == 0) std::fflush(parts_file);
    parts_last = parts_t0;
  }
  // The swap is in the ring buffer: counted for NativeXRenderer's presenting with the guest's swaps (SDK v0.11+ port:
  // v0.10's kernel did this in VdSwap; the bfnative driver's hooks keep the count now).
  if (auto* graphics = rex::system::bfnative_graphics()) graphics->NoteSwapIssued();
  { OursTimer t(Ours::kFrameStats); NoteRecent(); NoteHitch(); bf1943::benchmark::Frame(); }
  { OursTimer t(Ours::kLook); bf1943::LookFrame(); }  // look.cpp
  { OursTimer t(Ours::kTickBlend); bf1943::TickBlendFrame(); }
  { OursTimer t(Ours::kWatchdog); bf1943::NoteGuestFrame(); }
  { OursTimer t(Ours::kGameOptions); bf1943::GameOptionsFrame(); }
#if defined(BF_DEV_TOOLS)
  std::optional<OursTimer> dev_timer(std::in_place, Ours::kDevTools);
  bf1943::LookDevLog(base);
#if defined(_WIN32)
  bf1943::RenderDocFrame();
#endif
  bf1943::DevMemDumpFrame();
  bf1943::DevMatScanFrame();
#if defined(_WIN32)
  bf1943::DevProfileFrame();
#endif
  dev_timer.reset();
#endif
  { OursTimer t(Ours::kFrameStats); NoteFrame(); }
}

namespace bf1943 {
// For perf_overlay.cpp: the last frames' times, oldest first.
size_t RecentFrameTimes(float* out, size_t max) {
  std::lock_guard<std::mutex> lock(g_recent.mutex);
  const size_t n = std::min(max, g_recent.count);
  for (size_t i = 0; i < n; ++i)
    out[i] = g_recent.times[(g_recent.next + g_recent.times.size() - n + i) % g_recent.times.size()];
  return n;
}
bool FrameRateNow(double* fps, double* frame_time_ms) {
  std::lock_guard<std::mutex> lock(g_recent.mutex);
  *fps = g_recent.fps, *frame_time_ms = g_recent.frame_ms;
  return g_recent.have;
}
}  // namespace bf1943
