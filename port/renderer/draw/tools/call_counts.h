// The driver's calls of one thread, counted and timed: every device function of the backend's table is replaced by one
// that does so and calls it. For the bench: what is left of a draw's time once ours is small.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif

#include "../../backend/vk.h"

namespace bf::render::draw {

struct CallCount {
  static inline bool on = true;
  const char* name = nullptr;
  uint64_t calls = 0, ticks = 0;
  uint64_t again = 0;  // of them, right behind another call of the same function
  static inline const CallCount* last = nullptr;
};

template <typename Tag, typename F>
struct CountedCall;
template <typename Tag, typename R, typename... A>
struct CountedCall<Tag, R(VKAPI_PTR*)(A...)> {
  static inline R(VKAPI_PTR* real)(A...) = nullptr;
  static inline CallCount count;
  static VKAPI_ATTR R VKAPI_CALL call(A... a) {
    struct Timer {
      uint64_t begun = __rdtsc();
      ~Timer() {
        if (!CallCount::on) return;
        count.ticks += __rdtsc() - begun;
        ++count.calls;
        count.again += CallCount::last == &count;
        CallCount::last = &count;
      }
    } timer;
    return real(a...);
  }
};

class CallCounts {
 public:
  // Once, while no other thread calls the driver.
  void wrap(backend::Functions& fn) {
#define BF_VK_GLOBAL(name)
#define BF_VK_INSTANCE(name)
#define BF_VK_INSTANCE_OPTIONAL(name)
#define BF_VK_DEVICE(function)                        \
  {                                                   \
    struct Tag;                                       \
    using Counted = CountedCall<Tag, PFN_##function>; \
    if (fn.function) {                                \
      Counted::real = fn.function;                    \
      Counted::count.name = #function;                \
      fn.function = &Counted::call;                   \
      counts_.push_back(&Counted::count);             \
    }                                                 \
  }
#define BF_VK_DEVICE_OPTIONAL(function) BF_VK_DEVICE(function)
#define BF_VK_DEVICE_ALIAS(function, alias, minor) BF_VK_DEVICE(function)
#include "../../backend/functions.inc"
  }

  void clear() {
    for (CallCount* c : counts_) c->calls = c->ticks = c->again = 0;
  }
  // Whether the calls count now.
  void count(bool on) { CallCount::on = on; }

  void print(double frames) const {
    // How long a tick is, and what the counting of a call costs by itself.
    const auto begun = std::chrono::steady_clock::now();
    const uint64_t first = __rdtsc();
    while (std::chrono::steady_clock::now() - begun < std::chrono::milliseconds(50)) {
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begun).count() /
                      double(__rdtsc() - first);
    uint64_t own = ~uint64_t(0);
    for (int i = 0; i < 1000; ++i) {
      const uint64_t a = __rdtsc(), b = __rdtsc();
      own = std::min(own, b - a);
    }
    std::vector<CallCount*> sorted = counts_;
    const auto ticks = [own](const CallCount* c) { return c->ticks - std::min(c->ticks, own * c->calls); };
    std::sort(sorted.begin(), sorted.end(), [&](const CallCount* a, const CallCount* b) { return ticks(a) > ticks(b); });
    std::printf("the driver's calls a frame, and how many of them follow on another of their kind:\n");
    double all = 0.0;
    for (const CallCount* c : sorted) {
      if (!c->calls) continue;
      const double ms = double(ticks(c)) * ns / 1e6 / frames;
      all += ms;
      std::printf("  %-32s %8.1f %8.1f  %7.3f ms  %7.0f ns each\n", c->name, double(c->calls) / frames,
                  double(c->again) / frames, ms, double(ticks(c)) * ns / double(c->calls));
    }
    std::printf("  %-32s %8s %8s  %7.3f ms\n", "all", "", "", all);
  }

 private:
  std::vector<CallCount*> counts_;
};

}  // namespace bf::render::draw
