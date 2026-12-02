// The scheduler's poll found nothing, worked out the same way without running it (cpuopt O22, 2 Dec 2026).
//
// sub_82609000(scheduler, flags) (built without optimisation on the console: every value goes through its stack) picks,
// among the scheduler's job slots (count at +16, 64-bit words at +8, 8 bytes apart), the smallest word OR'ed with
// the flags' mask (sub_82605D48: (~flags & 0xFF) << 53), skipping words that are then all ones; with none it returns 0.
// Only then does it claim one and run it. Every thread waiting for jobs calls it over and over (the main thread's frame
// wait, the workers' loop, the render job): profiled at 3 cores, 7-15% of those threads' samples, nearly all empty
// polls, each a guest call per slot (sub_82651D20, a plain 64-bit load) over every slot the scheduler counts.
// Here the same words are read on the host first: when every one is all ones under the mask the answer is 0 and the
// game's poll is not run (it would read the same words a moment later); otherwise it runs as before. A count that
// does not look like the pool's (over 4096) leaves it to the game. bf_job_poll_prescan (true); BF_AB_POLL_SCAN=1 off.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(bf_job_poll_prescan, true, "BF1943",
                    "The job scheduler's poll returns at once when no job slot can be picked (the game's own scan "
                    "otherwise)");

namespace bf1943::jobwake_waiting {
#if defined(BF_DEV_TOOLS)
std::atomic<uint64_t> g_polls_empty{0}, g_polls_run{0};
#endif
bool PollFindsNothing(uint32_t scheduler, uint32_t flags, const uint8_t* base) {
  static const bool off = [] {
    const char* v = std::getenv("BF_AB_POLL_SCAN");
    return v && *v == '1';
  }();
  if (off || !REXCVAR_GET(bf_job_poll_prescan) || scheduler < 0x10000) return false;
  const auto load32 = [base](uint32_t a) {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return __builtin_bswap32(v);
  };
  const int32_t count = int32_t(load32(scheduler + 16));
  const uint32_t slots = load32(scheduler + 8);
  if (count > 4096 || (count > 0 && slots < 0x10000)) return false;
  const uint64_t mask = uint64_t(~flags & 0xFFu) << 53;
  for (int32_t i = 0; i < count; ++i) {
    uint64_t v;
    std::memcpy(&v, base + slots + 8u * uint32_t(i), 8);
    if ((__builtin_bswap64(v) | mask) != ~uint64_t(0)) {
#if defined(BF_DEV_TOOLS)
      g_polls_run.fetch_add(1, std::memory_order_relaxed);
#endif
      return false;
    }
  }
#if defined(BF_DEV_TOOLS)
  g_polls_empty.fetch_add(1, std::memory_order_relaxed);
#endif
  return true;
}
}  // namespace bf1943::jobwake_waiting
