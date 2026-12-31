// Present Run in a player's game (xmas_presents_client.h; docs/CHRISTMAS-PRESENTS.md).
//
// The server's state (xmas_presents_shared.h, comms kind 20, ten times a second, from an official Reborn server only)
// is all there is: the match's clock and points, the trees at the flags (who holds each, the home trees, their piles),
// the presents lying, dropped or falling, the carriers (where, how fast, which way they face: carried on here between
// messages), the sleigh's clock on its way, and the events (a delivery with who made it, a steal, coal, the sleigh,
// the double presents, the end).
//
// Each frame (the overlay's draw): the things to the renderer (SetBoss, its tree off: the fir trees with their lights in
// their holders' colours, the piles, the presents, the carried presents on the soldiers drawn nearest the carriers'
// places, the sleigh, the golden present's parachute and beam), the sounds (made here from sines and noise when first
// wanted: no files), and the HUD: the two teams' points where the tickets are, the clock, the feed with who did what,
// markers for the trees (yours green, the other team's red, nobody's grey), carriers within 150 m, dropped presents
// within 100 m and the golden present always, the carrying line with the way to the nearest tree that takes your
// present, the banners, and on a draw the plate and ribbon over the game's end of round screen.
//
// Nothing here runs without the server's messages: old servers never send kind 20, and a game that is not on an
// official server never takes them (comms.cpp).

#include "xmas_presents_client.h"
#include "xmas_presents_shared.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <imgui.h>
#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#include "audio_devices.h"
#include "comms.h"
#include "diagnostics.h"
#include "lang.h"
#include "launcher_kit.h"
#include "xmas_hud.h"
#include "xmas_sfx.h"

#if defined(BF_DEV_TOOLS)
namespace native_x_renderer {
extern std::atomic<bool> g_frame_dump_now;  // device.cpp: NXR_FRAME_DUMP=<dir>,rain,<frames> dumps while it is set
}
#endif

REXCVAR_DECLARE(double, bf_master_volume);   // audio_settings.cpp
REXCVAR_DECLARE(double, bf_effects_volume);  // game_options.cpp

namespace bf1943 {
bool InMatch();                          // auto_join.cpp
bool LauncherShowing();                  // game_menu.cpp
void FlashCall(const std::string& path);  // auto_join.cpp: a call into the game's Flash UI, on its thread
extern std::atomic<float> g_view_fov;    // fov.cpp: the rendered vertical field of view (radians)
}  // namespace bf1943

namespace bf1943::xmas_presents {
namespace hud = bf1943::xmas_hud;
namespace {

using Clock = std::chrono::steady_clock;
double Now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

// ---------------------------------------------------------------------------------------------------------------
// The state as last heard.

struct Client {
  std::mutex mutex;
  State st;
  double heard_at = -1e9;  // when the last message came (Now)
  uint8_t said_phase = 0xFF;
  std::vector<Event> fresh;  // events not yet played (the draw takes them)
  std::set<uint16_t> seen;
  std::deque<uint16_t> seen_order;
} c;

void Forget() {
  c.st = State{};
  c.heard_at = -1e9;
  c.fresh.clear(), c.seen.clear(), c.seen_order.clear();
}

}  // namespace

void ClientPacket(const uint8_t* body, size_t size) {
  State s;
  if (!Decode(body, size, &s)) {
    static std::atomic<int> said{0};
    if (said++ < 3) REXLOG_WARN("BF xmas presents: a state message that does not read ({} bytes): dropped", size);
    return;
  }
  std::lock_guard lock(c.mutex);
  if (s.phase != c.said_phase) {
    REXLOG_INFO("BF xmas presents: the server's Present Run: phase {} ({:.0f} of {:.0f} s; points {} and {}; {} trees, {} "
                "presents; team 1 is {})",
                int(s.phase), s.clock, s.length, s.points[0], s.points[1], s.trees.size(), s.presents.size(),
                (s.flags & 2) ? "Japan" : "the US");
    c.said_phase = s.phase;
  }
  for (const Event& e : s.events) {
    if (c.seen.count(e.id)) continue;
    c.seen.insert(e.id), c.seen_order.push_back(e.id);
    if (c.seen_order.size() > 600) c.seen.erase(c.seen_order.front()), c.seen_order.pop_front();
    // (Events from before we joined are not played: only ones under a second old.)
    if (c.heard_at > -1e8 || e.age < 1.0f) c.fresh.push_back(e);
  }
  c.st = std::move(s);
  c.heard_at = Now();
}

void ClientLeft() {
  std::lock_guard lock(c.mutex);
  if (c.heard_at > -1e8) REXLOG_INFO("BF xmas presents: left the server: Present Run's state dropped");
  Forget();
  c.said_phase = 0xFF;
}

namespace {
float Len3(const float a[3]) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }
float Dist3(const float a[3], const float b[3]) {
  const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
  return Len3(d);
}
// A carrier now: its place carried on by its speed since the message (at most half a second), the way it faces.
void CarrierNow(const Carrier& k, float dt, float p[3], float f[3]) {
  p[0] = k.pos[0] + k.vel[0] * dt, p[1] = k.pos[1], p[2] = k.pos[2] + k.vel[1] * dt;
  f[0] = -std::sin(k.yaw), f[1] = 0.0f, f[2] = std::cos(k.yaw);  // (the game's yaw: forward (-sin, 0, cos))
}
// The golden present under its parachute now (falling), or where it lies.
void PresentNow(const Present& q, float dt, float p[3]) {
  std::copy(q.pos, q.pos + 3, p);
  if (q.state == kFalling) p[1] = GoldenHeight(q, q.age + dt);
}
}  // namespace

bool DevCamera(float from[3], float to[3]) {
#if defined(BF_DEV_TOOLS)
  static const int on = [] {
    const char* v = std::getenv("BF_DEV_PRESENTS_CAM");
    return v && (*v == '1' || *v == '2') ? *v - '0' : 0;
  }();
  if (!on) return false;
  State s;
  double age;
  {
    std::lock_guard lock(c.mutex);
    age = Now() - c.heard_at;
    if (age > 5.0 || c.st.phase == kOff) return false;
    s = c.st;
  }
  const float dt = float(std::clamp(age, 0.0, 0.5));
  if (on == 2) {
    // The ground tour (polish pass, 14 Dec 2026, with BF_DEV_PRESENTS_ALLSITES and _PILE on the server): every tree from
    // two sides, then every lying present from two sides, low (a present's from 3 m at 0.9 m over it, a tree's from 6 m
    // at 1.2 m), 2 s each, from 10 s into the match (the server's ground found by then); round again at its end. With
    // NXR_FRAME_DUMP=<dir>,rain,<frames>,<step>,<every>: frames from 1.5 to 1.8 s into each view.
    static double start = 0;
    if (s.clock < 10.0f) return false;
    if (start == 0) start = Now();
    std::vector<const Present*> lying;
    for (const Present& q : s.presents)
      if (q.state == kLying && !q.golden) lying.push_back(&q);
    const int steps = int(s.trees.size() + lying.size()) * 2;
    if (steps == 0) return false;
    const double in = Now() - start;
    const int k = int(in / 2.0) % steps;
    const int item = k / 2, side = k % 2;
    const float* at;
    float dist, up, look;
    std::string what;
    if (item < int(s.trees.size())) {
      at = s.trees[size_t(item)].pos, dist = 6.0f, up = 1.2f, look = 0.6f;
      what = fmt::format("tree {} (pile {})", item, s.trees[size_t(item)].pile);
    } else {
      const Present& q = *lying[size_t(item) - s.trees.size()];
      at = q.pos, dist = 3.0f, up = 0.9f, look = 0.3f;
      what = fmt::format("present {}", q.id);
    }
    const float a = 0.6f + 1.7f * float(item) + (side ? 3.1415927f : 0.0f);
    to[0] = at[0], to[1] = at[1] + look, to[2] = at[2];
    from[0] = at[0] + std::cos(a) * dist, from[1] = at[1] + up, from[2] = at[2] + std::sin(a) * dist;
    static int said = -1;
    if (said != k) {
      said = k;
      REXLOG_INFO("BF xmas presents: the ground tour's view {} of {}: {} at {:.1f} {:.2f} {:.1f}, side {}", k, steps, what,
                  at[0], at[1], at[2], side);
    }
    const double into = std::fmod(in, 2.0);
    native_x_renderer::g_frame_dump_now.store(in < 2.0 * steps && into >= 1.5 && into < 1.8);
    return true;
  }
  // Views, 6 s each, at a standing soldier's eyes (1.7 m) where they can: behind and beside a carrier; a tree and its
  // pile; a present lying on the ground; the golden present (falling or lying) or the sleigh while they are out.
  const double slot = Now() / 6.0;
  int v = int(std::fmod(slot, 3.0));
  const Present* golden = nullptr;
  for (const Present& q : s.presents)
    if (q.golden) golden = &q;
  if (s.sleigh.state == kSleighFlying || s.sleigh.state == kSleighComing) v = 10;
  else if (golden && std::fmod(slot, 2.0) < 1.0) v = 11;
  if (v == 0 && s.carriers.empty()) v = 1;
  if (v == 1 && s.trees.empty()) v = 2;
  float p[3], f[3];
  switch (v) {
    case 0: {
      const Carrier& k = s.carriers[size_t(slot / 3.0) % s.carriers.size()];
      CarrierNow(k, dt, p, f);
      // Behind him and a little to the side, 5 m off: his back (the present on it) in the middle of the view.
      to[0] = p[0], to[1] = p[1] + 1.3f, to[2] = p[2];
      from[0] = p[0] - f[0] * 4.2f + f[2] * 2.4f, from[1] = p[1] + 1.8f, from[2] = p[2] - f[2] * 4.2f - f[0] * 2.4f;
      break;
    }
    case 1: {
      // The trees in turn, the one with the biggest pile more often.
      size_t i = size_t(slot / 3.0) % s.trees.size();
      if (std::fmod(slot, 6.0) < 3.0)
        for (size_t j = 0; j < s.trees.size(); ++j)
          if (s.trees[j].pile > s.trees[i].pile) i = j;
      const Tree& t = s.trees[i];
      to[0] = t.pos[0], to[1] = t.pos[1] + 3.0f, to[2] = t.pos[2];
      from[0] = t.pos[0] + 9.0f, from[1] = t.pos[1] + 1.7f, from[2] = t.pos[2] + 6.0f;
      break;
    }
    case 2: {
      const Present* q = nullptr;
      for (const Present& x : s.presents)
        if (x.state == kDropped) q = &x;
      if (!q)
        for (const Present& x : s.presents)
          if (x.state == kLying && !q) q = &x;
      if (!q) return false;
      to[0] = q->pos[0], to[1] = q->pos[1] + 0.3f, to[2] = q->pos[2];
      from[0] = q->pos[0] + 3.2f, from[1] = q->pos[1] + 1.7f, from[2] = q->pos[2] + 2.4f;
      break;
    }
    case 10: {
      SleighAt(s.sleigh, s.sleigh.state == kSleighFlying ? s.sleigh.t + dt : 0.0f, p, f);
      to[0] = p[0] + f[0] * 13.0f, to[1] = p[1], to[2] = p[2] + f[2] * 13.0f;
      from[0] = p[0] + f[2] * 40.0f + f[0] * 8.0f, from[1] = p[1] + 5.0f, from[2] = p[2] - f[0] * 40.0f + f[2] * 8.0f;
      break;
    }
    default: {  // the golden present
      PresentNow(*golden, dt, p);
      to[0] = p[0], to[1] = p[1] + 0.5f, to[2] = p[2];
      const float off = golden->state == kFalling ? 22.0f : 5.0f;
      from[0] = p[0] + off, from[1] = (golden->state == kFalling ? p[1] - 4.0f : p[1] + 1.7f), from[2] = p[2] + off * 0.6f;
      break;
    }
  }
  static int said = -1;
  if (said != v) {
    said = v;
    REXLOG_INFO("BF xmas presents: the test camera's view {}", v);
  }
  // BF_DEV_PRESENTS_BURST=1 with NXR_FRAME_DUMP=<dir>,rain,<frames>: frames in a row from 1.5 s into the first view of a
  // carrier, of a tree, of a present and of the sleigh (0.6 s each, the dump's own count the cap), for checks frame by
  // frame.
  static const bool burst = [] {
    const char* e = std::getenv("BF_DEV_PRESENTS_BURST");
    return e && *e == '1';
  }();
  if (burst) {
    static int done = 0;  // bit per view
    static int open = -1;
    static double began = 0;
    const double in = std::fmod(slot, 1.0) * 6.0;
    const int bit = v == 10 ? 3 : v;  // (the sleigh's view too: Krampus's horns and coal, the reindeer's antlers)
    const bool want = (v <= 2 || v == 10) && !(done & (1 << bit)) && in >= 1.5 && in < 2.1;
    if (want && open != v) {
      open = v, began = Now();
      REXLOG_INFO("BF xmas presents: frame burst of view {}", v);
    }
    if (open >= 0 && (!want || Now() - began > 0.6)) done |= 1 << (open == 10 ? 3 : open), open = -1;
    native_x_renderer::g_frame_dump_now.store(open >= 0);
  }
  return true;
#else
  (void)from, (void)to;
  return false;
#endif
}

namespace {

// ---------------------------------------------------------------------------------------------------------------
// The sounds: recordings (bf/data/christmas/sounds, xmas_sfx.h), each made here (sines and noise) when its file is
// missing; mixed on the Game sound device.

constexpr int kRate = 48000;

struct Sound {
  std::vector<float> pcm;  // mono
};
enum SoundId {
  kSndRustle, kSndChime, kSndGolden, kSndPluck, kSndPuff, kSndLaugh, kSndJingle, kSndHoHo, kSndTick, kSndFanfare, kSndBell,
  kSndCount
};

float Noise(std::mt19937& r) { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(r); }

struct Reso {  // a two-pole resonator (a formant, a band)
  float a1 = 0, a2 = 0, g = 1, y1 = 0, y2 = 0;
  void Set(float f, float bw) {
    const float r = std::exp(-kPi * bw / kRate);
    a1 = 2.0f * r * std::cos(2.0f * kPi * f / kRate), a2 = -r * r, g = 1.0f - r;
  }
  float operator()(float x) {
    const float y = g * x + a1 * y1 + a2 * y2;
    y2 = y1, y1 = y;
    return y;
  }
};
struct LowPass {
  float y = 0;
  float operator()(float x, float cutoff) {
    const float a = 1.0f - std::exp(-2.0f * kPi * cutoff / kRate);
    return y += a * (x - y);
  }
};
void Normalise(std::vector<float>& v, float peak) {
  float m = 1e-6f;
  for (float x : v) m = std::max(m, std::fabs(x));
  for (float& x : v) x *= peak / m;
}

// "HO HO HO!": a jolly deep voice (a pulse train at 105 Hz through the "o" vowel's formants), each syllable begun with
// an "h" of breath, the last held and rising.
Sound MakeHoHo() {
  Sound s;
  std::mt19937 r(7);
  const float syl[3][3] = {{0.00f, 0.36f, 112.0f}, {0.48f, 0.36f, 104.0f}, {0.96f, 0.85f, 98.0f}};
  const size_t n = size_t(2.3f * kRate);
  s.pcm.assign(n, 0.0f);
  for (int k = 0; k < 3; ++k) {
    const auto& y = syl[k];
    Reso f1, f2, f3;
    f1.Set(470.0f, 100.0f), f2.Set(830.0f, 130.0f), f3.Set(2600.0f, 300.0f);
    float ph = 0;
    const size_t from = size_t(y[0] * kRate), len = size_t(y[1] * kRate);
    for (size_t i = 0; i < len && from + i < n; ++i) {
      const float t = float(i) / kRate, u = t / y[1];
      const float glide = k == 2 ? (1.0f + 0.12f * std::sin(kPi * u)) : (1.0f - 0.1f * u);
      const float f0 = y[2] * glide * (1.0f + 0.012f * std::sin(2 * kPi * 5.5f * t));
      ph += f0 / kRate;
      float pulse = 0.0f;
      if (ph >= 1.0f) ph -= 1.0f, pulse = 1.0f;
      const float h = t < 0.06f ? Noise(r) * (1.0f - t / 0.06f) * 0.4f : 0.0f;
      const float env = std::min(1.0f, t / 0.04f) * std::pow(std::max(0.0f, 1.0f - u), 0.5f);
      const float x = pulse * 6.0f + h;
      s.pcm[from + i] += (f1(x) * 1.6f + f2(x) * 1.0f + f3(x) * 0.3f) * env;
    }
  }
  for (float& x : s.pcm) x = std::tanh(x * 2.0f);
  Normalise(s.pcm, 0.9f);
  return s;
}

// Sleigh bells: a second of shaken jingles (inharmonic partials, each strike's pitch a little apart).
Sound MakeJingle() {
  Sound s;
  const size_t n = size_t(1.1f * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(41);
  const float parts[4] = {1.0f, 2.32f, 4.25f, 6.63f};
  for (int k = 0; k < 9; ++k) {
    const float at = 0.115f * float(k) + 0.02f * Noise(r);
    const float base = 2300.0f * (1.0f + 0.06f * Noise(r));
    const size_t from = size_t(std::max(0.0f, at) * kRate);
    for (size_t i = from; i < n; ++i) {
      const float t = float(i - from) / kRate;
      float v = 0;
      for (int p = 0; p < 4; ++p) v += std::sin(2 * kPi * base * parts[p] * t) * std::exp(-t * (16.0f + 9.0f * p)) / float(p + 1);
      s.pcm[i] += v * ((k & 1) ? 0.75f : 1.0f);
    }
  }
  for (size_t i = 0; i < n; ++i) s.pcm[i] += Noise(r) * 0.04f * (0.5f + 0.5f * std::sin(2 * kPi * 8.7f * float(i) / kRate));
  Normalise(s.pcm, 0.7f);
  return s;
}

// Three bright notes up (a delivery; lower, the golden present).
Sound MakeChime(float root) {
  Sound s;
  const size_t n = size_t(0.9f * kRate);
  s.pcm.assign(n, 0.0f);
  const float notes[3] = {root, root * 1.26f, root * 1.5f};
  for (int k = 0; k < 3; ++k) {
    const size_t from = size_t(0.05f * float(k) * kRate);
    for (size_t i = from; i < n; ++i) {
      const float t = float(i - from) / kRate;
      s.pcm[i] += (std::sin(2 * kPi * notes[k] * t) + 0.3f * std::sin(2 * kPi * notes[k] * 2.76f * t)) * std::exp(-t * 6.0f) * 0.4f;
    }
  }
  Normalise(s.pcm, 0.6f);
  return s;
}

// A church bell's strike (a banner: the sleigh coming, the double presents).
Sound MakeBell() {
  Sound s;
  const size_t n = size_t(3.0f * kRate);
  s.pcm.assign(n, 0.0f);
  const float base = 392.0f;
  const float parts[6][3] = {{0.5f, 1.0f, 1.2f}, {1.0f, 0.8f, 2.0f}, {1.19f, 0.6f, 2.6f},
                             {1.5f, 0.5f, 3.0f}, {2.0f, 0.4f, 3.6f}, {2.74f, 0.25f, 5.0f}};
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    float v = 0;
    for (const auto& p : parts) v += std::sin(2 * kPi * base * p[0] * t) * p[1] * std::exp(-t * p[2]);
    s.pcm[i] = v * std::min(1.0f, t / 0.004f);
  }
  Normalise(s.pcm, 0.6f);
  return s;
}

Sound MakeTick() {
  Sound s;
  const size_t n = size_t(0.12f * kRate);
  s.pcm.resize(n);
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    s.pcm[i] = (std::sin(2 * kPi * 1760.0f * t) + 0.5f * std::sin(2 * kPi * 3520.0f * t)) * std::exp(-t * 50.0f);
  }
  Normalise(s.pcm, 0.45f);
  return s;
}

// The end: a short brass call (saw waves through a soft low pass), its last chord held.
Sound MakeFanfare() {
  Sound s;
  const float notes[5][3] = {{0.0f, 0.16f, 392.0f}, {0.18f, 0.16f, 392.0f}, {0.36f, 0.16f, 392.0f}, {0.54f, 0.5f, 523.3f},
                             {1.06f, 1.5f, 659.3f}};
  const size_t n = size_t(2.8f * kRate);
  s.pcm.assign(n, 0.0f);
  for (const auto& nt : notes) {
    const size_t from = size_t(nt[0] * kRate), len = size_t(nt[1] * kRate);
    LowPass lp;
    float ph[3] = {};
    const float chord[3] = {1.0f, nt[0] > 1.0f ? 0.7491f : 1.0f, nt[0] > 1.0f ? 0.5946f : 1.0f};  // (the last: a major chord)
    for (size_t i = 0; i < len + size_t(0.25f * kRate) && from + i < n; ++i) {
      const float t = float(i) / kRate;
      const float env = std::min(1.0f, t / 0.03f) * (t < nt[1] ? 1.0f : std::exp(-(t - nt[1]) * 14.0f));
      float v = 0;
      for (int k = 0; k < (nt[0] > 1.0f ? 3 : 1); ++k) {
        ph[k] += nt[2] * chord[k] * (1.0f + 0.004f * std::sin(2 * kPi * 5.0f * t)) / kRate;
        ph[k] -= std::floor(ph[k]);
        v += 2.0f * ph[k] - 1.0f;
      }
      s.pcm[from + i] += lp(v, 1800.0f + 1200.0f * std::min(1.0f, t * 6.0f)) * env;
    }
  }
  Normalise(s.pcm, 0.75f);
  return s;
}

// A present picked up: wrapping paper's rustle (bands of noise in short crinkles) and a little bell.
Sound MakeRustle() {
  Sound s;
  const size_t n = size_t(0.55f * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(51);
  Reso band;
  band.Set(3800.0f, 2600.0f);
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    const float crinkle = 0.55f + 0.45f * std::sin(2 * kPi * 23.0f * t + 3.0f * std::sin(2 * kPi * 7.0f * t));
    s.pcm[i] = band(Noise(r)) * crinkle * std::exp(-t * 5.5f) * 3.0f;
    const float bt = t - 0.12f;
    if (bt > 0) s.pcm[i] += (std::sin(2 * kPi * 2637.0f * bt) + 0.4f * std::sin(2 * kPi * 2637.0f * 2.76f * bt)) * std::exp(-bt * 9.0f) * 0.25f;
  }
  Normalise(s.pcm, 0.65f);
  return s;
}

// A steal or an intercept: a plucked string falling a fifth (a Karplus-Strong string, twice).
Sound MakePluck() {
  Sound s;
  const size_t n = size_t(0.8f * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(61);
  const float notes[2][2] = {{0.0f, 659.3f}, {0.13f, 440.0f}};
  for (const auto& nt : notes) {
    const size_t period = size_t(kRate / nt[1]);
    std::vector<float> line(period);
    for (float& x : line) x = Noise(r);
    const size_t from = size_t(nt[0] * kRate);
    size_t k = 0;
    for (size_t i = from; i < n; ++i, ++k) {
      const size_t a = k % period, b = (k + 1) % period;
      const float y = 0.5f * (line[a] + line[b]) * 0.996f;
      line[a] = y;
      s.pcm[i] += y;
    }
  }
  Normalise(s.pcm, 0.6f);
  return s;
}

// Krampus's coal: a sooty puff (low noise, a thump).
Sound MakePuff() {
  Sound s;
  const size_t n = size_t(0.7f * kRate);
  s.pcm.resize(n);
  std::mt19937 r(71);
  LowPass lp;
  float ph = 0;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    ph += (70.0f + 60.0f * std::exp(-t * 20.0f)) / kRate;
    s.pcm[i] = lp(Noise(r), 900.0f) * std::exp(-t * 6.0f) * 2.5f + std::sin(2 * kPi * ph) * std::exp(-t * 12.0f);
  }
  Normalise(s.pcm, 0.8f);
  return s;
}

// Krampus laughing: a low growling "heh heh heh" (a rough pulse train at 82 Hz through an "e" vowel's formants).
Sound MakeLaugh() {
  Sound s;
  std::mt19937 r(81);
  const size_t n = size_t(1.4f * kRate);
  s.pcm.assign(n, 0.0f);
  for (int k = 0; k < 4; ++k) {
    Reso f1, f2, f3;
    f1.Set(560.0f, 120.0f), f2.Set(1700.0f, 180.0f), f3.Set(2500.0f, 260.0f);
    const float at = 0.26f * float(k), len = k == 3 ? 0.42f : 0.2f;
    float ph = 0;
    const size_t from = size_t(at * kRate), cnt = size_t(len * kRate);
    for (size_t i = 0; i < cnt && from + i < n; ++i) {
      const float t = float(i) / kRate, u = t / len;
      const float f0 = (88.0f - 6.0f * float(k)) * (1.0f - 0.15f * u) * (1.0f + 0.03f * Noise(r));
      ph += f0 / kRate;
      float pulse = 0.0f;
      if (ph >= 1.0f) ph -= 1.0f, pulse = 1.0f;
      const float h = t < 0.05f ? Noise(r) * (1.0f - t / 0.05f) * 0.5f : 0.0f;
      const float env = std::min(1.0f, t / 0.02f) * std::pow(std::max(0.0f, 1.0f - u), 0.6f);
      const float x = pulse * 6.0f + h + Noise(r) * 0.15f;
      s.pcm[from + i] += (f1(x) * 1.5f + f2(x) * 0.8f + f3(x) * 0.3f) * env;
    }
  }
  for (float& x : s.pcm) x = std::tanh(x * 2.5f);
  Normalise(s.pcm, 0.85f);
  return s;
}

struct Voice {
  std::shared_ptr<const Sound> sound;
  size_t at = 0;
  float gain_l = 1, gain_r = 1;
};

struct Mixer {
  std::mutex mutex;
  std::array<std::shared_ptr<const Sound>, kSndCount> sounds;
  std::vector<Voice> voices;
  SDL_AudioStream* stream = nullptr;
  bool no_device = false;
  float volume = 1.0f;
  double last_sound = -1e9;
} g_mix;

void SDLCALL Mix(void*, SDL_AudioStream* stream, int additional, int) {
  float buffer[1024 * 2];
  while (additional > 0) {
    const int frames = std::min(1024, additional / 8);
    if (frames <= 0) break;
    std::fill(buffer, buffer + frames * 2, 0.0f);
    {
      std::lock_guard lock(g_mix.mutex);
      for (Voice& v : g_mix.voices) {
        const std::vector<float>& p = v.sound->pcm;
        for (int i = 0; i < frames && v.at < p.size(); ++i, ++v.at) {
          buffer[i * 2] += p[v.at] * v.gain_l;
          buffer[i * 2 + 1] += p[v.at] * v.gain_r;
        }
      }
      g_mix.voices.erase(std::remove_if(g_mix.voices.begin(), g_mix.voices.end(),
                                        [](const Voice& v) { return v.at >= v.sound->pcm.size(); }),
                         g_mix.voices.end());
      for (int i = 0; i < frames * 2; ++i) buffer[i] = std::tanh(buffer[i] * g_mix.volume);
    }
    SDL_PutAudioStreamData(stream, buffer, frames * 8);
    additional -= frames * 8;
  }
}

// The recordings (xmas_sfx.h, 13 Dec 2026: real CC0 sound effects in place of the made ones), each at its made sound's
// peak so the mix stays where it was; the made sound when the file is missing.
struct Recording {
  const char* name;
  float peak;
};
constexpr Recording kRecorded[kSndCount] = {
    {"rustle", 0.65f},  {"chime", 0.6f}, {"chime_golden", 0.6f}, {"pluck", 0.6f},   {"puff", 0.8f},   {"krampus_laugh", 0.85f},
    {"sleigh_bells", 0.7f}, {"ho_ho_ho", 0.9f}, {"tick", 0.45f},     {"fanfare", 0.75f}, {"bell", 0.6f}};

Sound MakeSound(int id) {
  Sound s;
  if (xmas_sfx::Load(kRecorded[id].name, kRecorded[id].peak, s.pcm)) return s;
  switch (id) {
    case kSndRustle: s = MakeRustle(); break;
    case kSndChime: s = MakeChime(1318.5f); break;
    case kSndGolden: s = MakeChime(880.0f); break;
    case kSndPluck: s = MakePluck(); break;
    case kSndPuff: s = MakePuff(); break;
    case kSndLaugh: s = MakeLaugh(); break;
    case kSndJingle: s = MakeJingle(); break;
    case kSndHoHo: s = MakeHoHo(); break;
    case kSndTick: s = MakeTick(); break;
    case kSndFanfare: s = MakeFanfare(); break;
    case kSndBell: s = MakeBell(); break;
    default: break;
  }
  return s;
}

// (The lock held.) Read now if the preload has not got to it yet.
std::shared_ptr<const Sound> Made(int id) {
  if (!g_mix.sounds[id]) g_mix.sounds[id] = std::make_shared<const Sound>(MakeSound(id));
  return g_mix.sounds[id];
}

// Every sound read on a thread of its own when the mode is first seen, so no file is decoded under the mix's lock.
void Preload() {
  static std::once_flag once;
  std::call_once(once, [] {
    std::thread([] {
      SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);  // ours: a match is played meanwhile
      for (int id = 0; id < kSndCount; ++id) {
        auto sound = std::make_shared<const Sound>(MakeSound(id));
        std::lock_guard lock(g_mix.mutex);
        if (!g_mix.sounds[id]) g_mix.sounds[id] = std::move(sound);
      }
    }).detach();
  });
}

// A sound from a place in the world (null: from everywhere at once: the announcer's cues), quieter further from the
// camera and not heard past `reach` (xmas_sfx::Falloff), to the left or right as it is from the camera.
void Play(int id, const float* at, float gain, float reach = 420.0f) {
  const float vol = float(std::clamp(REXCVAR_GET(bf_master_volume), 0.0, 100.0) / 100.0 *
                          std::clamp(REXCVAR_GET(bf_effects_volume), 0.0, 100.0) / 100.0);
  if (vol <= 0.0f || gain <= 0.0f) return;
  float l = gain, r = gain;
  float cam[3], right[3], back[3];
  if (at && comms::Camera(cam, right, back)) {
    const float d[3] = {at[0] - cam[0], at[1] - cam[1], at[2] - cam[2]};
    const float dist = Len3(d);
    const float fall = xmas_sfx::Falloff(dist, reach);
    if (xmas_sfx::LogSounds()) REXLOG_INFO("BF xmas presents: sound {} {:.0f} m off (reach {:.0f}): {:.3f}", id, dist, reach, fall);
    if (fall <= 0.0f) return;
    const float pan = dist > 1.0f ? std::clamp((d[0] * right[0] + d[1] * right[1] + d[2] * right[2]) / dist, -1.0f, 1.0f) : 0.0f;
    l = gain * fall * std::sqrt(0.5f * (1.0f - pan * 0.7f));
    r = gain * fall * std::sqrt(0.5f * (1.0f + pan * 0.7f));
  } else {
    l = r = gain * 0.7071f;
  }
  std::unique_lock lock(g_mix.mutex);
  g_mix.volume = vol;
  g_mix.last_sound = Now();
  auto sound = Made(id);
  if (!g_mix.stream && !g_mix.no_device) {
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kRate};
    lock.unlock();  // (its callback takes the lock)
    SDL_AudioStream* stream = audio_devices::OpenStream(audio_devices::Role::kGame, spec, Mix, nullptr,
                                                        "Present Run's sounds");
    lock.lock();
    if (!stream) {
      g_mix.no_device = true;
      REXLOG_WARN("BF xmas presents: no sound device for its sounds ({}): silent", SDL_GetError());
      return;
    }
    if (g_mix.stream) {
      lock.unlock();
      audio_devices::CloseStream(stream);
      lock.lock();
    } else {
      g_mix.stream = stream;
    }
  }
  if (g_mix.voices.size() < 24) g_mix.voices.push_back({sound, 0, l, r});
}

void SoundIdle(bool mode_on) {
  SDL_AudioStream* close = nullptr;
  {
    std::lock_guard lock(g_mix.mutex);
    if (g_mix.stream && !mode_on && g_mix.voices.empty() && Now() - g_mix.last_sound > 15.0)
      close = g_mix.stream, g_mix.stream = nullptr;
  }
  if (close) audio_devices::CloseStream(close);
}

// ---------------------------------------------------------------------------------------------------------------
// The scene and the HUD.

float Smooth(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// The camera, to put world points on the screen (the rendered view: comms.cpp's camera, fov.cpp's field of view).
struct View {
  float pos[3] = {}, r[3] = {}, u[3] = {}, f[3] = {};
  float t = 0.7f;  // tan(vertical fov / 2)
  float w = 1, h = 1;
  bool ok = false;
  bool Project(const float p[3], ImVec2& out, float* depth = nullptr) const {
    const float d[3] = {p[0] - pos[0], p[1] - pos[1], p[2] - pos[2]};
    const float z = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
    if (depth) *depth = z;
    if (!ok || z < 0.5f) return false;
    const float k = (h * 0.5f) / t;
    out = ImVec2(w * 0.5f + (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / z * k,
                 h * 0.5f - (d[0] * u[0] + d[1] * u[1] + d[2] * u[2]) / z * k);
    return true;
  }
};

struct Banner {
  std::string title, line;
  ImU32 colour = IM_COL32(240, 238, 228, 255);
  double from = -1e9, until = -1e9;
};

constexpr ImU32 kCream = IM_COL32(240, 238, 228, 255);
constexpr ImU32 kGoldCol = IM_COL32(255, 214, 90, 255);

// The mode's HUD is up (the game's ticket bars and world_sync.cpp's match clock not drawn: HudOwned).
std::atomic<bool> g_hud_owned{false};

class Overlay final : public rex::ui::ImGuiDialog {
 public:
  explicit Overlay(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    const double now = Now();
    State s;
    std::vector<Event> events;
    double age = 0.0;
    {
      std::lock_guard lock(c.mutex);
      age = now - c.heard_at;
      if (age > 5.0 && c.heard_at > -1e8) {
        REXLOG_INFO("BF xmas presents: no state for 5 s: Present Run's look gone");
        Forget();
      }
      s = c.st;
      events.swap(c.fresh);
    }
    // The game has no draw: its end of round screen names a winner. After a drawn match, a plate and ribbon say so.
    if (s.phase == kOver && s.result == kResultDraw && age < 5.0) draw_at_ = now;
    if (now - draw_at_ < 40.0 && InMatch() && std::strcmp(diagnostics::SceneName(), "end of round") == 0) DrawRibbon(io);
    const bool live = age < 5.0 && s.phase != kOff;
    if (live) Preload();
    SoundIdle(live);
    if (!live) g_hud_owned = false, bars_emptied_ = 0;
    // D613 (TekRantGaming, 14 Dec 2026: Iwo Jima's weather like Wake Island's, "something similar ... But enough so
    // that it's unique in itself"): a Present Run round has its own sunny look with light snow (christmas.cpp).
    native_x_renderer::SetPresentRound(live);
    if (!live) {
      if (drawn_) native_x_renderer::SetBoss(native_x_renderer::BossScene{}), drawn_ = false;
      if (snowed_) native_x_renderer::SetEventSnow(0.0f, 0.0f), snowed_ = false;
      return;
    }
    const float dt = float(std::clamp(age, 0.0, 0.5));  // (the time since the message: its clocks run on)
    const float clock = s.clock + (s.phase == kMatch ? dt : 0.0f);
    const int team = comms::Team();
    own_ = team == 2 ? 2 : 1;
    team1_japan_ = (s.flags & 2) != 0;
    flags_ = s.flags;
    View v;
    {
      float back[3];
      v.ok = comms::Camera(v.pos, v.r, back);
      if (v.ok) {
        for (int i = 0; i < 3; ++i) v.f[i] = -back[i];
        v.u[0] = v.f[1] * v.r[2] - v.f[2] * v.r[1], v.u[1] = v.f[2] * v.r[0] - v.f[0] * v.r[2], v.u[2] = v.f[0] * v.r[1] - v.f[1] * v.r[0];
        if (v.u[1] < 0) for (float& x : v.u) x = -x;
        const float fov = g_view_fov.load(std::memory_order_relaxed);
        v.t = std::tan((fov > 0.1f && fov < 3.0f ? fov : 1.2f) * 0.5f);
        v.w = io.DisplaySize.x, v.h = io.DisplaySize.y;
      }
    }
    // Me among the carriers (my name), for the carrying line and to leave my own back undrawn in first person.
    mine_carrier_ = -1;
    for (size_t i = 0; i < s.carriers.size(); ++i)
      if (comms::IsMe(s.carriers[i].name)) mine_carrier_ = int(i);

    Effects(s, events, now, clock);
    Scene(s, dt, now, v);
    // (Until D613 its own snow here, on the host's weather: SetEventSnow, heavier in the final two minutes. Its own
    // sunny day with light snow is drawn now, SetPresentRound above.)
    Bells(now, v);

    // The mode's points take the game's ticket bars' place (13 Dec 2026, xmas_hud.h): its bars (clips of its Flash HUD
    // movie, _root.fCap.home and .away) emptied each time the player enters the playing scene (the movie has them again
    // after every deploy screen), a second time a moment later in case the movie was not there yet; the match clock of
    // world_sync.cpp not drawn (HudOwned): ours is in its place.
    const bool playing = InMatch() && !LauncherShowing() && std::strcmp(diagnostics::SceneName(), "playing") == 0;
    g_hud_owned = s.phase == kMatch || s.phase == kOver;
    if (!playing) {
      bars_emptied_ = 0;
      return;
    }
    if (bars_emptied_ < 2 && now - bars_since_ > (bars_emptied_ ? 1.5 : 0.0)) {
      if (bars_emptied_ == 0) bars_since_ = now;
      ++bars_emptied_;
      FlashCall("unload:_root.fCap.home");
      FlashCall("unload:_root.fCap.away");
    }
    Hud(io, s, clock, dt, now, v);
  }

 private:
  bool UsTeam(int game_team) const { return (game_team == 1) != team1_japan_; }
  std::string SideName(int game_team) const { return UsTeam(game_team) ? TR("US") : TR("JAPAN"); }
  ImU32 TeamColour(int game_team, int alpha = 255) const {
    return game_team == own_ ? IM_COL32(110, 176, 250, alpha) : IM_COL32(236, 96, 80, alpha);
  }
  // A tree takes my team's presents: my team holds its flag, or it is my team's home tree.
  bool Takes(const Tree& t) const {
    return t.owner == own_ || t.home == own_ || ((flags_ & 4) && t.owner == 0 && t.home == 0);
  }

  // ---- the events: sounds, pop ups, the feed, banners, bursts
  void Effects(const State& s, const std::vector<Event>& events, double now, float clock) {
    for (const Event& e : events) {
      const bool me = comms::IsMe(e.name);
      const bool scored = (e.type == kEvDeliver || e.type == kEvGoldenDeliver || e.type == kEvIntercept || e.type == kEvKill) &&
                          (e.team == 1 || e.team == 2);
      if (scored && e.points > 0) {
        pops_.push_back({int(e.team), int(e.points), now});
        if (me) mine_.push_back({int(e.points), now}), Play(kSndChime, nullptr, 0.55f);
      }
      if (scored || e.type == kEvSteal || e.type == kEvRecover || e.type == kEvCoal) {
        Feed f;
        f.team = e.team, f.points = scored ? e.points : 0, f.name = e.name, f.at = now, f.what = e.type;
        feed_.push_front(f);
        if (feed_.size() > 6) feed_.pop_back();
      }
      bursts_.push_back({e.type, {e.pos[0], e.pos[1], e.pos[2]}, now, e.id});
      switch (e.type) {
        case kEvPickup:
          Play(kSndRustle, e.pos, 0.9f, 120.0f);
          if (me)
            Show(TR("YOU HAVE A PRESENT"),
                 (flags_ & 4) ? TR("Bring it to any tree the other team does not hold")
                              : TR("Bring it to a tree your team holds, or to your home tree"),
                 kGoldCol, now, 4.0, 1);
          break;
        case kEvDeliver:
          Play(kSndChime, e.pos, 0.9f, 200.0f);
          FlashTree(s, e.pos, now);
          break;
        case kEvGoldenDeliver:
          Play(kSndGolden, e.pos, 1.0f, 600.0f), Play(kSndBell, nullptr, 0.6f);
          FlashTree(s, e.pos, now);
          Show(TR("GOLDEN PRESENT DELIVERED"), TRF("{} brought it home: {} points for {}", e.name, int(e.points), SideName(e.team)),
               kGoldCol, now, 5.0, 3);
          break;
        case kEvSteal:
          Play(kSndPluck, e.pos, 0.9f, 200.0f);
          if (me) Show(TR("STOLEN!"), TR("You took the other team's present: bring it to your tree"), kGoldCol, now, 3.5, 1);
          break;
        case kEvRecover: Play(kSndRustle, e.pos, 0.9f, 150.0f); break;
        case kEvIntercept:
          Play(kSndPluck, e.pos, 1.0f, 250.0f);
          if (me) Show(TR("INTERCEPT"), TR("You stopped a carrier: +1 for your team"), TeamColour(e.team), now, 2.5, 1);
          break;
        case kEvCoal:
          Play(kSndPuff, e.pos, 1.0f, 150.0f), Play(kSndLaugh, e.pos, 0.9f, 150.0f);
          if (me) Show(TR("KRAMPUS'S COAL"), TR("That present was coal. Find another"), IM_COL32(200, 200, 200, 255), now, 3.5, 1);
          break;
        case kEvDrop: Play(kSndRustle, e.pos, 0.6f, 120.0f); break;
        case kEvSleighComing:
          Play(kSndBell, nullptr, 0.8f);
          Show(TR("THE SLEIGH IS COMING"),
               TRF("Santa drops a golden present in 10 seconds: worth {} presents", e.points ? int(e.points) : kPointsGolden),
               kGoldCol, now, 6.0, 2);
          break;
        case kEvSleighDrop:
          Play(kSndHoHo, e.pos, 1.0f, 1400.0f);
          Show(TR("GOLDEN PRESENT DROPPED"), TR("Grab it where it lands and bring it to your tree"), kGoldCol, now, 5.0, 2);
          break;
        case kEvGoldenLanded: Play(kSndChime, e.pos, 0.8f, 500.0f); break;
        case kEvGoldenPickup:
          Play(kSndRustle, e.pos, 1.0f, 300.0f), Play(kSndChime, e.pos, 0.6f, 300.0f);
          Show(TRF("{} HAS THE GOLDEN PRESENT", e.name), me ? ((flags_ & 4) ? TR("Bring it to any tree the other team does not hold")
                                                                               : TR("Bring it to a tree your team holds"))
                                                            : TRF("Stop the carrier before {} scores", SideName(e.team)),
               TeamColour(e.team), now, 4.0, 2);
          break;
        case kEvReturned: break;
        case kEvDouble:
          Play(kSndBell, nullptr, 0.9f);
          Show(TR("DOUBLE PRESENTS"), TR("Every delivery counts double in the final 2 minutes"), IM_COL32(255, 120, 90, 255), now,
               5.0, 2);
          break;
        case kEvHoHo: Play(kSndHoHo, e.pos, 1.0f, 1400.0f); break;
        case kEvStart:
          Play(kSndFanfare, nullptr, 0.6f);
          Show(TR("PRESENT RUN"),
               TRF("Bring presents to your team's trees: the most in {} minutes wins", int(std::lround(s.length / 60.0f))),
               kGoldCol, now, 8.0, 1);
          break;
        case kEvEnd: {
          Play(kSndFanfare, nullptr, 0.9f);
          if (s.result == kResultDraw || e.team == 0)
            Show(TR("A DRAW"), TRF("Both teams on {} points: Christmas is shared", s.points[0]), kGoldCol, now, 12.0, 4);
          else
            Show(TRF("{} WINS", SideName(e.team)), TRF("{} to {}", s.points[e.team - 1], s.points[2 - e.team]),
                 TeamColour(e.team), now, 12.0, 4);
          break;
        }
        default: break;
      }
    }
    // The last ten seconds: a tick each second.
    if (s.phase == kMatch) {
      const int left = int(std::ceil(s.length - clock));
      if (left >= 1 && left <= 10 && left != ticked_) ticked_ = left, Play(kSndTick, nullptr, 0.6f);
    }
    const auto old = [&](double at, double keep) { return now - at > keep; };
    pops_.erase(std::remove_if(pops_.begin(), pops_.end(), [&](const Pop& p) { return old(p.at, 2.5); }), pops_.end());
    mine_.erase(std::remove_if(mine_.begin(), mine_.end(), [&](const Mine& p) { return old(p.at, 1.6); }), mine_.end());
    bursts_.erase(std::remove_if(bursts_.begin(), bursts_.end(), [&](const Burst& b) { return old(b.at, 5.0); }), bursts_.end());
    while (!feed_.empty() && old(feed_.back().at, 7.0)) feed_.pop_back();
  }

  void FlashTree(const State& s, const float at[3], double now) {
    for (size_t i = 0; i < s.trees.size() && i < flash_.size(); ++i)
      if (Level(s.trees[i].pos, at) < 3.0f) flash_[i] = now;
  }

  // A banner of `rank` replaces one of a lower or equal rank, or one that has run out.
  void Show(const std::string& title, const std::string& line, ImU32 colour, double now, double seconds, int rank) {
    if (now < banner_.until && rank < banner_rank_) return;
    banner_ = {title, line, colour, now, now + seconds};
    banner_rank_ = rank;
  }

  // ---- the renderer's scene
  void Scene(const State& s, float dt, double now, const View& v) {
    namespace nxr = native_x_renderer;
    nxr::BossScene b;
    b.on = true;
    b.tree = false;
    const float t = float(std::fmod(now, 10000.0));
    auto thing = [&](uint8_t kind, const float p[3], float size, float turn, uint8_t colour) -> nxr::BossScene::Thing& {
      nxr::BossScene::Thing th;
      std::copy(p, p + 3, th.pos);
      th.kind = kind, th.size = size, th.turn = turn, th.colour = colour;
      b.things.push_back(th);
      return b.things.back();
    };
    // The trees at the flags, their lights in their holders' colours (mine, the other team's, nobody's), and their piles.
    for (size_t i = 0; i < s.trees.size(); ++i) {
      const Tree& tr = s.trees[i];
      const uint8_t lights = tr.owner == 0 ? 0 : tr.owner == own_ ? 1 : 2;
      nxr::BossScene::Thing& th = thing(nxr::BossScene::kFirTree, tr.pos, 9.0f, 1.7f * float(i), uint8_t(lights | (tr.home ? 4 : 0)));
      const float since = i < flash_.size() ? float(now - flash_[i]) : 99.0f;
      th.amount = since < 1.5f ? 1.0f - since / 1.5f : 0.0f;
      if (tr.pile) {  // (on the server's ground round the tree: Tree::ground)
        nxr::BossScene::Thing& pile = thing(nxr::BossScene::kPile, tr.pos, float(std::min<int>(tr.pile, 30)), 0.0f, uint8_t(i));
        for (int k = 0; k < 16; ++k) pile.ground[k] = float(tr.ground[k]) * kPileGroundStep;
      }
    }
    // The presents: lying at their sites, dropped (glowing as long as they have left), the golden one falling under
    // its parachute or lying under its gold beam.
    for (const Present& q : s.presents) {
      float p[3];
      PresentNow(q, dt, p);
      const uint8_t col = q.golden ? 4 : uint8_t(q.colour % 4);
      if (q.state == kFalling && p[1] > q.pos[1] + 0.05f) {
        const float drop[3] = {p[0], p[1] + 1.2f, p[2]};
        thing(nxr::BossScene::kChute, drop, 2.6f, float(q.id), 1);
      } else {
        nxr::BossScene::Thing& th = thing(nxr::BossScene::kParcel, p, q.golden ? 1.0f : 0.8f, 1.3f * float(q.id), col);
        th.amount = q.state == kDropped ? std::max(0.15f, 1.0f - (q.age + dt) / kDropKeep) : 0.0f;
      }
      if (q.golden) thing(nxr::BossScene::kBeam, q.pos, 100.0f, float(q.id), 1).amount = 0.55f;  // (100 m up, the plan's)
    }
    // The carriers: the presents on their backs (the renderer puts them on the soldier drawn nearest); not my own in
    // first person (my camera at my place); a golden carrier under a short gold beam everybody sees.
    for (size_t i = 0; i < s.carriers.size(); ++i) {
      const Carrier& k = s.carriers[i];
      float p[3], f[3];
      CarrierNow(k, dt, p, f);
      if (int(i) == mine_carrier_ && v.ok && Level(p, v.pos) < 2.5f && std::fabs(v.pos[1] - p[1]) < 3.0f) continue;
      nxr::BossScene::Thing& th = thing(nxr::BossScene::kCarried, p, float(std::max(1, k.count + k.golden)), float(i), k.golden ? 4 : 0);
      std::copy(f, f + 3, th.fwd);
      if (k.golden) thing(nxr::BossScene::kBeam, p, 30.0f, float(i), 1).amount = 0.35f;
    }
    // The sleigh on its way (coming: waiting at its start, beyond the island).
    const Sleigh& sl = s.sleigh;
    if (sl.state == kSleighComing || sl.state == kSleighFlying) {
      float p[3], f[3];
      SleighAt(sl, sl.state == kSleighFlying ? sl.t + dt : 0.0f, p, f);
      nxr::BossScene::Thing& th = thing(nxr::BossScene::kSleigh, p, 1.0f, t, 0);
      std::copy(f, f + 3, th.fwd);
      sleigh_at_[0] = p[0], sleigh_at_[1] = p[1], sleigh_at_[2] = p[2], sleigh_seen_ = sl.state == kSleighFlying;
    } else {
      sleigh_seen_ = false;
    }
    // The events' bursts: a delivery's and a steal's sparks, Krampus's coal flung out, a drop's glow.
    for (const Burst& e : bursts_) {
      const float a = float(now - e.at);
      switch (e.type) {
        case kEvDeliver:
        case kEvGoldenDeliver: {
          const float p[3] = {e.pos[0], e.pos[1] + 4.0f, e.pos[2]};
          if (a < 1.3f) thing(nxr::BossScene::kSparks, p, e.type == kEvGoldenDeliver ? 14.0f : 8.0f, a / 1.3f, uint8_t(e.id));
          if (e.type == kEvGoldenDeliver && a < 2.2f) thing(nxr::BossScene::kConfetti, p, 16.0f, a / 2.2f, uint8_t(e.id));
          break;
        }
        case kEvSteal:
        case kEvGoldenPickup:
          if (a < 1.0f) thing(nxr::BossScene::kSparks, e.pos, 4.0f, a / 1.0f, uint8_t(e.id));
          break;
        case kEvCoal: {
          const float p[3] = {e.pos[0], e.pos[1] + 0.6f, e.pos[2]};
          if (a < 2.0f) thing(nxr::BossScene::kCoal, p, 4.0f, a / 2.0f, uint8_t(e.id));
          if (a < 1.0f) thing(nxr::BossScene::kGlow, p, 3.0f, a, 3);
          break;
        }
        case kEvDrop:
          if (a < 0.8f) thing(nxr::BossScene::kGlow, e.pos, 2.5f, a / 0.8f, 1);
          break;
        default:
          break;
      }
    }
    nxr::SetBoss(b);
    drawn_ = true;
  }

  // ---- the sleigh's bells: heard within 700 m, louder as it nears
  void Bells(double now, const View& v) {
    if (!sleigh_seen_ || !v.ok) return;
    const float d = Dist3(sleigh_at_, v.pos);
    if (d > 700.0f || now - jingled_ < 0.95) return;
    jingled_ = now;
    Play(kSndJingle, sleigh_at_, 0.25f + 0.75f * (1.0f - d / 700.0f), 900.0f);
  }

  // ---- the HUD, in the game's own manner (TekRantGaming, 13 Dec 2026: "fit the event's UI into the game's
  // pre-existing UI"; xmas_hud.h): the points in the game's own ticket bars (theirs hidden while the mode runs), the
  // clock where every match's clock is, the game's fonts and lettering, its conquest flags over the trees, its diamond
  // for the golden present and its arrow at the screen's edge. Places on the game's 1280 x 720 HUD stage: its ticket
  // bars at x 456..636 and 644..824, y 58..75 (measured on run u0boss).
  static std::string ClockText(float seconds) {
    const int s = std::max(0, int(std::ceil(seconds)));
    char b[16];
    std::snprintf(b, sizeof(b), "%d:%02d", s / 60, s % 60);
    return b;
  }
  // A marker for a place: the game's icon `icon` (nullptr: no icon, its label alone) and its distance (not nearer than
  // `near`); off screen (with `edge`), the game's arrow at the screen's edge turned to it.
  void Marker(ImDrawList* d, const View& v, const float p[3], const char* icon, ImU32 col, const std::string& label, float u, bool edge,
              float near = 70.0f) {
    ImVec2 at;
    float z = 0;
    const bool on = v.Project(p, at, &z) && at.x > 0 && at.x < v.w && at.y > 0 && at.y < v.h;
    const float dist = Dist3(p, v.pos);
    if (on) {
      if (dist < near) return;
      const std::string text = label.empty() ? std::to_string(int(dist)) + " m" : label + "  " + std::to_string(int(dist)) + " m";
      if (icon) {
        hud::MarkerOn(d, at, u, icon, col, text, 18 * u);
      } else {  // (a carrier: the name over the head as the game's name tags, in the side's colour)
        hud::Centred(d, hud::Face::kTextSmall, 8.5f * u, at.x, at.y - 4 * u, col, text, 0.3f * u);
      }
      return;
    }
    if (!edge || !v.ok) return;
    const float dd[3] = {p[0] - v.pos[0], p[1] - v.pos[1], p[2] - v.pos[2]};
    float x = dd[0] * v.r[0] + dd[1] * v.r[1] + dd[2] * v.r[2], y = dd[0] * v.u[0] + dd[1] * v.u[1] + dd[2] * v.u[2];
    if (z < 0 && std::abs(x) < 1e-3f) x = 1.0f;
    const float l = std::max(1e-3f, std::hypot(x, y));
    x /= l, y /= l;
    const float m = std::min((v.w * 0.5f - 40 * u) / std::max(std::abs(x), 1e-3f), (v.h * 0.5f - 40 * u) / std::max(std::abs(y), 1e-3f));
    hud::MarkerEdge(d, ImVec2(v.w * 0.5f + x * m, v.h * 0.5f - y * m), ImVec2(x, -y), u, col,
                    label + "  " + std::to_string(int(dist)) + " m");
  }

  void Hud(ImGuiIO& io, const State& s, float clock, float dt, double now, const View& v) {
    const float W = io.DisplaySize.x;
    const hud::Stage st = hud::HudStage(io.DisplaySize);
    const float u = st.k, cx = st.At(640, 0).x;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const float pulse = 0.5f + 0.5f * float(std::sin(now * 8.0));
    const int other = own_ == 1 ? 2 : 1;
    const Carrier* me = mine_carrier_ >= 0 ? &s.carriers[size_t(mine_carrier_)] : nullptr;
    const ImU32 white = IM_COL32(255, 255, 255, 255);

    // The world's marks first. The trees under the game's conquest flags: my team's blue, the other team's red,
    // nobody's white; while I carry, the nearest that takes my present a green flag (the game's flag in its spawn
    // circle's green), also at the screen's edge.
    int nearest = -1;
    if (me && v.ok) {
      float best = 1e9f;
      for (size_t i = 0; i < s.trees.size(); ++i)
        if (Takes(s.trees[i]) && Dist3(s.trees[i].pos, v.pos) < best) best = Dist3(s.trees[i].pos, v.pos), nearest = int(i);
    }
    for (size_t i = 0; i < s.trees.size(); ++i) {
      const Tree& tr = s.trees[i];
      const float top[3] = {tr.pos[0], tr.pos[1] + 11.0f, tr.pos[2]};
      const int side = tr.owner == 0 ? 0 : tr.owner == own_ ? 1 : 2;
      std::string label = tr.home ? TR("HOME TREE") : TR("TREE");
      if (int(i) == nearest) {
        label = TR("DELIVER HERE");
        Marker(d, v, top, hud::FlagIcon(0), hud::WithAlpha(IM_COL32(120, 230, 110, 255), int(200 + 55 * pulse)), label, u, true, 12.0f);
      } else {
        Marker(d, v, top, hud::FlagIcon(side), hud::WithAlpha(white, 225), label, u, false, 60.0f);
      }
    }
    // Carriers within 150 m (not me), their names over their heads; a golden carrier at any distance, with the
    // objective's diamond.
    for (size_t i = 0; i < s.carriers.size(); ++i) {
      if (int(i) == mine_carrier_) continue;
      const Carrier& k = s.carriers[i];
      float p[3], fw[3];
      CarrierNow(k, dt, p, fw);
      p[1] += 2.6f;
      const float dist = v.ok ? Dist3(p, v.pos) : 1e9f;
      if (!k.golden && dist > kCarrierSeen) continue;
      if (k.golden) Marker(d, v, p, "world_diamond", hud::WithAlpha(white, int(200 + 55 * pulse)), TRF("{}: GOLDEN PRESENT", k.name), u, true, 4.0f);
      else Marker(d, v, p, nullptr, k.team == own_ ? IM_COL32(110, 176, 250, 235) : IM_COL32(236, 96, 80, 235), k.name, u, false, 4.0f);
    }
    // Dropped presents within 100 m (their seconds left, under the game's tagged corners); the golden present always
    // (falling: where it will land) with the diamond.
    for (const Present& q : s.presents) {
      float p[3];
      PresentNow(q, dt, p);
      p[1] += 1.4f;
      if (q.golden) {
        Marker(d, v, p, "world_diamond", hud::WithAlpha(white, int(200 + 55 * pulse)), TR("GOLDEN PRESENT"), u, true, 4.0f);
      } else if (q.state == kDropped && v.ok && Dist3(p, v.pos) < kDroppedSeen) {
        Marker(d, v, p, "world_corners", hud::WithAlpha(hud::kGold, 230), TRF("DROPPED {}", ClockText(kDropKeep - q.age - dt)), u, false, 3.0f);
      }
    }
    if (s.sleigh.state == kSleighComing) {
      const float p[3] = {s.sleigh.drop[0], s.sleigh.drop[1] + 6.0f, s.sleigh.drop[2]};
      Marker(d, v, p, "world_diamond", hud::WithAlpha(white, int(160 + 95 * pulse)), TR("GOLDEN PRESENT"), u, true, 4.0f);
    }

    // The gifts delivered where the game's ticket bars are (hidden while the mode runs). TekRantGaming, 14 Dec 2026:
    // "the UI for the IWO Jima map still also shows the conquest ticket countdown and bar we just need gifts delivered
    // and a number use pre existing ui eliments": no bars and no clock (D614); "GIFTS DELIVERED" in the game's message
    // lettering, under it each team's count in the game's figures beside its nation's small flag (the ticket bars'
    // own), the player's team on the left.
    const bool twice = (s.flags & 1) != 0 && s.phase == kMatch;
    {
      const int pa = s.points[own_ - 1], pb = s.points[other - 1];
      hud::Centred(d, hud::Face::kText, 11 * u, cx, st.At(0, 40).y, hud::kInk, TR("GIFTS DELIVERED"), 0.6f * u);
      // The round's countdown between the two counts (TekRantGaming, 14 Dec 2026: "make sure we've got a countdown as
      // well"), in the game's own match clock lettering; red and pulsing while presents count double.
      const float y = st.At(0, 64).y, cap = 20 * u;
      const float left = s.length - clock;
      const float cw = ClockAt(d, io, s.phase == kMatch ? ClockText(left) : ClockText(0), y,
                               twice ? hud::WithAlpha(hud::kRed, int(170 + 85 * pulse)) : IM_COL32(240, 238, 228, 255));
      // (white with the dark edge, as the game's own ammo count: dark figures were lost on Santa's Air Raid's dusk sky,
      // run u1coral)
      const float xl = cx - cw * 0.5f - 18 * u, xr = cx + cw * 0.5f + 18 * u;
      const float wa = hud::Right(d, hud::Face::kNumbers, cap, xl, y - cap * 0.5f, hud::kWhite, std::to_string(pa), 0.4f * u);
      const float wb = hud::Text(d, hud::Face::kNumbers, cap, ImVec2(xr, y - cap * 0.5f), hud::kWhite, std::to_string(pb), 0.4f * u);
      hud::Icon(d, UsTeam(own_) ? "hud_flag_us" : "hud_flag_jp", ImVec2(xl - wa - 16 * u, y), 11 * u);
      hud::Icon(d, UsTeam(other) ? "hud_flag_us" : "hud_flag_jp", ImVec2(xr + wb + 16 * u, y), 11 * u);
      for (const Pop& p : pops_) {
        const float a = float(now - p.at);
        const int alpha = int(255 * (1.0f - Smooth(1.4f, 2.4f, a)));
        const bool mine = p.team == own_;
        const std::string t = "+" + std::to_string(p.points);
        const float tcap = 12 * u, rise = 16 * u * std::min(1.0f, a * 1.5f);
        const float off = (mine ? wa : wb) + 30 * u;  // (past the count and its flag)
        if (mine) hud::Right(d, hud::Face::kNumbers, tcap, xl - off, y - tcap * 0.5f - rise, hud::WithAlpha(hud::kBlue, alpha), t, 0.4f * u);
        else hud::Text(d, hud::Face::kNumbers, tcap, ImVec2(xr + off, y - tcap * 0.5f - rise), hud::WithAlpha(hud::kRed, alpha), t, 0.4f * u);
      }
      // (The game's own match clock, world_sync.cpp's, stays hidden: HudOwned. Ours is between the counts above.)
      // Right of the game's flag row (not over it, run p2; not under it, where the game's "... CAPTURED" lines ran into
      // it, run u6pres), where the boss fight's "THE TREE WAKES IN" is: the double presents, or the sleigh's next run
      // within a minute.
      std::string next;
      if (twice) next = TR("DOUBLE PRESENTS");
      const float k = s.length / kMatchSeconds;
      for (float run : kSleighAt) {
        const float in = run * k - clock;
        if (next.empty() && in > 0 && in < 60.0f && s.sleigh.state == kSleighNone) next = TRF("SLEIGH IN {}", ClockText(in));
      }
      if (next.empty() && s.sleigh.state == kSleighFlying) next = TR("THE SLEIGH IS OVER THE ISLAND");
      if (!next.empty()) hud::Text(d, hud::Face::kText, 11 * u, st.At(727, 84), twice ? hud::kRed : hud::kInk, next, 0.6f * u);
    }

    // The carrying line, over the game's own bottom panel, in its capture message manner: Artbrush, its line under it.
    if (me) {
      const std::string line = me->golden ? TR("CARRYING THE GOLDEN PRESENT") : TR("CARRYING A PRESENT");
      const float y = st.At(0, 533).y;
      hud::Centred(d, hud::Face::kHeadline, 15 * u, cx, y, me->golden ? hud::kGold : hud::kInk, line, 0.8f * u, 640 * u);
      const std::string sub = nearest >= 0 ? ((flags_ & 4) ? TR("Bring it to the green marker: a tree the other team does not hold")
                                                                  : TR("Bring it to the green marker: a tree your team holds"))
                                           : TR("No tree takes it now: take a flag or go home");
      hud::Centred(d, hud::Face::kText, 10.5f * u, cx, y + 21 * u, hud::kInk, sub, 0.3f * u, 640 * u);
    }

    // The feed, right side, in the game's message lettering (no boxes): the side's small flag, the name in its HUD
    // colour, then what it did.
    {
      float y = st.At(0, 180).y;
      const float x1 = W - 18 * u, cap = 11 * u;
      for (const Feed& fe : feed_) {
        const float a = float(now - fe.at);
        const int alpha = int(255 * (1.0f - Smooth(5.5f, 7.0f, a)));
        const char* what = fe.what == kEvDeliver ? N_("DELIVERED") : fe.what == kEvGoldenDeliver ? N_("GOLDEN PRESENT")
                         : fe.what == kEvSteal ? N_("STOLE") : fe.what == kEvRecover ? N_("RECOVERED")
                         : fe.what == kEvIntercept ? N_("INTERCEPT") : fe.what == kEvCoal ? N_("COAL") : N_("KILL");
        const std::string pts = (fe.points ? "+" + std::to_string(fe.points) + "  " : std::string()) + TR(what);
        const bool mine = fe.team == own_;
        const ImU32 wc = fe.what == kEvGoldenDeliver ? hud::kGold : hud::kInk;
        const float pw = hud::Right(d, hud::Face::kText, cap, x1, y, hud::WithAlpha(wc, alpha), pts, 0.4f * u);
        const float nw = hud::Right(d, hud::Face::kText, cap, x1 - pw - 8 * u, y, hud::WithAlpha(mine ? hud::kBlue : hud::kRed, alpha),
                                    fe.name, 0.2f * u);
        hud::Icon(d, hud::FlagIcon(mine ? 1 : 2, true), ImVec2(x1 - pw - nw - 20 * u, y + cap * 0.45f), 12 * u,
                  IM_COL32(255, 255, 255, alpha));
        y += 19 * u;
      }
    }

    // The player's own points: a "+N" over the crosshair in the game's figures, the objective's gold.
    for (const Mine& p : mine_) {
      const float a = float(now - p.at);
      const int alpha = int(255 * (1.0f - Smooth(0.9f, 1.6f, a)));
      const float cap = (20 + 6 * std::max(0.0f, 0.2f - a) * 5) * u;
      hud::Centred(d, hud::Face::kNumbers, cap, cx, st.At(0, 302).y - 26 * u * a, hud::WithAlpha(hud::kGold, alpha),
                   "+" + std::to_string(p.points), 0.6f * u);
    }

    // The banner, in the game's capture message manner (no box); in and out over half a second.
    if (now < banner_.until) {
      const float a = std::min(Smooth(0.0f, 0.4f, float(now - banner_.from)), 1.0f - Smooth(-0.6f, 0.0f, float(now - banner_.until)));
      hud::Banner(d, cx, st.At(0, 241).y, u, banner_.title, banner_.line, banner_.colour, int(255 * std::clamp(a, 0.0f, 1.0f)),
                  760 * u);
    }
  }

  // The clock above the ticket bars exactly as world_sync.cpp draws every timed match's: stencil figures, a dark edge.
  // The match clock's lettering (world_sync.cpp's), centred across the screen and on `cy` (pixels); returns its width.
  static float ClockAt(ImDrawList* d, ImGuiIO& io, const std::string& clock, float cy, ImU32 col) {
    const float u = io.DisplaySize.y / 720.0f;
    const kit::Fonts& f = kit::GetFonts();
    const float size = 21 * u, track = 1.0f * u;
    const float w = kit::SpacedWidth(f.stencil, size, clock, track);
    const ImVec2 at(std::round(io.DisplaySize.x * 0.5f - w * 0.5f), std::round(cy - size * 0.5f));
    const float e = std::max(1.0f, std::round(1.2f * u));
    const int a = int((col >> IM_COL32_A_SHIFT) & 0xFF);
    for (const ImVec2 o : {ImVec2(-e, 0), ImVec2(e, 0), ImVec2(0, -e), ImVec2(0, e), ImVec2(e, e)})
      kit::Spaced(d, f.stencil, size, ImVec2(at.x + o.x, at.y + o.y), IM_COL32(12, 14, 10, 220 * a / 255), clock, track);
    kit::Spaced(d, f.stencil, size, at, col, clock, track);
    return w;
  }

  // A drawn match's plate and ribbon over the game's end of round screen (as Santa's Air Raid's, xmas_coral_client.cpp):
  // the game's black brush plate on the headline's slant, and another across the foot.
  void DrawRibbon(ImGuiIO& io) {
    const float H = io.DisplaySize.y, W = io.DisplaySize.x, u = H / 720.0f;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    {
      const float k = std::min(W / 1280.0f, H / 720.0f), ox = 0.5f * (W - 1280.0f * k), oy = 0.5f * (H - 720.0f * k);
      auto at = [&](float x, float y) { return ImVec2(ox + x * k, oy + y * k); };
      // (to the page's right edge on the game's slant: the Italian headline, longer than the English one, reaches it,
      // runs u4it)
      const ImVec2 q[4] = {at(436, 168), at(1290, 74), at(1296, 199), at(442, 230)};
      hud::PlateQuad(d, q, true);
      const std::string head = TR("IT'S A DRAW!");
      const ImVec2 mid = at(818, 164);
      const int first = d->VtxBuffer.Size;
      const float hcap = 40.0f * k;
      hud::Centred(d, hud::Face::kHeadline, hcap, mid.x, mid.y - 0.5f * hcap, hud::kGold, head, 1.5f * k, 560 * k);
      const float ang = std::atan2(96.0f - 168.0f, 1092.0f - 436.0f), cs = std::cos(ang), sn = std::sin(ang);
      for (int i = first; i < d->VtxBuffer.Size; ++i) {
        ImVec2& p = d->VtxBuffer[i].pos;
        const float x = p.x - mid.x, y = p.y - mid.y;
        p = ImVec2(mid.x + x * cs - y * sn, mid.y + x * sn + y * cs);
      }
    }
    const std::string title = TR("A DRAW: CHRISTMAS IS SHARED");
    const std::string line = TR("Both teams delivered the same presents in Present Run. Nobody lost this round");
    const float tcap = 20 * u, lcap = 11 * u, y = 0.9f * H, ph = tcap + lcap + 26 * u;
    hud::Plate(d, ImVec2(0.5f * W - 470 * u, y - 8 * u), ImVec2(0.5f * W + 470 * u, y - 8 * u + ph), true);
    hud::Centred(d, hud::Face::kHeadline, tcap, 0.5f * W, y, hud::kGold, title, 1.0f * u, 880 * u);
    hud::Centred(d, hud::Face::kText, lcap, 0.5f * W, y + tcap + 7 * u, hud::kWhite, line, 0.3f * u, 880 * u);
  }

  struct Pop {
    int team = 0, points = 0;
    double at = 0;
  };
  struct Mine {
    int points = 0;
    double at = 0;
  };
  struct Feed {
    int team = 0, points = 0;
    uint8_t what = 0;
    std::string name;
    double at = 0;
  };
  struct Burst {
    uint8_t type = 0;
    float pos[3] = {};
    double at = 0;
    uint16_t id = 0;
  };
  std::vector<Pop> pops_;
  std::vector<Mine> mine_;
  std::deque<Feed> feed_;
  std::vector<Burst> bursts_;
  std::array<double, 12> flash_ = [] {
    std::array<double, 12> a;
    a.fill(-1e9);
    return a;
  }();
  Banner banner_;
  int banner_rank_ = 0;
  double draw_at_ = -1e9, jingled_ = -1e9;
  float sleigh_at_[3] = {};
  bool sleigh_seen_ = false;
  int own_ = 1, ticked_ = -1, mine_carrier_ = -1;
  bool team1_japan_ = false;
  uint8_t flags_ = 0;  // the state's flags (4: trees nobody holds take presents)
  bool drawn_ = false, snowed_ = false;
  int bars_emptied_ = 0;     // the game's ticket bars emptied since the player entered the playing scene (0-2)
  double bars_since_ = 0.0;  // when that was
};

Overlay* g_overlay = nullptr;

}  // namespace
}  // namespace bf1943::xmas_presents

namespace bf1943::xmas_presents {
bool HudOwned() { return g_hud_owned.load(); }
}  // namespace bf1943::xmas_presents

namespace bf1943 {
void CreateXmasPresentsOverlay(rex::ui::ImGuiDrawer* drawer) {
  if (!xmas_presents::g_overlay) xmas_presents::g_overlay = new xmas_presents::Overlay(drawer);  // lives for the session
}
}  // namespace bf1943
