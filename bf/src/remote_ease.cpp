// Other players' network corrections eased out instead of snapped (TekRantGaming, 30 Nov 2026: "player models stutter
// or shake violently" on 60 tick servers and in Custom Match, every time on the ROG Ally).
//
// A remote soldier is placed once a client tick by sub_822047F8(entity) (hooked in look.cpp, which tells us which): its transform (sub_822A7F30), its aim matrix
// (+688) and eye (+736) are built from its physics object's place, which the getter sub_821F0628 (vtable 820059D8 slot
// 1, the object's +16 less a height) hands over (called from 0x82204A90). Between network updates that place moves at
// the soldier's own speed; when an update for it lands the place jumps by the error the client's extrapolation had
// built up: with 24 bots a soldier hears every 12 to 30 ticks and the jump is 282 mm at the median, 871 mm at 90% (run
// ts_aim1, BF_DEV_AIMTICKS: steps of 74 mm a tick, then 223). At 30 ticks the same error was spread over half as many
// drawn steps and smoothed by the Xbox's 30 FPS; at 60 ticks and 60+ FPS (and the Ally's uneven frames) each update
// shows as a lurch of the whole body.
//
// Here the jump is kept off the drawn path: when the place differs from where its own last step would have taken it by
// more than its usual change (over 6 cm and over 1.2 steps), the difference is held as an offset that fades with a
// time constant of bf_smooth_remote_time. Only the place this placement reads is moved (the body, its weapon, its eye
// and name follow it); the physics object itself, the server and everything the game sends are untouched. Players'
// own games only (never a server), never the local soldier, never in a vehicle (the placement then takes the vehicle's
// seat, not the getter). bf_smooth_remote=false: the game's own snaps.

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>

#include "guest_readable.h"

REXCVAR_DEFINE_BOOL(bf_smooth_remote, true, "BF1943",
                    "Other players: ease network corrections over a moment instead of snapping (false: the game's own "
                    "jumps at each update)");
REXCVAR_DEFINE_DOUBLE(bf_smooth_remote_time, 0.1, "BF1943",
                      "Other players: how long a network correction takes to fade, in seconds (its time constant)");
REXCVAR_DEFINE_BOOL(bf_smooth_remote_vehicles, true, "BF1943",
                    "Other players' vehicles: ease network corrections over a moment instead of snapping (false: the "
                    "game's own jumps at each update)");
REXCVAR_DECLARE(bool, server);

namespace bf1943 {
uint64_t ClientTicks();          // vehicle_camera.cpp
uint32_t LocalSoldierEntity();   // look.cpp
int TickRate();                  // tick_rate.cpp
}  // namespace bf1943

namespace {

constexpr uint32_t kPlacerGetterReturn = 0x82204A90;  // sub_822047F8's call of the physics object's place

float LoadBeF(const uint8_t* p) {
  const uint32_t u = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
void StoreBeF(uint8_t* p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  p[0] = uint8_t(u >> 24), p[1] = uint8_t(u >> 16), p[2] = uint8_t(u >> 8), p[3] = uint8_t(u);
}

struct Ease {
  bool have = false;
  uint64_t tick = 0;
  std::array<double, 3> raw{}, step{}, off{};
  // The place's own steps a tick, the last three (corrections included): its step is their median, so a correction (a
  // one tick jump) never becomes its speed, two in a row are both eased, and a change of speed or direction (a start,
  // a turn, a vehicle first seen moving) is its step within two ticks.
  std::array<std::array<double, 3>, 3> steps{};
  int stepped = 0;
  std::chrono::steady_clock::time_point seen{};
};

std::mutex g_mutex;
std::unordered_map<uint32_t, Ease> g_eases;  // by entity
thread_local uint32_t t_entity = 0;          // the soldier sub_822047F8 is placing on this thread
std::atomic<uint64_t> g_eased{0}, g_eased_mm{0}, g_reset{0};
std::atomic<uint64_t> g_off_ticks{0}, g_off_mm{0}, g_off_max_mm{0}, g_off_over_250{0};  // soldiers' offsets (BF_DEV_EASE)

uint32_t EntityTransform(const uint8_t* base, uint32_t e);  // below
double Len(const std::array<double, 3>& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

// The place to draw for this tick's place p (the game's), under g_mutex.
// A soldier: a correction is a change over 6 cm and over 1.2 steps (a stop or a start is not), at most 3 m; anything
// over 4 m in a tick is a respawn. A vehicle moves its own step steadily (a plane a metre a tick, its update's error
// 0.77 m: run ts_setxf4): over 5 cm and a third of its step, at most 6 m; over 30 m a respawn.
struct Limits {
  double floor, share, most, respawn;
};
constexpr Limits kSoldier{0.06, 1.2, 3.0, 4.0};
constexpr Limits kVehicle{0.05, 0.33, 6.0, 30.0};
std::array<double, 3> Place(Ease& s, const std::array<double, 3>& p, uint64_t tick, const Limits& lim = kSoldier) {
  const auto now = std::chrono::steady_clock::now();
  s.seen = now;
  if (s.have && tick == s.tick) {  // placed again in the same tick: the same offset
    std::array<double, 3> out;
    for (int c = 0; c < 3; ++c) out[c] = p[c] + s.off[c];
    return out;
  }
  const uint64_t n = s.have ? tick - s.tick : 0;
  std::array<double, 3> moved;
  for (int c = 0; c < 3; ++c) moved[c] = p[c] - s.raw[c];
  // Tick-rate sensitive: "long unseen" is 6 ticks (0.2 s at 30, 0.1 s at 60, as played); left so 30 and 60 stay as
  // they are; above 60 it is under 0.1 s (a reset, no harm): make it seconds before such a rate is offered.
  if (!s.have || n == 0 || n > 6 || Len(moved) > lim.respawn) {  // new, long unseen, a respawn or a teleport
    if (s.have) g_reset.fetch_add(1, std::memory_order_relaxed);
    s = Ease{};
    s.have = true, s.tick = tick, s.raw = p, s.seen = now;
    return p;
  }
  const int rate = bf1943::TickRate();
  const double tick_s = 1.0 / double(rate > 0 ? rate : 60);
  const double tau = std::max(0.01, REXCVAR_GET(bf_smooth_remote_time));
  const double k = std::exp(-double(n) * tick_s / tau);
  std::array<double, 3> err;
  for (int c = 0; c < 3; ++c) s.off[c] *= k, err[c] = p[c] - (s.raw[c] + s.step[c] * double(n));
  const double e = Len(err), step = Len(s.step) * double(n);
  if (e > std::max(lim.floor, lim.share * step) && e < lim.most) {
    // A correction: the drawn place carries on from where it was going.
    for (int c = 0; c < 3; ++c) s.off[c] -= err[c];
    g_eased.fetch_add(1, std::memory_order_relaxed);
    g_eased_mm.fetch_add(uint64_t(e * 1000), std::memory_order_relaxed);
  }
  // Its step: the median of its last three (run ts_veh_diag1: with the step learnt only between corrections, a plane
  // first seen at a metre a tick was taken for a correction every tick and held 3 m behind; with it learnt on the tick
  // after each, a soldier corrected back and forth learnt a 1.3 m step from the second jump, ts_fin_on2).
  for (int c = 0; c < 3; ++c) s.steps[size_t(s.stepped % 3)][c] = moved[c] / double(n);
  ++s.stepped;
  if (s.stepped < 3) {
    for (int c = 0; c < 3; ++c) s.step[c] = moved[c] / double(n);
  } else {
    for (int c = 0; c < 3; ++c) {
      const double a = s.steps[0][c], b = s.steps[1][c], d = s.steps[2][c];
      s.step[c] = std::max(std::min(a, b), std::min(std::max(a, b), d));
    }
  }
  if (const double o = Len(s.off); o > lim.most / 2)
    for (int c = 0; c < 3; ++c) s.off[c] *= lim.most / 2 / o;
  s.raw = p, s.tick = tick;
  std::array<double, 3> out;
  for (int c = 0; c < 3; ++c) out[c] = p[c] + s.off[c];
  return out;
}

void Prune() {  // soldiers not placed for 10 s (gone, dead, out of range)
  static std::chrono::steady_clock::time_point last{};
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::seconds(10)) return;
  last = now;
  for (auto it = g_eases.begin(); it != g_eases.end();)
    it = now - it->second.seen > std::chrono::seconds(10) ? g_eases.erase(it) : std::next(it);
#if defined(BF_DEV_TOOLS)
  static const bool log = std::getenv("BF_DEV_EASE") != nullptr;
  if (log)
    REXLOG_INFO("BF smooth remote: {} soldiers, {} corrections eased ({} mm on average), {} resets; soldiers' offset "
                "{} mm on average over {} placements, the largest {} mm, {} over 250 mm",
                g_eases.size(), g_eased.load(), g_eased.load() ? g_eased_mm.load() / g_eased.load() : 0, g_reset.load(),
                g_off_ticks.load() ? g_off_mm.load() / g_off_ticks.load() : 0, g_off_ticks.load(), g_off_max_mm.exchange(0),
                g_off_over_250.load());
#endif
}

}  // namespace

namespace bf1943 {
// look.cpp's hook of sub_822047F8: the soldier being placed on this thread (0 after).
void RemoteEasePlacing(uint32_t entity) { t_entity = entity; }
}  // namespace bf1943

REX_EXTERN(__imp__sub_821F0628);
namespace {
// Where the soldiers' offset goes. "aim" (default): added to the aim matrix's position (+736, row 3 of +688) after the
// placement, which the drawn soldier is built from (sub_821F99B0 -> +928 -> the skeleton's root); the transform and
// the physics object keep the game's place. "getter": the place the placement reads (the first version): fed back
// into the game (run ts_easetick1: the game's own place then moved 64% of the way to the eased one on the next tick, its
// jerk 99% 481 mm against 143 with easing off, and the server's next update pulled it back: soldiers swinging).
bool AtGetter() {
#if defined(BF_DEV_TOOLS)
  static const bool getter = [] {
    const char* v = std::getenv("BF_DEV_EASE_AT");
    return v && std::strcmp(v, "getter") == 0;
  }();
  return getter;
#else
  return false;
#endif
}

// The soldier's eased place for its game place `raw` this tick, under nothing (takes g_mutex).
std::array<double, 3> EaseSoldier(uint32_t entity, const std::array<double, 3>& raw) {
  std::array<double, 3> drawn;
  std::lock_guard lock(g_mutex);
  Ease& es = g_eases[entity];
  const uint64_t tick = bf1943::ClientTicks();
  const bool new_tick = !es.have || es.tick != tick;
  const uint64_t eased_before = g_eased.load(std::memory_order_relaxed);
  drawn = Place(es, raw, tick);
#if defined(BF_DEV_TOOLS)
  // BF_DEV_EASE=2: each soldier's game place and offset once a tick (the first 60,000).
  static const bool ticks = [] {
    const char* v = std::getenv("BF_DEV_EASE");
    return v && *v == '2';
  }();
  static int lines = 0;
  if (ticks && new_tick && lines < 60000) {
    ++lines;
    REXLOG_INFO("BF ease tick: {:08X} {} {:.4f} {:.4f} {:.4f} off {:.4f} {:.4f} {:.4f}{}", entity, tick, raw[0], raw[1],
                raw[2], es.off[0], es.off[1], es.off[2],
                g_eased.load(std::memory_order_relaxed) != eased_before ? " eased" : "");
  }
#else
  (void)new_tick, (void)eased_before;
#endif
  const uint64_t o = uint64_t(Len(es.off) * 1000);
  g_off_ticks.fetch_add(1, std::memory_order_relaxed), g_off_mm.fetch_add(o, std::memory_order_relaxed);
  if (o > 250) g_off_over_250.fetch_add(1, std::memory_order_relaxed);
  if (o > g_off_max_mm.load(std::memory_order_relaxed)) g_off_max_mm.store(o, std::memory_order_relaxed);
  Prune();
  return drawn;
}

bool Wanted(uint32_t entity) {
  return entity && REXCVAR_GET(bf_smooth_remote) && !REXCVAR_GET(server) && entity != bf1943::LocalSoldierEntity();
}
}  // namespace

namespace bf1943 {
// look.cpp's hook of sub_822047F8, after the placement: the drawn soldier's place (aim mode).
void RemoteEasePlaced(uint8_t* base, uint32_t entity) {
  if (AtGetter() || !Wanted(entity)) return;
  // Corrections are told from the transform's place (the soldier's feet: a crouch or a jump moves the eye, not it); the
  // offset goes on the aim matrix's place (the eye, +736), which the drawn soldier follows.
  const uint32_t x = EntityTransform(base, entity);
  if (!x) return;
  const std::array<double, 3> raw{LoadBeF(base + x + 48), LoadBeF(base + x + 52), LoadBeF(base + x + 56)};
  if (!std::isfinite(raw[0]) || !std::isfinite(raw[1]) || !std::isfinite(raw[2])) return;
  const std::array<double, 3> drawn = EaseSoldier(entity, raw);
  uint8_t* p = base + entity + 736;
  for (int c = 0; c < 3; ++c) StoreBeF(p + 4 * c, float(LoadBeF(p + 4 * c) + (drawn[c] - raw[c])));
}
}  // namespace bf1943

REX_HOOK_RAW(sub_821F0628) {
  const uint32_t lr = uint32_t(ctx.lr), out = ctx.r3.u32;
  __imp__sub_821F0628(ctx, base);
  const uint32_t entity = t_entity;
  if (lr != kPlacerGetterReturn || !out || !AtGetter() || !Wanted(entity)) return;
  uint8_t* p = base + out;
  const std::array<double, 3> raw{LoadBeF(p), LoadBeF(p + 4), LoadBeF(p + 8)};
  if (!std::isfinite(raw[0]) || !std::isfinite(raw[1]) || !std::isfinite(raw[2])) return;
  const std::array<double, 3> drawn = EaseSoldier(entity, raw);
  for (int c = 0; c < 3; ++c) StoreBeF(p + 4 * c, float(drawn[c]));
}

// Other players' vehicles (bf_smooth_remote_vehicles). A vehicle's entity takes its body's transform once a tick through
// sub_821E86A8 -> its vtable's setter sub_821E8730 (called from 0x821E8704; BF_DEV_VEHXF, run ts_vehxf1), which sets
// it (sub_822A7F30) and hands the position on to a system by handle (sub_823C5438: not the physics). The matrix it is
// given is the body's own (its +356 object's slot 2), so the eased one goes in a copy of ours. The vehicle's riders and
// parts follow its transform (sub_821D3EA0 places them from it). Its physics keeps the game's place. Never the vehicle
// the local soldier sits in (tick_blend carries that one ahead with the camera): one within 12 m of the local soldier
// while the soldier is in a seat.
//
// Never a vehicle the client itself predicts either (bomber-0486, TekRantGaming 1 Dec 2026: "the bombers are stuttering
// now", outside and inside views). The air raid's bombers are flown from the bunker (the soldier's seat is the bunker's,
// so not near them) and the client runs their flight ahead of the server: at each server update it goes back to the
// server's state and runs the ticks since again, so their transform is set several times within one client tick (run
// raid_on1: on 1,350 of 4,092 ticks, every other vehicle once a tick), the first time at the place several ticks back.
// Eased, that rewound place was taken for a 1.4 to 2.5 m correction each time and the bomber drawn back and forth (its
// wobble against its camera 1.7 m at the median, 4.3 m at 99%; inside, the camera rides the bomber and both jerked 4.3 m
// against the world); not eased, 0.4 mm and 31 mm (raid_off1). A vehicle set twice in a tick at two places is left
// as the game has it (its last setting in the tick wins, as before) for 2 s from its last replay: run raid_fix1, 0.4 mm
// at the median and 52 mm at 99% outside (back and forth on 0.1% of frames, 66% before), the bomb sight's camera 4.9 mm
// at 99%. Other players' vehicles are never set twice in a tick (Guadalcanal with 24 bots, gc_fix_on1: none left alone).
namespace {
constexpr uint32_t kVehicleSetterReturn = 0x821E8704;
uint32_t g_vehicle_scratch = 0;
std::atomic<uint32_t> g_vehicle_slot{0};
constexpr uint32_t kVehicleSlots = 64;
std::unordered_map<uint32_t, Ease> g_vehicles;
struct Replay {
  uint64_t tick = ~0ull;
  std::array<double, 3> last{};
  std::chrono::steady_clock::time_point until{};
};
std::unordered_map<uint32_t, Replay> g_replays;  // by entity, under g_mutex
std::atomic<uint64_t> g_replayed{0};             // settings left alone as replays (BF_DEV_EASE)
// Under g_mutex: true while vehicle e is being replayed by the client's own prediction (set at two places in a tick).
bool Replayed(uint32_t e, const std::array<double, 3>& raw, uint64_t tick, std::chrono::steady_clock::time_point now) {
  Replay& r = g_replays[e];
  if (r.tick == tick && Len({raw[0] - r.last[0], raw[1] - r.last[1], raw[2] - r.last[2]}) > 0.001)
    r.until = now + std::chrono::seconds(2);
  r.tick = tick, r.last = raw;
#if defined(BF_DEV_TOOLS)
  // BF_DEV_EASE_REPLAYS=1: replays eased like any other vehicle, as before bomber-0486 (to compare).
  static const bool ease_replays = std::getenv("BF_DEV_EASE_REPLAYS") != nullptr;
  if (ease_replays) r.until = {};
#endif
  if (g_replays.size() > 256) {  // vehicles gone: keep only those replayed lately
    for (auto it = g_replays.begin(); it != g_replays.end();)
      it = it->second.until < now ? g_replays.erase(it) : std::next(it);
  }
  return now < r.until;
}
uint32_t LoadBe32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
// An entity's transform as sub_822A7BB0 finds it (its part tree's root, or the tree itself).
uint32_t EntityTransform(const uint8_t* base, uint32_t e) {
  const uint32_t flags = uint32_t(base[e + 46]) << 8 | base[e + 47];
  const uint32_t tree = LoadBe32(base + e + 48);
  if (!tree) return 0;
  return (flags & 0x100) ? tree + uint32_t(base[tree + 14]) * 80 + 16 : tree;
}
// Committed, readable guest memory (guest_readable.h).
bool Readable(uint32_t address, uint32_t size) {
  auto* state = rex::system::kernel_state();
  return state && bf1943::GuestCommittedReadable(state->memory(), address, size);
}
// The local soldier's place while it sits in a vehicle (false on foot or without one). Every pointer is checked before
// it is read: on the deploy screen the soldier entity can be one already freed, and its seat's memory gone with it
// (Mac Studio, 1 Dec 2026: SIGBUS reading 0x0FD00B49 here, twice; macOS faults on freed guest pages).
bool LocalSeated(const uint8_t* base, std::array<double, 3>& at) {
  const uint32_t me = bf1943::LocalSoldierEntity();
  if (!me || !Readable(me, 548)) return false;
  const uint32_t seat = LoadBe32(base + me + 544);
  if (!seat || !Readable(seat + 304, 4) || !LoadBe32(base + seat + 304)) return false;
  const uint32_t tree = LoadBe32(base + me + 48);
  if (!tree || !Readable(tree, 16)) return false;
  const uint32_t x = EntityTransform(base, me);
  if (!x || !Readable(x + 48, 12)) return false;
  for (int c = 0; c < 3; ++c) at[c] = LoadBeF(base + x + 48 + 4 * c);
  return true;
}
}  // namespace

REX_EXTERN(__imp__sub_821E8730);
REX_HOOK_RAW(sub_821E8730) {
  const uint32_t lr = uint32_t(ctx.lr), e = ctx.r3.u32, m = ctx.r4.u32;
  if (lr != kVehicleSetterReturn || !e || !m || !REXCVAR_GET(bf_smooth_remote_vehicles) || REXCVAR_GET(server))
    return __imp__sub_821E8730(ctx, base);
  const std::array<double, 3> raw{LoadBeF(base + m + 48), LoadBeF(base + m + 52), LoadBeF(base + m + 56)};
  if (!std::isfinite(raw[0]) || !std::isfinite(raw[1]) || !std::isfinite(raw[2])) return __imp__sub_821E8730(ctx, base);
  std::array<double, 3> seated{};
  const bool in_seat = LocalSeated(base, seated);
  std::array<double, 3> drawn = raw;
  {
    std::lock_guard lock(g_mutex);
    Ease& s = g_vehicles[e];
    const uint64_t tick = bf1943::ClientTicks();
    const bool replayed = Replayed(e, raw, tick, std::chrono::steady_clock::now());
    if (replayed || (in_seat && std::hypot(seated[0] - raw[0], seated[1] - raw[1], seated[2] - raw[2]) < 12.0)) {
      s = Ease{};  // ours: the game's place, and no offset carried out of it
      if (replayed) g_replayed.fetch_add(1, std::memory_order_relaxed);
    } else {
      drawn = Place(s, raw, tick, kVehicle);
#if defined(BF_DEV_TOOLS)
      static const bool vticks = [] {
        const char* v = std::getenv("BF_DEV_EASE");
        return v && *v == '2';
      }();
      static int vlines = 0;
      if (vticks && vlines < 30000) {
        ++vlines;
        REXLOG_INFO("BF ease vtick: {:08X} {} {:.4f} {:.4f} {:.4f} off {:.4f} {:.4f} {:.4f}", e, bf1943::ClientTicks(),
                    raw[0], raw[1], raw[2], s.off[0], s.off[1], s.off[2]);
      }
      static const bool log = std::getenv("BF_DEV_EASE") != nullptr;
      if (log) {
        struct Stat {
          uint64_t calls = 0, eased = 0;
          double off = 0, off_max = 0, step = 0;
        };
        static std::unordered_map<uint32_t, Stat> stats;
        static uint64_t eased_before = 0;
        static auto said = std::chrono::steady_clock::now();
        Stat& st = stats[e];
        ++st.calls;
        const uint64_t now_eased = g_eased.load();
        if (now_eased != eased_before) ++st.eased, eased_before = now_eased;
        const double o = Len(s.off);
        st.off += o, st.off_max = std::max(st.off_max, o), st.step += Len(s.step);
        if (std::chrono::steady_clock::now() - said > std::chrono::seconds(10)) {
          said = std::chrono::steady_clock::now();
          for (auto& [k, v] : stats)
            if (v.calls > 60)
              REXLOG_INFO("BF smooth vehicle {:08X}: {} ticks, {} eased, offset mean {:.3f} max {:.3f} m, step {:.3f} m",
                          k, v.calls, v.eased, v.off / v.calls, v.off_max, v.step / v.calls);
          REXLOG_INFO("BF smooth vehicle: {} settings left alone as the client's own replays", g_replayed.load());
          stats.clear();
        }
      }
#endif
    }
    if (g_vehicles.size() > 256)  // vehicles destroyed and gone: start again
      g_vehicles.clear();
  }
  if (drawn == raw) return __imp__sub_821E8730(ctx, base);
  if (!g_vehicle_scratch) {
    static std::mutex alloc;
    std::lock_guard lock(alloc);
    if (!g_vehicle_scratch) {
      const uint32_t at = REX_KERNEL_MEMORY()->SystemHeapAlloc(kVehicleSlots * 64 + 64);
      g_vehicle_scratch = at ? (at + 63) & ~63u : 0;
    }
  }
  if (!g_vehicle_scratch) return __imp__sub_821E8730(ctx, base);
  const uint32_t slot = g_vehicle_scratch + (g_vehicle_slot.fetch_add(1) % kVehicleSlots) * 64;
  std::memcpy(base + slot, base + m, 64);
  for (int c = 0; c < 3; ++c) StoreBeF(base + slot + 48 + 4 * c, float(drawn[c]));
  ctx.r4.u64 = slot;
  __imp__sub_821E8730(ctx, base);
}
