// The game's time on a dedicated server, counted in its ticks, in every build (the user, 3 Dec 2026: "Play speed math
// should exist in both, but it shouldn't be adjustable in regular play. The logic should match between regular play
// and the sim."): from a server's first tick, Clock below is its ticks times the step, and the server's guest clock
// and frames follow its ticks (server_rotation.cpp: SimGuestTick, SimTimerStep, ServerFramePace) at the speed Speed().
// Speed() is 1 in regular play; only a developer build's simulation server changes it.
//
// Faster than real time (developer builds; the user, 2 Dec 2026: "run only the headless server with bot logging, faster
// than real time"; tools/sim_rounds.py).
//
// BF_SIM_SPEED=<n> on a dedicated server with nobody to play (bots playing alone): the game's own clock runs n times
// faster (the SDK's guest time scalar, frame_rate.cpp), so its main timer, paced at the tick rate, ticks n times as
// often in real time, each tick still one step of the game. What counts time on the machine's clock would then run
// slow, so the bots, their routes' blocked spots, the round's time limit and the trace take theirs from Clock below:
// the server's ticks times the step. Set to 1, a run at real time on the same clock (a seeded run compared with one at
// 4x: tools/trace_diff.py; docs/BOT-TRACE.md). Without it, and in every release build, Clock is the machine's.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace bf1943::sim {

// On: a simulation server (BF_SIM_SPEED set, 1 included; developer builds): the speed, and what only makes seeded runs
// repeat (the fixed date, the level's scans in the tick, the guest clock from the process's start). The game clock
// itself does not hang on it: every dedicated server keeps it (Tick, Clock).
inline bool On() {
#if defined(BF_DEV_TOOLS)
  static const bool on = [] {
    const char* v = std::getenv("BF_SIM_SPEED");
    return v && *v && (std::string_view(v) == "max" || std::atof(v) >= 1.0);
  }();
  return on;
#else
  return false;
#endif
}

// BF_SIM_SPEED=<n>: at most n times real time (a machine too slow for n runs as fast as it can: the speed is a limit,
// to keep the processor's use down); BF_SIM_SPEED=max: as fast as the machine can (kMaxSpeed, a limit no server's tick
// reaches: at 30 ticks a second, 33 us a tick). The game's time is the same at any speed: one step a tick.
inline constexpr double kMaxSpeed = 1000.0;
inline double Speed() {
#if defined(BF_DEV_TOOLS)
  static const double s = !On()                                          ? 1.0
                          : std::string_view(std::getenv("BF_SIM_SPEED")) == "max" ? kMaxSpeed
                                                                                   : std::atof(std::getenv("BF_SIM_SPEED"));
  return s;
#else
  return 1.0;
#endif
}

inline std::atomic<int64_t> g_game_ns{0};
inline std::atomic<int64_t> g_ticks{0};    // the server's ticks so far (the bots' trace: "k")
inline std::atomic<int64_t> g_from_ns{-1};  // the machine's time at the server's first tick (-1: none yet, a client)

// Each server tick (server_rotation.cpp), before the bots and the rules: the game one step on.
inline void Tick(int rate) {
  if (g_from_ns.load(std::memory_order_relaxed) < 0)
    g_from_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count(),
                    std::memory_order_relaxed);
  g_ticks.fetch_add(1, std::memory_order_relaxed);
  if (rate > 0) g_game_ns.fetch_add(1000000000 / rate, std::memory_order_relaxed);
}

// BF_BOT_SEED=<n> (developer builds): the bots' random choices start from n, the same each run; else from the machine.
inline uint32_t Seed(uint32_t salt) {
#if defined(BF_DEV_TOOLS)
  if (const char* v = std::getenv("BF_BOT_SEED"); v && *v) return uint32_t(std::strtoul(v, nullptr, 10)) * 2654435761u + salt;
#endif
  (void)salt;
  return 0;
}

struct Clock {
  using duration = std::chrono::steady_clock::duration;
  using rep = duration::rep;
  using period = duration::period;
  using time_point = std::chrono::time_point<Clock>;
  static constexpr bool is_steady = true;
  // A server's: the machine's time at its first tick plus its ticks' time; before that, and on a client, the machine's.
  static time_point now() {
    const int64_t from = g_from_ns.load(std::memory_order_relaxed);
    if (from < 0) return time_point(std::chrono::steady_clock::now().time_since_epoch());
    return time_point(std::chrono::duration_cast<duration>(
        std::chrono::nanoseconds(from + g_game_ns.load(std::memory_order_relaxed))));
  }
};

}  // namespace bf1943::sim
