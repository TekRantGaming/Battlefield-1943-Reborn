// What a part of the weather's recording costs the thread that draws (WeatherFrame::report).
//
// Two times: the processor's that the thread used, and what went by while it was off the processor, because it waited
// or because the system ran another program there. On a busy PC the second is the larger one and says nothing about the
// code. Only Windows says the first; elsewhere all of it counts as used.
//
// Nothing is timed until somebody wants a report (Spent::wanted): to ask Windows takes longer than many a part, and it
// came to 0.05 ms of the drawing thread's frame.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
#include <intrin.h>
extern "C" __declspec(dllimport) int __stdcall QueryThreadCycleTime(void* thread, unsigned long long* cycles);
#endif

namespace bf::render::weather {

struct Cost {
  uint64_t times = 0;
  double used = 0.0, used_worst = 0.0;  // milliseconds, in all and the longest of one time
  double away = 0.0, away_worst = 0.0;

  void add(double used_ms, double away_ms) {
    ++times;
    used += used_ms, used_worst = std::max(used_worst, used_ms);
    away += away_ms, away_worst = std::max(away_worst, away_ms);
  }
};

class Spent {
 public:
  // For the whole program, set before the first frame.
  static inline bool wanted = false;

  explicit Spent(Cost& cost) : cost_(wanted ? &cost : nullptr) {
    if (cost_) start_ = std::chrono::steady_clock::now(), cycles_ = cycles();
  }
  ~Spent() {
    if (!cost_) return;
    const double all = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_).count();
    const uint64_t now = cycles();
    const double used = now ? std::min(double(now - cycles_) / a_millisecond(), all) : all;
    cost_->add(used, all - used);
  }
  Spent(const Spent&) = delete;
  Spent& operator=(const Spent&) = delete;

 private:
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
  static uint64_t cycles() {
    unsigned long long out = 0;
    return QueryThreadCycleTime(reinterpret_cast<void*>(intptr_t(-2)), &out) ? out : 0;  // -2: this thread
  }
  // The processor's counter against the clock, since the first time here.
  static double a_millisecond() {
    using Time = std::chrono::steady_clock;
    static const Time::time_point from = Time::now();
    static const uint64_t start = __rdtsc();
    const double ms = std::chrono::duration<double, std::milli>(Time::now() - from).count();
    return ms > 1.0 ? double(__rdtsc() - start) / ms : 1e30;
  }
#else
  static uint64_t cycles() { return 0; }
  static double a_millisecond() { return 1.0; }
#endif

  Cost* const cost_;  // null: nobody wants to know
  std::chrono::steady_clock::time_point start_;
  uint64_t cycles_ = 0;
};

}  // namespace bf::render::weather
