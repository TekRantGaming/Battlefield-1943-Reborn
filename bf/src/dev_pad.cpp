// Developer aid (BF_DEV_TOOLS builds only): a scripted virtual controller for unattended runs. When BF_DEV_PAD is
// set, the game gets an input system with only this pad in it, so a real controller (maybe TekRantGaming's hands) never
// mixes in, and no window focus is needed: the driver answers whether or not the window is active.
//
//   BF_DEV_PAD=<seconds>:<button>,<seconds>:<button>,...   seconds count from the game's first pad read; each press
//   is held for 0.2 seconds, or <button>/<seconds> holds it longer. Buttons: start back a b x y up down left right
//   lb rb lt rt ls rs, and the left stick held fully over: lsr lsl lsu lsd (right, left, up, down; walk tests).
//
// Same script format as Sneak King's dev_pad.cpp, but as an input driver (no title addresses): the runtime calls it
// for XamInputGetState and GetCapabilities; SDK v0.11+ makes the keystrokes from the button changes itself.

#if defined(BF_DEV_TOOLS)

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <array>
#include <span>
#include <string_view>

#include <rex/driver.h>
#include <rex/driver_context.h>
#include <rex/driver_module.h>
#include <rex/driver_registration.h>
#include <rex/hid/input_driver.h>
#include <rex/hid/pad.h>
#include <rex/logging.h>
#include <rex/module.h>

#include "bot_pilot_course.h"
#include "bot_pilot_plan.h"

namespace bf1943 {
void GameCommand(const std::string& name, const std::string& args);  // auto_join.cpp: as the game's menu sends it
void DevScanGuestRanges(const uint8_t* base, const std::function<void(uint64_t, uint64_t)>& fn);  // bots.cpp
std::vector<std::pair<uint32_t, uint32_t>> PilotMagazines(const uint8_t* base);  // below: each weapon state's count
std::vector<uint32_t> DevConceptInputs(const uint8_t* base, int c);  // native_input.cpp: the game's bindings
std::string DevBindingsText(const uint8_t* base);
int DevDeployScreenKit();                       // flash_mouse.cpp: the kit the deploy screen last told the game
std::filesystem::path MenuUserDir();            // game_menu.cpp
void DevPilotMouse(double x, double y);         // look.cpp: the pilot's mouse, counts a second
float VehicleViewReach();                       // tick_blend.cpp
bool DevCameraPosition(const uint8_t* base, float out[3]);  // vehicle_camera.cpp: the camera's place: the vehicle view's distance from its root (m), -1
namespace report {
bool TakeScreenshot(const std::filesystem::path& user_dir);  // report.cpp: <user dir>/screenshots
}
void FlashCall(const std::string& path);        // auto_join.cpp: a function of the game's menu
}
#include <functional>
#include <fmt/format.h>
#include <rex/system/kernel_state.h>
#include "guest_readable.h"
#include <rex/hook.h>
#if defined(_WIN32)
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <cmath>

namespace bf1943 {
namespace {

// Where a found count lives, for a hook that reads it without a scan: the object holding each of its addresses (the
// nearest word before it that points to a vtable in the image), the places that point into those objects, and the
// places that point to those places' objects, in the heaps and the image's data (marked "image": a path from there
// is stable). Each logged as "BF pilot ammo trace".
void TraceHolders(const uint8_t* base, const std::vector<uint32_t>& at) {
  auto* mem = rex::system::kernel_state()->memory();
  const auto readable = [&](uint32_t a, uint32_t n) { return a >= 0x10000 && GuestCommittedReadable(mem, a, n); };
  const auto be32 = [&](uint32_t a) {
    const uint8_t* p = base + a;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  const auto code = [](uint32_t a) { return a >= 0x82000000u && a < 0x84000000u; };
  const auto holder = [&](uint32_t a, uint32_t reach) -> std::pair<uint32_t, uint32_t> {  // object start, vtable
    for (uint32_t off = 0; off <= reach && off <= a; off += 4) {
      const uint32_t o = (a & ~3u) - off;
      if (!readable(o, 4)) break;
      const uint32_t v = be32(o);
      if (code(v) && readable(v, 4) && code(be32(v))) return {o, v};
    }
    return {0, 0};
  };
  const auto every = [&](auto&& fn) {  // the heaps, then the image's data
    DevScanGuestRanges(base, [&](uint64_t s, uint64_t e) {
      for (uint64_t a = s; a + 4 <= e; a += 4) fn(uint32_t(a), false);
    });
    for (uint64_t r = 0x82000000; r < 0x84000000; r += 0x10000)
      if (readable(uint32_t(r), 0x10000))
        for (uint64_t a = r; a < r + 0x10000; a += 4) fn(uint32_t(a), true);
  };
  std::vector<uint32_t> objects;
  for (uint32_t a : at) {
    const auto [o, v] = holder(a, 0x2000);
    REXLOG_INFO("BF pilot ammo trace: count at {:08X} in an object at {:08X} (+{:#x}), vtable {:08X}", a, o, a - o, v);
    if (o) objects.push_back(o);
  }
  for (int level = 1; level <= 2 && !objects.empty(); ++level) {
    std::vector<uint32_t> next;
    int logged = 0;
    every([&](uint32_t a, bool image) {
      const uint32_t w = be32(a);
      for (uint32_t o : objects)
        if (w >= o && w < o + 0x40 && logged < 60) {
          const auto [ho, hv] = image ? std::pair<uint32_t, uint32_t>{0, 0} : holder(a, 0x1000);
          REXLOG_INFO("BF pilot ammo trace: level {}: {:08X}{} points to {:08X}+{:#x}; it is in an object at {:08X} "
                      "(+{:#x}), vtable {:08X}", level, a, image ? " (image)" : "", o, w - o, ho, ho ? a - ho : 0, hv);
          ++logged;
          if (ho && std::find(next.begin(), next.end(), ho) == next.end()) next.push_back(ho);
        }
    });
    objects = std::move(next);
  }
}

// BF_PILOT_AMMO_SCAN=<rounds> (a course's steps, the player's game): where the player's game keeps the magazine's count
// (the server's weapon has none: run pilot-weapon-probe2). At the first press of fire, every place in guest memory
// holding <rounds> (a full magazine, the class's: 30 the Thompson) as a word, a half word or a whole float is a
// candidate, read before the shot (the game waits on its pad read); each poll after, one whose value leaves 0..rounds
// is dropped and its steps down and up are counted; at fire's release, one that never stepped down is dropped. The
// candidates left are logged each second: the magazine steps down a shot at a time and fills at the reload.
void PilotAmmoScan(uint16_t buttons, int step) {
  static const int full = [] {
    const char* v = std::getenv("BF_PILOT_AMMO_SCAN");
    return v && *v ? std::atoi(v) : 0;
  }();
  if (full <= 0 || full > 1000) return;
  struct Candidate {
    uint32_t at;
    uint8_t kind;  // 0 a word, 1 a half word, 2 a float
    int16_t last;
    uint16_t down, up, ones, jumps;  // ones: steps down by exactly one (a shot); jumps: any other change
  };
  static std::vector<Candidate> cands;
  static bool scanned = false, firing = false;
  static int last_step = -1;
  static auto next_log = std::chrono::steady_clock::now();
  auto* ks = rex::system::kernel_state();
  const uint8_t* base = ks && ks->memory() ? ks->memory()->virtual_membase() : nullptr;
  if (!base) return;
  const auto be32 = [&](uint32_t a) {
    const uint8_t* p = base + a;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  const auto value = [&](const Candidate& c) -> int {  // -1: not a count
    const uint32_t w = be32(c.at & ~3u);
    if (c.kind == 0) return w <= uint32_t(full) ? int(w) : -1;
    if (c.kind == 1) {
      const uint32_t h = (c.at & 2) ? (w & 0xFFFF) : (w >> 16);
      return h <= uint32_t(full) ? int(h) : -1;
    }
    float f;
    std::memcpy(&f, &w, 4);
    return f >= 0 && f <= float(full) && f == std::floor(f) ? int(f) : -1;
  };
  const bool fire = buttons & bf1943::pilot::kFire;
  if (fire && !scanned) {
    scanned = true;
    const auto t0 = std::chrono::steady_clock::now();
    float ff = float(full);
    uint32_t fw;
    std::memcpy(&fw, &ff, 4);
    DevScanGuestRanges(base, [&](uint64_t start, uint64_t end) {
      for (uint64_t a = start; a + 4 <= end; a += 4) {
        const uint32_t w = be32(uint32_t(a));
        if (w == uint32_t(full)) cands.push_back({uint32_t(a), 0, int16_t(full), 0, 0, 0, 0});
        else if (w == fw) cands.push_back({uint32_t(a), 2, int16_t(full), 0, 0, 0, 0});
        else {
          if ((w >> 16) == uint32_t(full)) cands.push_back({uint32_t(a), 1, int16_t(full), 0, 0, 0, 0});
          if ((w & 0xFFFF) == uint32_t(full)) cands.push_back({uint32_t(a + 2), 1, int16_t(full), 0, 0, 0, 0});
        }
      }
    });
    REXLOG_INFO("BF pilot ammo scan: {} places hold {} ({:.0f} ms)", cands.size(), full,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
  if (!scanned) return;
  std::erase_if(cands, [&](Candidate& c) {
    const int v = value(c);
    if (v < 0) return true;
    if (v < c.last) c.down += uint16_t(c.last - v);
    else if (v > c.last) ++c.up;
    if (v == c.last - 1) ++c.ones;
    else if (v != c.last) ++c.jumps;
    c.last = int16_t(v);
    return false;
  });
  if (firing && !fire) std::erase_if(cands, [](const Candidate& c) { return c.down == 0; });
  static bool traced = false;
  if (firing && !fire && !traced) {  // the count: the words stepping most by one (one count and its mirrors)
    uint16_t most = 0;
    for (const Candidate& c : cands)
      if (c.kind == 0) most = std::max(most, c.ones);
    if (most >= 20) {
      traced = true;
      std::vector<uint32_t> at;
      for (const Candidate& c : cands)
        if (c.kind == 0 && c.ones + 2 >= most) at.push_back(c.at);
      TraceHolders(base, at);
    }
  }
  firing = fire;
  const auto now = std::chrono::steady_clock::now();
  if (now < next_log && step == last_step) return;
  next_log = now + std::chrono::seconds(1), last_step = step;
  std::vector<const Candidate*> top;
  for (const Candidate& c : cands) top.push_back(&c);
  const size_t n = std::min<size_t>(top.size(), 20);
  const auto score = [](const Candidate* c) { return int(c->ones) - 2 * int(c->jumps); };  // a count, not a swing
  std::partial_sort(top.begin(), top.begin() + n, top.end(),
                    [&](const Candidate* a, const Candidate* b) { return score(a) > score(b); });
  std::string out;
  for (size_t i = 0; i < n; ++i)
    out += fmt::format(" [{:08X}{} {} ones {} jumps {} up {}]", top[i]->at, "wht"[top[i]->kind], top[i]->last,
                       top[i]->ones, top[i]->jumps, top[i]->up);
  REXLOG_INFO("BF pilot ammo scan: step {} fire {}: {} left:{}", step, int(fire), cands.size(), out);
  std::string mags;
  for (const auto& [obj, count] : PilotMagazines(base)) mags += fmt::format(" [{:08X}: {}]", obj, count);
  REXLOG_INFO("BF pilot magazine (hooked): step {}:{}", step, mags);
}

struct TimerCandidate {
  uint32_t at;
  bool is_float;
  float first, last;
  float ran;  // seconds since the first poll (-1 before it)
};

// A timer kept as the time it ends (the clock compared with it, nothing counting down: run pilot-timers2-wake found
// no countdown ending as the launcher came back): at a scanned step's end (the weapon back in hand), each clock the
// scan saw running (a float at 1/s) gives a window, its value now less up to 0.4 s (the
// course presses the switch every 0.3 s), and every place in guest memory (each once) whose value lies in one is
// counted, not round (a multiple of 0.05); one matched at an earlier sweep too is logged with the steps: "BF pilot
// deadline: step N <addr> <value> (clock <addr> <value>), matched at steps A B". The same place at both of a weapon's
// waits is its timer's end.
void DeadlineSweep(const uint8_t* base, int step, const std::vector<TimerCandidate>& running) {
  struct Clock {
    uint32_t at;
    bool is_float;
    double lo, hi, now;
  };
  std::vector<Clock> clocks;
  for (const TimerCandidate& c : running) {
    if (c.ran < 1.0f) continue;
    const double r = (c.last - c.first) / c.ran;
    if (!c.is_float || std::abs(r - 1.0) >= 0.05) continue;  // seconds (ticks' and ms' windows matched 263135 places)
    if (std::any_of(clocks.begin(), clocks.end(), [&](const Clock& k) {
          return k.is_float == c.is_float && std::abs(k.now - c.last) < 1e-3;
        }))
      continue;  // the same clock's copies
    clocks.push_back({c.at, c.is_float, c.last - 0.4 * r, c.last + 0.05 * r, c.last});
  }
  if (clocks.empty()) return;
  static std::map<uint32_t, std::vector<int>> found;  // across the sweeps: the steps each place matched at
  std::vector<bool> seen(1u << 27);
  int matched = 0, repeated = 0;
  DevScanGuestRanges(base, [&](uint64_t s, uint64_t e) {
    for (uint64_t a = s; a + 4 <= e; a += 4) {
      if (a >= 0xA0000000u) {
        const uint32_t phys = (uint32_t(a) & 0x1FFFFFFF) >> 2;
        if (seen[phys]) continue;
        seen[phys] = true;
      }
      const uint8_t* p = base + a;
      const uint32_t w = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
      float f;
      std::memcpy(&f, &w, 4);
      const double v = double(f);
      if (!std::isfinite(v) || v * 20 == std::floor(v * 20)) continue;  // round numbers: constants, not v + 9.13 s
      for (const Clock& k : clocks) {
        if (!(v >= k.lo && v <= k.hi) || uint32_t(a) == k.at || v == k.now) continue;  // not the clock's copies
        auto& steps = found[uint32_t(a)];
        steps.push_back(step);
        ++matched;
        if (steps.size() >= 2) {
          ++repeated;
          std::string at;
          for (int n : steps) at += fmt::format(" {}", n);
          REXLOG_INFO("BF pilot deadline: step {} {:08X} {:.3f} (clock {:08X} {:.3f}), matched at steps{}", step,
                      uint32_t(a), v, k.at, k.now, at);
        }
        break;
      }
    }
  });
  REXLOG_INFO("BF pilot deadline: step {}: {} clocks, {} places, {} matched before", step, clocks.size(), matched,
              repeated);
}

// BF_PILOT_HEAT_SCAN=<fire step>,<cool step> (the player's game): where a mounted gun's heat lives (the user, 5 Dec
// 2026: no ammunition, heat only; it climbs a shot at a time from 0, so the timer scan, steady and not 0, missed it:
// run pilot-aa3-wake). At the fire step's start every guest word is kept (each once, not its mirrors); 1.5 s in, those
// that went up (a float from 0 to 10000, or a word from 0 to 100000) are the candidates. An automatic's heat saws (up
// a shot, down between: dropping any that fell kept only flags, run pilot-aa4-wake), so through the fire step none is
// dropped; at its end those that changed 10 times or more and rose stay, and at the cool step's end those with sane
// values all along that only fell while cooling (and fell) are logged with their values every 0.5 s from the firing's start: "BF pilot heat: <addr> f|w N changes, every
// 0.5 s from firing: v v v ...".
void PilotHeatScan(int step) {
  static const std::pair<int, int> steps = [] {
    const char* v = std::getenv("BF_PILOT_HEAT_SCAN");
    int a = 0, b = 0;
    if (v && std::sscanf(v, "%d,%d", &a, &b) == 2) return std::pair<int, int>{a, b};
    return std::pair<int, int>{0, 0};
  }();
  if (!steps.first) return;
  struct Cand {
    uint32_t at;
    bool is_float;
    float start, peak, last;
    uint16_t changes = 0;
    std::vector<float> series;  // every 0.5 s from the fire step's start
    size_t cool_index = 0;      // the series' first value of the cool step
  };
  struct Range {
    uint32_t start;
    std::vector<uint32_t> words;
  };
  static std::vector<Range> snap;
  static std::vector<Cand> cands;
  static std::vector<uint32_t> watch;  // the gauges found, watched after
  static int phase = 0;  // 0 waiting, 1 snapshot taken, 2 the fire step, 3 the cool step, 4 watching
  static std::chrono::steady_clock::time_point fire_at, last_poll, last_sample;
  auto* ks = rex::system::kernel_state();
  const uint8_t* base = ks && ks->memory() ? ks->memory()->virtual_membase() : nullptr;
  if (!base) return;
  const auto word = [&](uint32_t a) {
    const uint8_t* p = base + a;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  const auto as_float = [](uint32_t w, float* f) {
    const uint32_t exp = (w >> 23) & 0xFF;
    std::memcpy(f, &w, 4);
    return (w == 0 || (exp != 0 && exp != 0xFF)) && *f >= 0 && *f <= 10000;
  };
  const auto value = [&](const Cand& c) {
    const uint32_t w = word(c.at);
    if (!c.is_float) return float(w);
    float f;
    std::memcpy(&f, &w, 4);
    return f;
  };
  const auto now = std::chrono::steady_clock::now();
  const float t = std::chrono::duration<float>(now - fire_at).count();
  if (phase == 0 && step == steps.first) {
    std::vector<bool> seen(1u << 27);
    DevScanGuestRanges(base, [&](uint64_t s, uint64_t e) {
      Range r{uint32_t(s), {}};
      r.words.reserve(size_t((e - s) / 4));
      for (uint64_t a = s; a + 4 <= e; a += 4) {
        bool dup = false;
        if (a >= 0xA0000000u) {
          const uint32_t phys = (uint32_t(a) & 0x1FFFFFFF) >> 2;
          dup = seen[phys];
          seen[phys] = true;
        }
        r.words.push_back(dup ? 0xFFFFFFFFu : word(uint32_t(a)));  // a mirror's word: never a candidate
      }
      snap.push_back(std::move(r));
    });
    phase = 1, fire_at = last_sample = std::chrono::steady_clock::now();
    REXLOG_INFO("BF pilot heat scan: step {}: memory kept", step);
    return;
  }
  if (phase == 1 && step == steps.first && t >= 1.5f) {
    for (const Range& r : snap)
      for (size_t i = 0; i < r.words.size(); ++i) {
        const uint32_t was = r.words[i];
        if (was == 0xFFFFFFFFu) continue;
        const uint32_t a = r.start + uint32_t(i * 4), w = word(a);
        if (w == was) continue;
        float f0, f1;
        if (as_float(was, &f0) && as_float(w, &f1) && f1 > f0) cands.push_back({a, true, f0, f1, f1, 1, {f0}, 0});
        else if (w > was && w <= 100000) cands.push_back({a, false, float(was), float(w), float(w), 1, {float(was)}, 0});
      }
    snap.clear();
    snap.shrink_to_fit();
    phase = 2, last_poll = now;
    REXLOG_INFO("BF pilot heat scan: {} rose in the first 1.5 s of firing", cands.size());
    return;
  }
  if (phase == 2 && step != steps.first) {  // the fire step's end: a gauge changes often and ends up, or peaked up
    std::erase_if(cands, [](const Cand& c) { return c.changes < 10 || c.peak <= c.start; });
    for (Cand& c : cands) c.cool_index = c.series.size();
    phase = 3;
    REXLOG_INFO("BF pilot heat scan: {} changed 10 times or more while firing and rose", cands.size());
  }
  if (phase == 3 && step != steps.first && step != steps.second) {  // the cool step's end: the curves
    // A gauge: sane values all along (heap reused for other things reads as garbage floats: run pilot-aa5-wake), up
    // while firing, and while cooling only down, and down in the end.
    std::erase_if(cands, [](const Cand& c) {
      for (float v : c.series)
        if (!(v >= 0 && v <= 10000) || (v != 0 && v < 1e-6f)) return true;
      if (c.cool_index == 0 || c.cool_index >= c.series.size()) return true;
      for (size_t i = c.cool_index + 1; i < c.series.size(); ++i)
        if (c.series[i] > c.series[i - 1]) return true;
      return !(c.series.back() < c.series[c.cool_index]);
    });
    REXLOG_INFO("BF pilot heat scan: {} came down after", cands.size());
    int n = 0;
    for (const Cand& c : cands) {
      if (n++ >= 80) break;
      std::string curve;
      for (float v : c.series) curve += fmt::format(" {:.3g}", v);
      REXLOG_INFO("BF pilot heat: {:08X} {} {} changes, every 0.5 s from firing:{}", c.at, c.is_float ? 'f' : 'w',
                  c.changes, curve);
    }
    // The gauge (run pilot-aa6-wake: a float from 0 that reached 1.0 at overheat): its holder traced (the object and
    // what points to it, for a read without a scan), then watched for the rest of the course.
    for (const Cand& c : cands)
      if (c.is_float && c.peak == 1.0f && c.series.front() == 0.0f && watch.size() < 4) watch.push_back(c.at);
    if (!watch.empty()) TraceHolders(base, watch);
    phase = 4, cands.clear();
    return;
  }
  if (phase == 4) {  // "BF pilot heat watch: step N <addr> <value>" at each change, at most 20 a second
    if (std::chrono::duration<float>(now - last_poll).count() < 0.05f) return;
    last_poll = now;
    static std::vector<float> seen_v;
    seen_v.resize(watch.size(), -1.0f);
    for (size_t i = 0; i < watch.size(); ++i) {
      float f;
      const uint32_t w = word(watch[i]);
      std::memcpy(&f, &w, 4);
      if (f == seen_v[i]) continue;
      seen_v[i] = f;
      REXLOG_INFO("BF pilot heat watch: step {} {:08X} {:.4f}", step, watch[i], f);
    }
    return;
  }
  if ((phase != 2 && phase != 3) || std::chrono::duration<float>(now - last_poll).count() < 0.05f) return;
  last_poll = now;
  const bool sample = std::chrono::duration<float>(now - last_sample).count() >= 0.5f;
  if (sample) last_sample = now;
  for (Cand& c : cands) {
    const float v = value(c);
    if (v != c.last) ++c.changes, c.peak = std::max(c.peak, v);
    c.last = v;
    if (sample && c.series.size() < 200) c.series.push_back(v);
  }
}

// BF_PILOT_TIMER_SCAN=<step>,... (the player's game): where a put-away weapon's timer lives (the held weapon's run at
// its state's +0x130/+0x134; a launcher's, emptied and swapped away, does not). At each listed step's start, every
// place in guest memory (each once, not its mirrors) holding a normal float from 0 to 100000 or a word from 1 to 2^30
// is a candidate. The first poll after drops each that has not moved; every 0.25 s after, one that stops, turns back,
// or moves at under 0.4 or over 2.5 times its average rate (a counter in ticks or a fill in percent steps unevenly)
// is dropped. One that ran for a second is logged when it ends, or at the step's end: "BF pilot timer: step N <addr>
// f|w from <v0> to <v1> at <r>/s for <s> s".
void PilotTimerScan(int step) {
  static const std::vector<int> steps = [] {
    std::vector<int> out;
    for (const char* p = std::getenv("BF_PILOT_TIMER_SCAN"); p && *p;) {
      char* end = nullptr;
      const long n = std::strtol(p, &end, 10);
      if (end == p) break;
      out.push_back(int(n));
      p = *end == ',' ? end + 1 : end;
    }
    return out;
  }();
  if (steps.empty()) return;
  static std::vector<TimerCandidate> cands;
  static int last_step = -1;
  static auto last_at = std::chrono::steady_clock::now();
  auto* ks = rex::system::kernel_state();
  const uint8_t* base = ks && ks->memory() ? ks->memory()->virtual_membase() : nullptr;
  if (!base) return;
  const auto word = [&](uint32_t a) {
    const uint8_t* p = base + a;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  const auto read = [&](uint32_t a, bool is_float) -> float {
    const uint32_t w = word(a);
    if (!is_float) return float(w);
    float f;
    std::memcpy(&f, &w, 4);
    return std::isfinite(f) ? f : -1.0f;
  };
  const auto log = [&](int at_step, const TimerCandidate& c, const char* tail) {
    if (c.ran < 1.0f) return;
    REXLOG_INFO("BF pilot timer: step {} {:08X} {} from {:.3f} to {:.3f} at {:.3f}/s for {:.2f} s{}", at_step, c.at,
                c.is_float ? 'f' : 'w', c.first, c.last, (c.last - c.first) / c.ran, c.ran, tail);
  };
  const auto now = std::chrono::steady_clock::now();
  if (step != last_step) {
    for (const TimerCandidate& c : cands) log(last_step, c, " (running)");
    DeadlineSweep(base, last_step, cands);
    last_step = step;
    cands.clear();
    cands.shrink_to_fit();
    if (std::find(steps.begin(), steps.end(), step) == steps.end()) return;
    std::vector<bool> seen(1u << 27);  // physical words: the views at 0xA/0xC/0xE... mirror the same memory
    DevScanGuestRanges(base, [&](uint64_t s, uint64_t e) {
      for (uint64_t a = s; a + 4 <= e; a += 4) {
        if (a >= 0xA0000000u) {  // only the physical views mirror each other
          const uint32_t phys = (uint32_t(a) & 0x1FFFFFFF) >> 2;
          if (seen[phys]) continue;
          seen[phys] = true;
        }
        const uint32_t w = word(uint32_t(a));
        const uint32_t exp = (w >> 23) & 0xFF;
        float f;
        std::memcpy(&f, &w, 4);
        if (exp != 0 && exp != 0xFF && f > 0 && f <= 100000) cands.push_back({uint32_t(a), true, f, f, -1});
        else if (w >= 1 && w <= (1u << 30)) cands.push_back({uint32_t(a), false, float(w), float(w), -1});
      }
    });
    last_at = std::chrono::steady_clock::now();
    std::string states;
    for (const auto& [obj, count] : PilotMagazines(base)) states += fmt::format(" {:08X}", obj);
    REXLOG_INFO("BF pilot timer scan: step {}: {} candidates (weapon states:{})", step, cands.size(), states);
    return;
  }
  const float dt = std::chrono::duration<float>(now - last_at).count();
  if (cands.empty() || dt < 0.25f) return;
  last_at = now;
  std::erase_if(cands, [&](TimerCandidate& c) {
    const float v = read(c.at, c.is_float);
    if (c.ran < 0) {  // the first poll: a baseline for those that moved
      if (v == c.last || v < 0) return true;
      c.first = c.last = v, c.ran = 0;
      return false;
    }
    const float step_rate = (v - c.last) / dt;
    const float avg = c.ran > 0 ? (c.last - c.first) / c.ran : step_rate;
    const bool steady = v >= 0 && step_rate != 0 && (step_rate > 0) == (avg > 0) &&
                        (c.ran < 0.5f || (std::abs(step_rate) >= 0.4f * std::abs(avg) &&
                                          std::abs(step_rate) <= 2.5f * std::abs(avg)));
    if (steady) {
      c.ran += dt, c.last = v;
      return false;
    }
    log(step, c, "");
    return true;
  });
}

struct Press {
  double at;
  uint32_t buttons;  // XInput button bits, plus 0x10000 left trigger, 0x20000 right trigger, 0x3C0000 left stick
  double hold;
};

struct Button {
  const char* name;
  uint32_t mask;
  uint16_t vk;  // VK_PAD_* (v0.10 made its keystrokes; v0.11's input system makes them from the state)
};

constexpr Button kButtons[] = {
    {"up", 0x0001, 0x5810},   {"down", 0x0002, 0x5811}, {"left", 0x0004, 0x5812},  {"right", 0x0008, 0x5813},
    {"start", 0x0010, 0x5814}, {"back", 0x0020, 0x5815}, {"ls", 0x0040, 0x5816},    {"rs", 0x0080, 0x5817},
    {"lb", 0x0100, 0x5805},   {"rb", 0x0200, 0x5804},   {"a", 0x1000, 0x5800},     {"b", 0x2000, 0x5801},
    {"x", 0x4000, 0x5802},    {"y", 0x8000, 0x5803},    {"lt", 0x10000, 0x5806},   {"rt", 0x20000, 0x5807},
    {"lsr", 0x40000, 0},      {"lsl", 0x80000, 0},      {"lsu", 0x100000, 0},      {"lsd", 0x200000, 0},
};

std::vector<Press> ParseScript(const std::string& s) {
  std::vector<Press> presses;
  size_t pos = 0;
  while (pos < s.size()) {
    const size_t comma = s.find(',', pos);
    const std::string item = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
    const size_t colon = item.find(':');
    if (colon != std::string::npos) {
      std::string name = item.substr(colon + 1);
      double hold = 0.2;
      const size_t slash = name.find('/');
      if (slash != std::string::npos) {
        hold = std::atof(name.substr(slash + 1).c_str());
        name = name.substr(0, slash);
      }
      uint32_t mask = 0;
      for (const Button& b : kButtons) {
        if (name == b.name) mask = b.mask;
      }
      if (mask) {
        presses.push_back({std::atof(item.substr(0, colon).c_str()), mask, hold});
      } else {
        REXLOG_WARN("BF dev pad: unknown button '{}'", name);
      }
    }
    if (comma == std::string::npos) break;
    pos = comma + 1;
  }
  return presses;
}

// SDK v0.11+: an input driver ("devpad") in a module of the program's own (DevPadModule, App::OnRegisterModules); the
// app selects it alone (hid.drivers) when BF_DEV_PAD is set. The input system makes the keystrokes from its state.
class DevPadDriver final : public rex::hid::IInputDriver {
 public:
  DevPadDriver() {
    // BF_DEV_PAD_ALSO=<script> (tests): presses added to a bot pilot's, the menu driver still walking the menus (a
    // BF_DEV_PAD script turns it off: auto_join.cpp): a chord at a time in a hosted match.
    const char* script = std::getenv("BF_DEV_PAD");
    const char* also = std::getenv("BF_DEV_PAD_ALSO");
    presses_ = ParseScript(script && *script ? script : also ? also : "");
    REXLOG_INFO("BF dev pad: {} scripted presses, real pads ignored for this run", presses_.size());
  }

  std::string_view GetName() const override { return "devpad"; }
  rex::Result<void> Initialize(rex::IDriverContext&) override { return {}; }
  void Shutdown() override {}
  uint64_t GetDeviceRevision() const override { return 1; }

  void EnumerateDevices(std::vector<rex::hid::PadDevice>& out) override {
    rex::hid::PadDevice device;
    device.id = kId;
    device.name = "BF dev pad";
    out.push_back(std::move(device));
  }

  rex::Result<rex::hid::PadState> GetDeviceState(rex::hid::PadDeviceID id) override {
    if (id != kId) return std::unexpected(rex::Error(rex::ErrorCategory::kNotFound, "not the dev pad"));
    std::lock_guard<std::mutex> lock(mutex_);
    if (++state_reads_ % 300 == 1) REXLOG_INFO("BF dev pad: state read {}", state_reads_);
    const uint32_t buttons = Update();
    rex::hid::PadState state;
    state.buttons = uint16_t(buttons);
    state.left_trigger = (buttons & 0x10000) ? 255 : 0;
    state.right_trigger = (buttons & 0x20000) ? 255 : 0;
    state.thumb_lx = int16_t((buttons & 0x40000) ? 32767 : (buttons & 0x80000) ? -32768 : 0);
    state.thumb_ly = int16_t((buttons & 0x100000) ? 32767 : (buttons & 0x200000) ? -32768 : 0);
    Pilot(state);
    return state;
  }

  rex::Result<rex::hid::PadCapabilities> GetDeviceCapabilities(rex::hid::PadDeviceID id) override {
    if (id != kId) return std::unexpected(rex::Error(rex::ErrorCategory::kNotFound, "not the dev pad"));
    rex::hid::PadCapabilities caps;
    caps.supported.buttons = 0xF3FF;
    caps.supported.left_trigger = 0xFF;
    caps.supported.right_trigger = 0xFF;
    caps.supported.thumb_lx = caps.supported.thumb_ly = caps.supported.thumb_rx = caps.supported.thumb_ry =
        int16_t(0xFFC0);
    caps.motors.left_motor = caps.motors.right_motor = 0xFFFF;
    return caps;
  }

  rex::Result<void> SetDeviceVibration(rex::hid::PadDeviceID id, const rex::hid::PadVibration&) override {
    if (id != kId) return std::unexpected(rex::Error(rex::ErrorCategory::kNotFound, "not the dev pad"));
    return {};
  }

 private:
  static constexpr rex::hid::PadDeviceID kId{0xBF1943};

  // The script's buttons at this moment.
  // BF_BOT_PILOT=<port> (bots.cpp PilotTick): the test server's plan for this player's soldier, as a controller would
  // give it. The left stick moves, the right stick turns toward the plan's aim in proportion to how far off it is,
  // RT fires, LT aims down the sights, the left stick's click sprints. BF_BOT_PILOT_TURN=<gain>[,<yaw sign>,<pitch
  // sign>] tunes the turn (default 2.5,1,1).
  // Plan v2 (bot_pilot_plan.h). Step 0: the brain's plan, as above. A course's step: its buttons and its right stick
  // as given (raw_look), each action through the game's bindings (kConceptOf).
  using Plan = bf1943::pilot::PilotPlanV2;
  // A course's action (bot_pilot_course.h Button) to the game's input concept (docs/input-concepts.md; the on-foot
  // bindings logged in run pilot-kits1: c12 A, c15 RS, c22 LS, c20 X, c7 RT, c11 LT, c16 B, c17 RB, c18 LB, c19 Y). The
  // pad input pressed is the one the game's bindings give the concept now (native_input.cpp DevConceptInputs): no
  // button of our own.
  static constexpr std::pair<uint16_t, int> kConceptOf[] = {
      {bf1943::pilot::kJump, 12},          {bf1943::pilot::kCrouch, 15},       {bf1943::pilot::kSprint, 22},
      {bf1943::pilot::kReload, 20},        {bf1943::pilot::kFire, 7},          {bf1943::pilot::kAds, 11},
      {bf1943::pilot::kMelee, 16},         {bf1943::pilot::kNextWeapon, 17},   {bf1943::pilot::kPreviousWeapon, 18},
      {bf1943::pilot::kQuickSwitch, 19},   {bf1943::pilot::kView, 21},
      {bf1943::pilot::kThrottle, 0},       {bf1943::pilot::kBrake, 2},
      {bf1943::pilot::kAltFire, 8}};
  // An input manager number (native_input.cpp PadName's) as the pad's own: an XInput button bit or a trigger. The
  // d-pad: 8 is up (the camera's view, concept 21: the user, 5 Dec 2026); 9 to 11 taken as down, left, right in
  // XInput's order (not yet confirmed).
  bool PressInput(rex::hid::PadState& st, uint32_t id) {
    static constexpr std::pair<uint32_t, uint16_t> kBits[] = {{8, 0x0001}, {9, 0x0002}, {10, 0x0004}, {11, 0x0008},
                                                              {2, 0x0010}, {3, 0x0020}, {4, 0x8000}, {5, 0x1000},
                                                              {6, 0x4000}, {7, 0x2000}, {13, 0x0100}, {15, 0x0200},
                                                              {16, 0x0040}, {17, 0x0080}};
    if (id == 12) return st.left_trigger = 255, true;
    if (id == 14) return st.right_trigger = 255, true;
    for (const auto& [n, bit] : kBits)
      if (n == id) return st.buttons |= bit, true;
    return false;
  }
  // Until 0.4.8.8 the graphics panel (f8_panel.cpp) opened at both sticks' clicks pressed together (L3 with R3): an
  // action on each (sprint and crouch by default) pressed at once opened it in run pilot-ads-crouch1 (a sprint step
  // standing a crouched soldier up), and the panel kept the pad from then on. Its chord is Start, Back, LB and RB now;
  // the pilot keeps the stick clicks 100 ms apart still, for a build from before.
  void SpareSticksChord(rex::hid::PadState& st) {
    constexpr auto kApart = std::chrono::milliseconds(100);
    const auto now = std::chrono::steady_clock::now();
    const uint16_t fresh = st.buttons & ~sticks_held_ & 0x00C0;
    if (fresh & 0x0080) {  // R3 waits for an L3 now or just before
      if ((fresh & 0x0040) || now - ls_at_ < kApart) st.buttons &= ~0x0080;
      else rs_at_ = now;
    }
    if (fresh & 0x0040) {  // L3 waits for an R3 just before
      if (now - rs_at_ < kApart) st.buttons &= ~0x0040;
      else ls_at_ = now;
    }
    sticks_held_ = st.buttons & 0x00C0;
  }
  // Presses what the game binds to concept c; false (logged once a concept) when nothing it binds can be pressed.
  bool PressConcept(rex::hid::PadState& st, int c, bool quiet = false) {
    auto* ks = rex::system::kernel_state();
    const uint8_t* base = ks && ks->memory() ? ks->memory()->virtual_membase() : nullptr;
    bool pressed = false;
    std::string ids;
    if (base)
      for (const uint32_t id : DevConceptInputs(base, c)) pressed = PressInput(st, id) || pressed, ids += fmt::format(" {}", id);
    if (!pressed && !quiet && unbound_told_.insert(c).second)
      REXLOG_WARN("BF bot pilot: concept {} has no binding to press (inputs:{})", c, ids.empty() ? " none" : ids);
    return pressed;
  }
  void Pilot(rex::hid::PadState& state) {
    static const int port = [] {
      const char* v = std::getenv("BF_BOT_PILOT");
      return v && *v ? std::atoi(v) : 0;
    }();
    if (!port) return;
    if (!pilot_open_) {
      pilot_open_ = true;
#if defined(_WIN32)
      WSADATA wsa;
      WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
      pilot_sock_ = socket(AF_INET, SOCK_DGRAM, 0);
      sockaddr_in at{};
      at.sin_family = AF_INET, at.sin_port = htons(uint16_t(port)), at.sin_addr.s_addr = htonl(0x7F000001);
      if (bind(pilot_sock_, reinterpret_cast<sockaddr*>(&at), sizeof(at)) != 0)
        REXLOG_WARN("BF bot pilot: port {} could not be bound", port);
#if defined(_WIN32)
      u_long nonblocking = 1;
      ioctlsocket(pilot_sock_, FIONBIO, &nonblocking);
#else
      fcntl(pilot_sock_, F_SETFL, O_NONBLOCK);
#endif
      const char* t = std::getenv("BF_BOT_PILOT_TURN");
      if (t && *t) std::sscanf(t, "%f,%f,%f", &turn_gain_, &yaw_sign_, &pitch_sign_);
      REXLOG_INFO("BF bot pilot: the controller follows the plans on port {} (turn {} {} {})", port, turn_gain_,
                  yaw_sign_, pitch_sign_);
    }
    Plan plan{};
    bool got = false;
    for (int n; (n = int(recv(pilot_sock_, reinterpret_cast<char*>(&plan), int(sizeof(plan)), 0))) > 0;) {
      if (n == int(sizeof(plan)) && plan.version == 2) {
        plan_ = plan, got = true;
      } else if (!bad_plan_logged_) {
        bad_plan_logged_ = true;
        REXLOG_WARN("BF bot pilot: a plan of {} bytes (version {}) dropped: the server's build is another", n,
                    n > 0 ? int(plan.version) : 0);
      }
    }
    if (got) plan_at_ = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - plan_at_ > std::chrono::milliseconds(500)) return;
    if ((plan_.request == 11 || plan_.request == 12) && now >= request_next_) {  // a course's spot is that side's
      request_next_ = now + std::chrono::seconds(10);
      bf1943::GameCommand("selectTeam", std::to_string(plan_.request - 10));
      if (plan_.alive) suicide_at_ = now + std::chrono::seconds(2);  // as the pause's Change Team does
      REXLOG_INFO("BF bot pilot: the test course's spot is team {}'s: playing for it", plan_.request - 10);
    }
    if (suicide_at_ != std::chrono::steady_clock::time_point{} && now >= suicide_at_) {
      suicide_at_ = {};
      bf1943::GameCommand("suicide", "");
    }
    if (!plan_.alive) {
      // Dead: the deploy screen, by its own script and commands (no button: the pad's are the player's to bind): a
      // course's class (plan kit 1 to 3: kit 0 to 2), then doSpawn as its Enter battle sends it. Without a
      // deploy the soldier never came back and the game dropped the idle player ~10 min later (overnight runs of 2 Dec
      // 2026); the server's own spawn of the player froze it (bots.cpp CourseTick).
      // The screen's kit is its own: stepped with its script's onKitLeft (its kit index plus one, round the three;
      // flash_mouse.cpp) until it tells the game the course's class, then deployed.
      if (now >= deploy_next_) {
        deploy_next_ = now + std::chrono::milliseconds(700);
        const int want = plan_.kit ? plan_.kit - 1 : -1, shown = DevDeployScreenKit();
        if (want >= 0 && shown != want) {
          bf1943::FlashCall("method:_root.contentMC.loader1|onKitLeft");
          REXLOG_INFO("BF bot pilot: the deploy screen shows kit {}: one on, for kit {}", shown, want);
        } else if (now >= spawn_next_) {
          spawn_next_ = now + std::chrono::seconds(2);
          bf1943::GameCommand("doSpawn", "");
          REXLOG_INFO("BF bot pilot: deploy (kit {})", shown);
        }
      }
      return;
    }
    if (plan_.request == 1 && now >= request_next_) {  // a course's respawn: the game's own suicide command
      request_next_ = now + std::chrono::seconds(3);
      bf1943::GameCommand("suicide", "");
      REXLOG_INFO("BF bot pilot: a new life asked by the test course");
    }
    const auto stick = [](float v) { return int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); };
    state.thumb_lx = stick(plan_.strafe), state.thumb_ly = stick(plan_.forward);
    state.thumb_rx = stick(plan_.raw_look ? plan_.look_x : plan_.yaw_error * turn_gain_ * yaw_sign_);
    state.thumb_ry = stick(plan_.raw_look ? plan_.look_y : plan_.pitch_error * turn_gain_ * pitch_sign_);
    // aim=mouse (a course step): the look is the mouse's movement, 1.0 = 1000 counts a second (up is the mouse moved
    // forward, its counts down negative), and the right stick stays centred.
    if (plan_.step && (plan_.buttons & bf1943::pilot::kMouseAim)) {
      DevPilotMouse(plan_.look_x * 1000.0, -plan_.look_y * 1000.0);
      state.thumb_rx = state.thumb_ry = 0;
    } else {
      DevPilotMouse(0, 0);
    }
    if (plan_.step) {  // a course's step: its buttons as they are
      if (plan_.step != logged_step_) {  // its start on this side's clock (tools/pilot_weapons.py: draws, reloads)
        logged_step_ = plan_.step;
        REXLOG_INFO("BF pilot step: {} begins", plan_.step);
      }
      LogMagazine();
      {  // the camera (first or third person: the spec's camera test): its place at each move of 0.3 m or more, and the
         // vehicle view's distance from a moving vehicle when the game knows it (none on a fixed gun: run pilot-views1)
        auto* ks = rex::system::kernel_state();
        const uint8_t* base = ks && ks->memory() ? ks->memory()->virtual_membase() : nullptr;
        float cam[3];
        if (DevCameraPosition(base, cam) &&
            (plan_.step != reach_step_ || std::hypot(cam[0] - cam_logged_[0], cam[1] - cam_logged_[1], cam[2] - cam_logged_[2]) > 0.3f)) {
          reach_step_ = plan_.step;
          std::copy(cam, cam + 3, cam_logged_);
          const float reach = VehicleViewReach();
          REXLOG_INFO("BF pilot view: step {} camera at {:.2f} {:.2f} {:.2f}{}", plan_.step, cam[0], cam[1], cam[2],
                      reach >= 0 ? fmt::format(", {:.2f} m from the vehicle", reach) : std::string());
        }
      }
      WatchState();
      Shots();
      {  // the game's bindings, again at each change (a seat has its own: run pilot-aa2-wake's B unbound on the gun)
        auto* ks = rex::system::kernel_state();
        if (const uint8_t* base = ks && ks->memory() ? ks->memory()->virtual_membase() : nullptr) {
          const std::string text = DevBindingsText(base);
          if (!text.empty() && text != bindings_logged_) {
            bindings_logged_ = text;
            REXLOG_INFO("BF bot pilot: the game's bindings:{}", text);
          }
        }
      }
      PilotAmmoScan(plan_.buttons, plan_.step);
      PilotTimerScan(plan_.step);
      PilotHeatScan(plan_.step);
      for (const auto& [bit, c] : kConceptOf) {
        if (!(plan_.buttons & bit)) continue;
        // melee is B, the game's enter and exit too: in a seat B is bound to another concept (on foot 13 is B as well;
        // 21 the vehicle's actions), so the first bound of them.
        if (bit == bf1943::pilot::kMelee) {
          for (const int alt : {16, 13, 21})
            if (PressConcept(state, alt, /*quiet=*/alt != 21)) break;
          continue;
        }
        PressConcept(state, c);
      }
      SpareSticksChord(state);
      return;
    }
    // The brain's plan (step 0): the same actions.
    if (plan_.fire && std::fabs(plan_.yaw_error) < 0.12f) PressConcept(state, 7);
    if (plan_.ads) PressConcept(state, 11);
    if (plan_.sprint && plan_.forward > 0.5f) PressConcept(state, 22);
    if (plan_.b)  // B on foot: the knife; in a seat another concept's (as a course's melee, above)
      for (const int alt : {16, 13, 21})
        if (PressConcept(state, alt, /*quiet=*/alt != 21)) break;
    SpareSticksChord(state);
  }
#if defined(_WIN32)
  SOCKET pilot_sock_ = INVALID_SOCKET;
#else
  int pilot_sock_ = -1;
#endif
  bool pilot_open_ = false;
  Plan plan_{};
  bool bad_plan_logged_ = false;
  std::chrono::steady_clock::time_point request_next_{}, suicide_at_{}, deploy_next_{}, spawn_next_{};
  std::map<uint32_t, uint32_t> magazines_;
  std::string bindings_logged_;
  float cam_logged_[3] = {};  // the camera's place last logged
  uint16_t reach_step_ = 0;
  uint16_t logged_step_ = 0;
  std::set<int> unbound_told_;
  uint16_t sticks_held_ = 0;  // the stick clicks given last poll
  std::chrono::steady_clock::time_point ls_at_{}, rs_at_{};  // their last new presses  // each weapon state's last logged count
  // Each change of the weapon state's count (the hooked objects': PilotMagazines), with the plan's step and the time:
  // a shot a line, a reload's refill.
  void LogMagazine() {
    auto* ks = rex::system::kernel_state();
    const uint8_t* base = ks && ks->memory() ? ks->memory()->virtual_membase() : nullptr;
    if (!base) return;
    for (const auto& [obj, count] : PilotMagazines(base)) {
      const auto it = magazines_.find(obj);
      if (it != magazines_.end() && it->second == count) continue;
      REXLOG_INFO("BF pilot magazine: step {} count {} (state {:08X}{})", plan_.step, count, obj,
                  it == magazines_.end() ? ", new" : "");
      magazines_[obj] = count;
    }
  }
  // BF_PILOT_STATE_WATCH=<bytes>: every 0.25 s, each weapon state's 4-byte fields (its first <bytes>) that changed and
  // read as a float from 0 to 60 (a timer's range), to find where a reload's or a weapon's availability timer lives:
  // "BF pilot state: step N +0xOFF f" (tools/pilot_weapons.py lines them up against the waits).
  void WatchState() {
    static const uint32_t bytes = [] {
      const char* v = std::getenv("BF_PILOT_STATE_WATCH");
      return v ? std::min<uint32_t>(uint32_t(std::strtoul(v, nullptr, 0)) & ~3u, 0x4000) : 0;
    }();
    const auto now = std::chrono::steady_clock::now();
    if (!bytes || now < watch_next_) return;
    watch_next_ = now + std::chrono::milliseconds(250);
    auto* ks = rex::system::kernel_state();
    const uint8_t* base = ks && ks->memory() ? ks->memory()->virtual_membase() : nullptr;
    if (!base) return;
    for (const auto& [obj, count] : PilotMagazines(base)) {
      auto& last = watched_[obj];
      last.resize(bytes / 4);
      std::string out;
      for (uint32_t i = 0; i < bytes / 4; ++i) {
        const uint8_t* p = base + obj + i * 4;
        const uint32_t w = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        if (w == last[i]) continue;
        last[i] = w;
        float f;
        std::memcpy(&f, &w, 4);
        if (std::isfinite(f) && f >= 0.0f && f <= 60.0f && (f == 0.0f || f > 1e-4f))
          out += fmt::format(" +0x{:X} {:.4f}", i * 4, f);
      }
      if (!out.empty()) REXLOG_INFO("BF pilot state: step {} {:08X}{}", plan_.step, obj, out);
    }
  }
  // BF_PILOT_SHOTS=<step>:<s>,...: the game's own screenshot (report.cpp TakeScreenshot: the frame it presents, in the
  // user folder's screenshots) <s> seconds into each course step named, to see what a step did (a charge placed).
  void Shots() {
    static const std::vector<std::pair<int, double>> want = [] {
      std::vector<std::pair<int, double>> out;
      const char* v = std::getenv("BF_PILOT_SHOTS");
      for (const char* p = v; p && *p;) {
        char* end = nullptr;
        const long n = std::strtol(p, &end, 10);
        if (end == p || *end != ':') break;
        const double at = std::strtod(end + 1, &end);
        out.push_back({int(n), at});
        p = *end == ',' ? end + 1 : end;
        if (!*end) break;
      }
      return out;
    }();
    if (want.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (plan_.step != shot_step_) shot_step_ = plan_.step, shot_step_at_ = now, shots_taken_.clear();
    const double t = std::chrono::duration<double>(now - shot_step_at_).count();
    for (size_t i = 0; i < want.size(); ++i)
      if (want[i].first == plan_.step && t >= want[i].second && shots_taken_.insert(i).second) {
        bf1943::report::TakeScreenshot(bf1943::MenuUserDir());
        REXLOG_INFO("BF pilot shot: step {} at {:.1f} s", plan_.step, want[i].second);
      }
  }
  uint16_t shot_step_ = 0;
  std::chrono::steady_clock::time_point shot_step_at_{};
  std::set<size_t> shots_taken_;
  std::map<uint32_t, std::vector<uint32_t>> watched_;
  std::chrono::steady_clock::time_point watch_next_{};
  std::chrono::steady_clock::time_point plan_at_{};
  float turn_gain_ = 2.5f, yaw_sign_ = 1.0f, pitch_sign_ = 1.0f;

  uint32_t Update() {
    const auto now = std::chrono::steady_clock::now();
    if (!started_) {
      started_ = true;
      start_ = now;
    }
    const double t = std::chrono::duration<double>(now - start_).count();
    uint32_t buttons = 0;
    for (const Press& p : presses_) {
      if (t >= p.at && t < p.at + p.hold) buttons |= p.buttons;
    }
    if (buttons != last_) {
      REXLOG_INFO("BF dev pad: {:.1f} s buttons {:05X}", t, buttons);
      last_ = buttons;
    }
    return buttons;
  }

  std::vector<Press> presses_;
  std::mutex mutex_;
  bool started_ = false;
  std::chrono::steady_clock::time_point start_;
  uint32_t last_ = 0;
  uint32_t state_reads_ = 0;
};

std::unique_ptr<rex::IDriver> CreateDevPad() { return std::make_unique<DevPadDriver>(); }

constexpr std::array<rex::DriverRegistration, 1> kDrivers = {
    rex::DriverRegistration{rex::DriverType::kInput, "devpad", {}, &CreateDevPad}};

class DevPadProvider final : public rex::IModule, public rex::IDriverModule {
 public:
  REX_MODULE_SERVES(::rex::IDriverModule)
  std::string_view GetName() const override { return "bf1943-devpad"; }
  rex::Result<void> Connect(rex::IInterfaceFactory&) override { return {}; }
  void Disconnect() override {}
  rex::Result<void> Init() override { return rex::Ok(); }
  void Shutdown() override {}
  rex::IInterface* QueryInterface(std::string_view name, uint32_t version) override {
    return rex::FindModuleInterface<rex::IDriverModule>(*this, name, version);
  }
  std::span<const rex::DriverRegistration> GetDrivers() const override { return kDrivers; }
};

}  // namespace

bool DevPadOn() {
  const char* script = std::getenv("BF_DEV_PAD");
  const char* pilot = std::getenv("BF_BOT_PILOT");
  return (script && *script) || (pilot && *pilot);
}

rex::IModule* DevPadModule() {
  static DevPadProvider provider;
  return DevPadOn() ? &provider : nullptr;
}

}  // namespace bf1943

// The player's game's weapon state (run pilot-ammo-trace1: the magazine's count found by BF_PILOT_AMMO_SCAN lay at +0x114
// of an object whose constructor sub_8246BFF0 stores the vtables 0x82022A70 and, at +144, 0x82022A3C, and whose
// destructor sub_82466B18 puts them back): each made is kept, each destroyed forgotten, so the count is read at once,
// wherever the heap puts it.
namespace {
std::mutex g_weapon_states_mutex;
std::vector<uint32_t> g_weapon_states;
}  // namespace
namespace bf1943 {
std::vector<std::pair<uint32_t, uint32_t>> PilotMagazines(const uint8_t* base) {
  std::lock_guard lock(g_weapon_states_mutex);
  std::vector<std::pair<uint32_t, uint32_t>> out;
  for (const uint32_t obj : g_weapon_states) {
    const uint8_t* p = base + obj + 0x114;
    out.push_back({obj, uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]});
  }
  return out;
}
}  // namespace bf1943
REX_EXTERN(__imp__sub_8246BFF0);
REX_HOOK_RAW(sub_8246BFF0) {
  const uint32_t self = ctx.r3.u32;
  __imp__sub_8246BFF0(ctx, base);
  std::lock_guard lock(g_weapon_states_mutex);
  g_weapon_states.push_back(self);
}
REX_EXTERN(__imp__sub_82466B18);
REX_HOOK_RAW(sub_82466B18) {
  {
    std::lock_guard lock(g_weapon_states_mutex);
    std::erase(g_weapon_states, ctx.r3.u32);
  }
  __imp__sub_82466B18(ctx, base);
}

#endif  // BF_DEV_TOOLS
