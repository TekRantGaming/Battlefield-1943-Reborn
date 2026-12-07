// Developer aid (BF_DEV_TOOLS builds only): how often some guest functions run, logged every 5 s with
// BF_CALL_RATE=1. The list: the functions that load a fixed 1/30 second (0.0333333) constant, to find any that step
// the game by a fixed 30 Hz frame while it runs faster (frame_rate.cpp).

#if defined(BF_DEV_TOOLS)

#include <atomic>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <array>
#include <cmath>
#include <mutex>
#include <unordered_map>

#include "sim_clock.h"

#include <rex/hook.h>
#include <rex/logging.h>

namespace {

bool RateOn() {
  static const bool on = [] {
    const char* v = std::getenv("BF_CALL_RATE");
    return v && *v == '1';
  }();
  return on;
}

// Tick-rate sensitive (a probe, 2 Dec 2026): from index 10, the readers of the image's fixed 1/60 (0x82008AF4), to tell
// which run once a tick (a fixed step taken per tick: twice the time a second at 60) from once a frame or once ever.
// Found (runs cr-30, cr-60): 8233A4C0 and 82922200 run every tick; the first scales the 1/60 by its argument (5 x the
// tick's dt), the second gets the dt as well and keeps 1/60 as a fixed inner physics step: both left. The rest run on
// events or not at all in a round.
constexpr uint32_t kFunctions[] = {0x822147A8, 0x82290960, 0x822E8A50, 0x823C78C8, 0x82512580, 0x82522430,
                                   0x8253EDF8, 0x82739138, 0x827899A8, 0x828B57F0, 0x8222A368, 0x822FB878,
                                   0x8233A4C0, 0x82476208, 0x82705828, 0x8270A5B0, 0x8270B538, 0x8291A988,
                                   0x82922200, 0x829264C0};
std::atomic<uint32_t> g_calls[std::size(kFunctions)];

void Count(int i) {
  if (!RateOn()) return;
  g_calls[i]++;
  static std::atomic<int64_t> last{0};
  const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t was = last.load();
  if (now - was >= 5 && last.compare_exchange_strong(was, now)) {
    std::string text;
    for (size_t k = 0; k < std::size(kFunctions); ++k)
      text += fmt::format(" {:08X}:{}", kFunctions[k], g_calls[k].exchange(0));
    REXLOG_INFO("BF call rate (5 s):{}", text);
  }
}

}  // namespace

#define BF_COUNTED(index, addr)    \
  REX_EXTERN(__imp__sub_##addr);   \
  REX_HOOK_RAW(sub_##addr) {       \
    Count(index);                  \
    __imp__sub_##addr(ctx, base);  \
  }

BF_COUNTED(0, 822147A8)
BF_COUNTED(1, 82290960)
BF_COUNTED(2, 822E8A50)
// Physics speed check (TekRantGaming: falling trees and rubble in slow motion at a high frame rate): every 5 s, the float
// arguments the next call got.
#define BF_COUNTED_ARGS(index, addr)                                                                               REX_EXTERN(__imp__sub_##addr);                                                                                  REX_HOOK_RAW(sub_##addr) {                                                                                        Count(index);                                                                                                   if (RateOn()) {                                                                                                   static std::atomic<int64_t> last{0};                                                                            const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(                                                              std::chrono::steady_clock::now().time_since_epoch()).count();                           int64_t was = last.load();                                                                                      if (now - was >= 5000 && last.compare_exchange_strong(was, now))                                                  REXLOG_INFO("BF call args " #addr ": f1 {:.6f} f2 {:.6f} f3 {:.6f} r3 {:08X} r4 {:08X}", ctx.f1.f64,                          ctx.f2.f64, ctx.f3.f64, ctx.r3.u32, ctx.r4.u32);                                                }                                                                                                               __imp__sub_##addr(ctx, base);                                                                                 }
BF_COUNTED_ARGS(3, 823C78C8)
BF_COUNTED(4, 82512580)
BF_COUNTED(10, 8222A368)
BF_COUNTED(11, 822FB878)
BF_COUNTED_ARGS(12, 8233A4C0)
BF_COUNTED(13, 82476208)
BF_COUNTED(14, 82705828)
BF_COUNTED(15, 8270A5B0)
BF_COUNTED(16, 8270B538)
BF_COUNTED(17, 8291A988)
BF_COUNTED_ARGS(18, 82922200)
BF_COUNTED(19, 829264C0)
BF_COUNTED(5, 82522430)
// 8253EDF8 is hooked in frame_rate.cpp (bf_physics_tick_time): not counted here.
// sub_82739138 (the particle manager's frame) is hooked in effects.cpp: not counted here.
// The game timer's per frame step (sub_822C7388(timer)): mode at +40, frame time at +72 (double), time scale at
// +88, the tick rate at +96 (doubles), ticks at +48. Logged every 5 s with BF_CALL_RATE=1: how far the ticks and
// the frame times moved in that time.
// BF_DEV_FRAME_TRACE=<n> (srv-0486, 30 Nov 2026: 1.5 to 4.5% of a 60 tick server's ticks started a whole tick late,
// Windows and Linux alike): once the server has ticked for 60 s, its next n timer steps (the caller, the time it
// waited in the step, the ticks to run) and each server tick's start (DevFrameTraceTick, server_rotation.cpp), all on
// one clock in ms, one line each, to see where a late tick's time went.
namespace {
std::atomic<int64_t> g_trace_left{-1};  // lines still to write; -1: not begun
std::chrono::steady_clock::time_point g_trace_t0{};
long TraceLines() {
  static const long n = [] {
    const char* v = std::getenv("BF_DEV_FRAME_TRACE");
    return v && *v ? std::atol(v) : 0L;
  }();
  return n;
}
double TraceMs(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(t - g_trace_t0).count();
}
}  // namespace
namespace bf1943 {
// Each server tick's start (server_rotation.cpp's tick hook); begins the trace 60 s after the first one.
void DevFrameTraceTick() {
  if (!TraceLines()) return;
  const auto now = std::chrono::steady_clock::now();
  static const auto first = now;
  static bool begun = false;  // once: a trace that ran out stays out (its count then goes below 0)
  if (!begun) {
    if (now - first < std::chrono::seconds(60)) return;
    begun = true, g_trace_t0 = now, g_trace_left = TraceLines();
  }
  if (g_trace_left.fetch_sub(1) > 0) REXLOG_INFO("BF frame trace: tick at {:.3f}", TraceMs(now));
}
}  // namespace bf1943

namespace bf1943 {
}
// After each game timer step in developer builds (tick_rate.cpp's sub_822C7388 hook): the frame trace and the timers'
// numbers (BF_CALL_RATE).
namespace bf1943 {
void DevTimerAfter(PPCContext& ctx, uint8_t* base, uint32_t timer, uint32_t caller,
                   std::chrono::steady_clock::time_point trace_in) {
  if (TraceLines() && g_trace_left.load() > 0 && g_trace_left.fetch_sub(1) > 0) {
    const auto out = std::chrono::steady_clock::now();
    const auto be32 = [&](uint32_t a) {
      return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
    };
    REXLOG_INFO("BF frame trace: timer {:08X} from {:08X} in {:.3f} out {:.3f} (waited {:.3f}), ticks {} to {}", timer,
                caller, TraceMs(trace_in), TraceMs(out), TraceMs(out) - TraceMs(trace_in), be32(timer + 52),
                be32(timer + 48));
  }
  if (!RateOn()) return;
  auto u32 = [&](uint32_t a) {
    return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
  };
  auto f64 = [&](uint32_t a) {
    const uint64_t bits = uint64_t(u32(a)) << 32 | u32(a + 4);
    double value;
    std::memcpy(&value, &bits, 8);
    return value;
  };
  static uint32_t first_ticks = 0, frames = 0;
  static double time_sum = 0;
  static std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
  if (!frames) first_ticks = u32(timer + 48);
  ++frames;
  time_sum += f64(timer + 72);
  const auto now = std::chrono::steady_clock::now();
  const double real = std::chrono::duration<double>(now - since).count();
  if (real >= 5) {
    REXLOG_INFO("BF timer {:08X}: mode {} frames {} in {:.2f} s, frame times sum {:.3f} s, ticks +{} (rate {} scale {} "
                "last step {:.5f})",
                timer, u32(timer + 40), frames, real, time_sum, u32(timer + 48) - first_ticks, f64(timer + 96),
                f64(timer + 88), f64(timer + 72));
    frames = 0;
    time_sum = 0;
    since = now;
  }
}
}  // namespace bf1943

// The client's update (sub_823961E8(client, frame time, ...)): with [client+192] == 0 it steps the client once a
// frame with the frame time, otherwise once per 30 Hz tick. Logged every 5 s with BF_CALL_RATE=1; BF_VARSTEP=1 runs
// the update as if the field were 0 (experiment: the variable step path for the online client). Called from
// tick_blend.cpp's hook of the update (all builds); true when it ran the update itself.
REX_EXTERN(__imp__sub_823961E8);
namespace bf1943 {
bool DevClientUpdate(PPCContext& ctx, uint8_t* base) {
  const uint32_t client = ctx.r3.u32;
  const uint32_t mode = uint32_t(base[client + 192]) << 24 | base[client + 193] << 16 | base[client + 194] << 8 |
                        base[client + 195];
  if (RateOn()) {
    static std::atomic<int64_t> last{0};
    const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
    int64_t was = last.load();
    if (now - was >= 5 && last.compare_exchange_strong(was, now))
      REXLOG_INFO("BF client update {:08X}: mode +192 = {}, frame time {:.4f}, ticks {}", client, mode, ctx.f1.f64,
                  ctx.r5.u32);
  }
  static const bool varstep = [] {
    const char* v = std::getenv("BF_VARSTEP");
    return v && *v == '1';
  }();
  // Only the online client's value 2: before the client is set up the field holds stale heap bytes (run vs60v), and
  // it is put back only if the update left it at 0.
  if (varstep && mode == 2) {
    std::memset(base + client + 192, 0, 4);
    __imp__sub_823961E8(ctx, base);
    if (!base[client + 192] && !base[client + 193] && !base[client + 194] && !base[client + 195]) base[client + 195] = 2;
    return true;
  }
  return false;
}
}  // namespace bf1943

BF_COUNTED(8, 827899A8)
BF_COUNTED(9, 828B57F0)

// BF_DEV_NETTIME=<seconds>: the network clock's update (sub_82763BE0(clock r3, f1)), from that many seconds after its
// first call, 1,500 calls: the wall time, f1, the clock's time (+0x54), its step (+0x58), the offset to the server's
// time (+0x5C), the server time it estimates (+0x88) and that estimate's step (+0x94), and its flags (+0x84 to +0x86,
// +0xC4). Remote players are placed at that estimate: does it run at the wall clock's speed at 60 ticks?
REX_EXTERN(__imp__sub_82763BE0);
REX_HOOK_RAW(sub_82763BE0) {
  static const double start = [] {
    const char* v = std::getenv("BF_DEV_NETTIME");
    return v && *v ? std::atof(v) : -1.0;
  }();
  if (start < 0) return __imp__sub_82763BE0(ctx, base);
  const uint32_t c = ctx.r3.u32;
  const double f1 = ctx.f1.f64;
  __imp__sub_82763BE0(ctx, base);
  static const auto first = std::chrono::steady_clock::now();
  static std::atomic<int> lines{0};
  const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count();
  if (!c || t < start || lines.fetch_add(1) >= 1500) return;
  auto f = [&](uint32_t o) {
    const uint8_t* p = base + c + o;
    const uint32_t u = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    float v;
    std::memcpy(&v, &u, 4);
    return double(v);
  };
  REXLOG_INFO("BF net clock {:08X}: t {:.4f} f1 {:.5f} time {:.4f} step {:.5f} offset {:.5f} server {:.4f} sstep {:.5f} "
              "flags {} {} {} {}",
              c, t, f1, f(0x54), f(0x58), f(0x5C), f(0x88), f(0x94), base[c + 0x84], base[c + 0x85], base[c + 0x86],
              base[c + 0xC4]);
}

// BF_DEV_SETXF=<seconds>: an entity's transform being set (sub_822A7F30(entity r3, matrix r4, r5)), from that many
// seconds after its first call, the next 30,000 calls that move the entity over 1 mm since its last: the caller, the
// client's tick and update, whether inside the client's tick, and the new and old position. Who places remote soldiers
// between network updates, and with what step (the 0.82 speed at 60 ticks)?
namespace bf1943 {
uint64_t ClientTicks();    // vehicle_camera.cpp
uint64_t ClientUpdates();  // tick_blend.cpp
extern std::atomic<bool> g_in_client_tick;  // vehicle_camera.cpp
}  // namespace bf1943
REX_EXTERN(__imp__sub_822A7F30);
REX_HOOK_RAW(sub_822A7F30) {
  static const double start = [] {
    const char* v = std::getenv("BF_DEV_SETXF");
    return v && *v ? std::atof(v) : -1.0;
  }();
  if (start < 0) return __imp__sub_822A7F30(ctx, base);
  auto f = [&](uint32_t a) {
    const uint8_t* p = base + a;
    const uint32_t u = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    float v;
    std::memcpy(&v, &u, 4);
    return double(v);
  };
  const uint32_t e = ctx.r3.u32, m = ctx.r4.u32, lr = uint32_t(ctx.lr), r5 = ctx.r5.u32;
  static const auto first = std::chrono::steady_clock::now();
  const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count();
  static std::atomic<int> lines{0};
  {
    static std::atomic<uint64_t> calls{0}, after{0};
    static std::atomic<int64_t> said{0};
    ++calls;
    if (t >= start) ++after;
    const int64_t sec = int64_t(t);
    int64_t was = said.load();
    if (sec - was >= 5 && said.compare_exchange_strong(was, sec))
      REXLOG_INFO("BF setxf: {} calls, {} after {:.0f} s, {} lines", calls.load(), after.load(), start, lines.load());
  }
  if (e && m && t >= start && lines.load() < 30000) {
    const double x = f(m + 48), y = f(m + 52), z = f(m + 56);
    static std::mutex mu;
    static std::unordered_map<uint32_t, std::array<double, 3>> last;
    std::lock_guard lock(mu);
    auto& l = last[e];
    const double d = std::sqrt((x - l[0]) * (x - l[0]) + (y - l[1]) * (y - l[1]) + (z - l[2]) * (z - l[2]));
    static std::atomic<int> raw{0};
    if (raw.fetch_add(1) < 400)
      REXLOG_INFO("BF setxf raw: e {:08X} lr {:08X} r5 {:X} tick {} in {} pos {:.4f} {:.4f} {:.4f} d {:.4f}", e, lr, r5,
                  bf1943::ClientTicks(), bf1943::g_in_client_tick.load(std::memory_order_relaxed) ? 1 : 0, x, y, z, d);
    if (d > 0.001 && d < 5.0 && lines.fetch_add(1) < 30000)
      REXLOG_INFO("BF setxf: e {:08X} lr {:08X} r5 {:X} tick {} update {} in {} t {:.4f} pos {:.4f} {:.4f} {:.4f} d {:.4f}", e,
                  lr, r5, bf1943::ClientTicks(), bf1943::ClientUpdates(),
                  bf1943::g_in_client_tick.load(std::memory_order_relaxed) ? 1 : 0, t, x, y, z, d);
    l = {x, y, z};
  }
  __imp__sub_822A7F30(ctx, base);
}


// BF_DEV_RATE_PROBE (tick-rate and frame-rate checks, 3 Dec 2026; tools/rate_compare.py): each shot (sub_822DC330, which
// sets the firing object's cooldown +0x68 to the shot interval, recoil.cpp), the game time since that weapon's last
// shot when it fired again as soon as it could (a held trigger: a gap of 0.9 x its interval to the interval and a tick
// and a half): "shot_gap <interval in ms> <seconds>". A shot comes at a tick, so the gap is the interval rounded up to
// whole ticks (at 30 Hz the 100 ms of a 600 a minute gun is 3 ticks, at 100 Hz 10). Other gaps (a new burst, a shot of
// another weapon on the same object: some were shorter than the interval) are not counted. Server and client alike.
namespace bf1943 {
double TickSeconds();  // tick_rate.cpp
}
REX_EXTERN(__imp__sub_822DC330);
REX_HOOK_RAW(sub_822DC330) {
  static const bool probe = std::getenv("BF_DEV_RATE_PROBE") != nullptr;
  const uint32_t object = ctx.r3.u32;
  __imp__sub_822DC330(ctx, base);
  if (!probe || object < 0x10000) return;
  const auto be32 = [&](uint32_t a) {
    return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
  };
  const float interval = std::bit_cast<float>(be32(object + 0x68));
  if (!(interval > 0.005f && interval < 5.0f)) return;
  static std::mutex m;
  static std::unordered_map<uint32_t, bf1943::sim::Clock::time_point> last;
  const auto now = bf1943::sim::Clock::now();
  std::lock_guard lock(m);
  auto [it, fresh] = last.try_emplace(object, now);
  if (!fresh) {
    const double gap = std::chrono::duration<double>(now - it->second).count();
    if (gap >= 0.9 * interval && gap <= interval + 1.5 * bf1943::TickSeconds()) REXLOG_INFO("BF rate probe: shot_gap {:.0f} {:.4f}", interval * 1000.0, gap);
    it->second = now;
  }
}
#endif  // BF_DEV_TOOLS
