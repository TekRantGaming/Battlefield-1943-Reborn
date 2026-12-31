// The Christmas boss mode in a player's game (xmas_boss_client.h; docs/CHRISTMAS-BOSS.md).
//
// The server's state (xmas_boss_shared.h, comms kind 18, ten times a second from an official Reborn server only) is
// all there is: the phase, the health of the tree and of the carriers, the wrenches, the tree's animation, the
// projectiles in flight (each an arc from its throw: their places worked out here each frame from their age, so they
// fly smoothly between messages), the waves and the events (a roar, a present shot down, an impact).
//
// Each frame (the overlay's draw): the tree, its things and the carriers' warning strips to the renderer (SetBoss), a
// shake for a roar or a hit on the player's own carrier (BossQuake), the sounds (our own, made here from sine waves and
// noise when first wanted: no files), and the HUD: a wrench and its count by each team's tickets, the tree's health
// bar and the two carriers', and the banners (the tree awakes, its rage, a wave coming, the endings).
//
// Since the three stage fight (10 Dec 2026, docs/CHRISTMAS-BOSS.md; the renderer's D426): its stage, its minions
// (each on a path worked out here from its start, as the projectiles are), its storm and lightning, the sea on it, and
// the sounds for all of it (thunder, the waves' rush and crash, the minions' cries, a stage's gong; the storm's wind
// and the drips off it as loops). The HUD's tree bar is in three thirds, one a stage.
//
// Nothing here runs without the server's messages: old servers never send kind 18, and a game that is not on an
// official server never takes them (comms.cpp).

#include "xmas_boss_client.h"
#include "xmas_boss_shared.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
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
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#include "audio_devices.h"
#include "comms.h"
#include "diagnostics.h"
#include "lang.h"
#include "launcher_kit.h"
#include "xmas_hud.h"
#include "xmas_sfx.h"

REXCVAR_DECLARE(double, bf_master_volume);   // audio_settings.cpp
REXCVAR_DECLARE(double, bf_effects_volume);  // game_options.cpp

namespace bf1943 {
bool InMatch();          // auto_join.cpp
bool LauncherShowing();  // game_menu.cpp
void FlashCall(const std::string& path);  // auto_join.cpp: a call into the game's Flash UI, on its thread
bool LocalOnFoot();     // look.cpp: the soldier's on foot camera ran in the last frames
bool LocalSeatedNow();  // hud_glyphs.cpp: the local soldier sits in a vehicle
const std::string& PlayerName();  // live_layers.cpp: the name played under online (the hit marker's line)
}  // namespace bf1943

namespace bf1943::xmas_boss {
namespace hud = bf1943::xmas_hud;
namespace {

// The fight's HUD is up (the game's ticket bars, flag row and match clock hidden: HudOwned).
std::atomic<bool> g_hud_owned{false};

using Clock = std::chrono::steady_clock;
double Now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

// ---------------------------------------------------------------------------------------------------------------
// The state as last heard.

struct Client {
  std::mutex mutex;
  State st;
  double heard_at = -1e9;   // when the last message came (Now)
  uint8_t said_phase = 0xFF;
  // Effects of events not yet played (the draw takes them), and the ids already seen.
  std::vector<Event> fresh;
  std::set<uint16_t> seen;
  std::vector<uint16_t> seen_order;
  float last_boss_hp = -1.0f;
  double hurt_at = -1e9;
  float hurt = 0.0f;
} c;

void Forget() {
  c.st = State{};
  c.heard_at = -1e9;
  c.fresh.clear(), c.seen.clear(), c.seen_order.clear();
  c.last_boss_hp = -1.0f;
}

}  // namespace

void ClientPacket(const uint8_t* body, size_t size) {
  State s;
  if (!Decode(body, size, &s)) {
    static std::atomic<int> said{0};
    if (said++ < 3) REXLOG_WARN("BF xmas boss: a state message that does not read ({} bytes): dropped", size);
    return;
  }
  std::lock_guard lock(c.mutex);
  if (s.phase != c.said_phase) {
    REXLOG_INFO("BF xmas boss: the server's boss mode: phase {} (wrenches {} and {}, the tree {:.0f}/{:.0f}, carriers "
                "{:.0f}/{:.0f} and {:.0f}/{:.0f})",
                int(s.phase), s.wrenches[0], s.wrenches[1], s.boss_hp, s.boss_max, s.carrier_hp[0], s.carrier_max[0],
                s.carrier_hp[1], s.carrier_max[1]);
    c.said_phase = s.phase;
  }
  for (const Event& e : s.events) {
    if (c.seen.count(e.id)) continue;
    c.seen.insert(e.id), c.seen_order.push_back(e.id);
    if (c.seen_order.size() > 400) c.seen.erase(c.seen_order.front()), c.seen_order.erase(c.seen_order.begin());
    // (Events from before we joined are not played: only ones under a second old.)
    if (c.heard_at > -1e8 || e.age < 1.0f) c.fresh.push_back(e);
  }
  if (c.last_boss_hp >= 0.0f && s.boss_hp < c.last_boss_hp && s.phase == kFight) {
    const float d = c.last_boss_hp - s.boss_hp;
    c.hurt = std::min(1.0f, std::max(c.hurt, 0.35f + d / std::max(1.0f, s.boss_max * 0.01f)));
    c.hurt_at = Now();
  }
  c.last_boss_hp = s.boss_hp;
  c.st = std::move(s);
  c.heard_at = Now();
}

bool DevCamera(float from[3], float to[3]) {
#if defined(BF_DEV_TOOLS)
  static const bool on = [] {
    const char* v = std::getenv("BF_DEV_BOSS_CAM");
    return v && *v == '1';
  }();
  if (!on) return false;
  uint8_t phase;
  {
    std::lock_guard lock(c.mutex);
    if (Now() - c.heard_at > 5.0) return false;
    phase = c.st.phase;
  }
  if (phase < kAwaken || phase > kLost) return false;
  // Five views, 9 s each (BF_DEV_BOSS_VIEW=n holds view n): from the US deck's bow toward it; from the sea beside
  // it, close; high over the US carrier with both decks and the tree in the picture; from the Japanese deck up at the
  // tree and its storm; low over the sea by the Japanese carrier's hull (a wave's hit, the gingerbread men's climb).
  static const float views[5][6] = {
      {-601.0f, 236.0f, -16.0f, -440.0f, 300.0f, -300.0f},
      {-262.0f, 250.0f, -196.0f, -440.0f, 300.0f, -300.0f},
      {-760.0f, 380.0f, 180.0f, -330.0f, 250.0f, -440.0f},
      {-200.0f, 238.0f, -600.0f, -440.0f, 400.0f, -300.0f},
      {-110.0f, 232.0f, -560.0f, -183.0f, 222.0f, -634.0f},
  };
  static const int hold = [] {
    const char* h = std::getenv("BF_DEV_BOSS_VIEW");
    return h && *h >= '1' && *h <= '5' ? *h - '1' : -1;
  }();
  // (D601: BF_DEV_BOSS_EYE="x,y,z,tx,ty,tz" a view of a test's own, for close looks at the textures.)
  static const std::array<float, 7> eye = [] {
    std::array<float, 7> e{};
    if (const char* v = std::getenv("BF_DEV_BOSS_EYE"))
      e[6] = std::sscanf(v, "%f,%f,%f,%f,%f,%f", &e[0], &e[1], &e[2], &e[3], &e[4], &e[5]) == 6 ? 1.0f : 0.0f;
    return e;
  }();
  if (eye[6] > 0.5f) {
    std::copy(eye.begin(), eye.begin() + 3, from);
    std::copy(eye.begin() + 3, eye.begin() + 6, to);
    return true;
  }
  const int v = hold >= 0 ? hold : int(std::fmod(Now() / 9.0, 5.0));
  std::copy(views[v], views[v] + 3, from);
  std::copy(views[v] + 3, views[v] + 6, to);
  static int said = -1;
  if (said != v) {
    said = v;
    REXLOG_INFO("BF xmas boss: the test camera's view {}", v + 1);
  }
  return true;
#else
  (void)from, (void)to;
  return false;
#endif
}

void ClientLeft() {
  std::lock_guard lock(c.mutex);
  if (c.heard_at > -1e8) REXLOG_INFO("BF xmas boss: left the server: the boss mode's state dropped");
  Forget();
  c.said_phase = 0xFF;
}

namespace {

// ---------------------------------------------------------------------------------------------------------------
// The sounds: recordings (bf/data/christmas/sounds, xmas_sfx.h), each made here (sines, noise, two formant filters)
// when its file is missing; mixed on the Game sound device.

constexpr int kRate = 48000;

struct Sound {
  std::vector<float> pcm;  // mono
};
enum SoundId {
  kSndRoar, kSndLaugh, kSndBoom, kSndSplash, kSndChime, kSndWhoosh, kSndClink, kSndGroan,
  // The three stage fight's:
  kSndThunder, kSndCrack, kSndRush, kSndCrash, kSndScreech, kSndCackle, kSndChoir, kSndShatter, kSndCrumble, kSndGong,
  kSndRumble, kSndBuzz, kSndHiss, kSndClank, kSndVolley, kSndWind, kSndDrips,
  // The hit marker's (12 Dec 2026): a knock on the bark, a higher one on the face, a dull one on the hardened shell.
  kSndKnock, kSndKnockHigh, kSndKnockDull,
  // The countdowns' tick (13 Dec 2026: was the wrench's clink).
  kSndTick, kSndCount
};

float Noise(std::mt19937& r) { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(r); }

// A two-pole resonator (a formant, a band).
struct Reso {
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

// An echo of a giant's size: three repeats a quarter second apart.
void Echo(std::vector<float>& v, float delay, float gain) {
  const size_t d = size_t(delay * kRate);
  v.resize(v.size() + d * 3, 0.0f);
  for (size_t i = d; i < v.size(); ++i) v[i] += v[i - d] * gain;
}

Sound MakeRoar(float seconds, float f_from, float f_to, uint32_t seed) {
  Sound s;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(seed);
  LowPass lp, lp2;
  Reso f1, f2;
  f1.Set(320.0f, 160.0f), f2.Set(720.0f, 220.0f);
  float ph = 0, sub = 0;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate, u = t / seconds;
    const float env = std::min(1.0f, t / 0.22f) * std::pow(std::max(0.0f, 1.0f - u), 0.7f);
    const float f0 = f_from + (f_to - f_from) * u + 4.0f * std::sin(2 * kPi * 5.5f * t);
    ph += f0 / kRate, ph -= std::floor(ph);
    sub += 0.5f * f0 / kRate, sub -= std::floor(sub);
    const float rattle = 0.6f + 0.4f * std::sin(2 * kPi * 23.0f * t + 0.6f * Noise(r));
    const float saw = (2.0f * ph - 1.0f) * rattle;
    const float voice = f1(saw) * 2.2f + f2(saw) * 1.4f;
    const float breath = lp(Noise(r), 1400.0f - 900.0f * u) * 1.6f;
    const float rumble = std::sin(2 * kPi * sub) * 0.7f + lp2(Noise(r), 90.0f) * 3.0f;
    s.pcm[i] = std::tanh((voice + breath + rumble) * env * 1.6f);
  }
  Echo(s.pcm, 0.27f, 0.3f);
  Normalise(s.pcm, 0.95f);
  return s;
}

Sound MakeLaugh() {
  // "HO HO HO ... HOOO": a deep voice (a pulse train at 70 Hz through the "o" vowel's formants), each syllable begun
  // with an "h" of breath, then a long falling one.
  Sound s;
  std::mt19937 r(7);
  const float syl[5][3] = {{0.00f, 0.42f, 78.0f}, {0.60f, 0.42f, 73.0f}, {1.20f, 0.42f, 69.0f}, {1.95f, 0.42f, 74.0f},
                           {2.55f, 1.30f, 70.0f}};
  const size_t n = size_t(4.2f * kRate);
  s.pcm.assign(n, 0.0f);
  for (const auto& y : syl) {
    Reso f1, f2, f3;
    f1.Set(430.0f, 90.0f), f2.Set(780.0f, 120.0f), f3.Set(2500.0f, 300.0f);
    float ph = 0;
    const size_t from = size_t(y[0] * kRate), len = size_t(y[1] * kRate);
    for (size_t i = 0; i < len && from + i < n; ++i) {
      const float t = float(i) / kRate, u = t / y[1];
      const float f0 = y[2] * (1.0f - (y[1] > 1.0f ? 0.25f : 0.08f) * u) * (1.0f + 0.01f * std::sin(2 * kPi * 6.0f * t));
      ph += f0 / kRate;
      float pulse = 0.0f;
      if (ph >= 1.0f) ph -= 1.0f, pulse = 1.0f;
      const float h = t < 0.07f ? Noise(r) * (1.0f - t / 0.07f) * 0.35f : 0.0f;
      const float env = std::min(1.0f, t / 0.05f) * std::pow(std::max(0.0f, 1.0f - u), 0.6f);
      const float x = pulse * 6.0f + h;
      s.pcm[from + i] += (f1(x) * 1.6f + f2(x) * 1.0f + f3(x) * 0.25f) * env;
    }
  }
  Echo(s.pcm, 0.31f, 0.35f);
  for (float& x : s.pcm) x = std::tanh(x * 2.0f);
  Normalise(s.pcm, 0.9f);
  return s;
}

Sound MakeBoom(float seconds, float body, uint32_t seed) {
  Sound s;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(seed);
  LowPass lp;
  float ph = 0;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate, u = t / seconds;
    const float crack = lp(Noise(r), 2400.0f * std::exp(-t * 4.0f) + 120.0f) * std::exp(-t * 3.0f) * 1.8f;
    ph += (body + 30.0f * std::exp(-t * 6.0f)) / kRate;
    const float thump = std::sin(2 * kPi * ph) * std::exp(-t * 4.5f);
    s.pcm[i] = std::tanh((crack + thump) * 1.4f) * std::min(1.0f, (1.0f - u) * 6.0f);
  }
  Normalise(s.pcm, 0.95f);
  return s;
}

Sound MakeSplash() {
  Sound s;
  const float seconds = 2.8f;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(11);
  LowPass lo, hi;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    const float env = std::min(1.0f, t / 0.12f) * std::exp(-t * 1.3f);
    const float x = Noise(r);
    const float band = lo(x, 2600.0f) - hi(x, 220.0f);
    s.pcm[i] = band * env * 1.5f + std::sin(2 * kPi * 48.0f * t) * std::exp(-t * 3.0f) * 0.6f;
  }
  Normalise(s.pcm, 0.9f);
  return s;
}

Sound MakeChime() {
  Sound s;
  const size_t n = size_t(1.0f * kRate);
  s.pcm.assign(n, 0.0f);
  const float notes[3] = {1318.5f, 1568.0f, 2093.0f};
  std::mt19937 r(3);
  for (int k = 0; k < 3; ++k) {
    const size_t from = size_t(0.045f * float(k) * kRate);
    for (size_t i = from; i < n; ++i) {
      const float t = float(i - from) / kRate;
      const float e = std::exp(-t * 6.0f);
      s.pcm[i] += (std::sin(2 * kPi * notes[k] * t) + 0.3f * std::sin(2 * kPi * notes[k] * 2.76f * t)) * e * 0.4f;
    }
  }
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    s.pcm[i] += Noise(r) * std::exp(-t * 14.0f) * 0.15f;  // its sparkle
  }
  Normalise(s.pcm, 0.7f);
  return s;
}

Sound MakeWhoosh() {
  Sound s;
  const float seconds = 1.0f;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(5);
  Reso band;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate, u = t / seconds;
    if (i % 64 == 0) band.Set(300.0f + 1300.0f * std::sin(kPi * u), 400.0f);
    s.pcm[i] = band(Noise(r)) * std::sin(kPi * u) * 4.0f;
  }
  Normalise(s.pcm, 0.6f);
  return s;
}

Sound MakeClink() {
  Sound s;
  const size_t n = size_t(0.5f * kRate);
  s.pcm.resize(n);
  const float parts[4] = {2400.0f, 3720.0f, 5130.0f, 6890.0f};
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    float v = 0;
    for (int k = 0; k < 4; ++k) v += std::sin(2 * kPi * parts[k] * t) * std::exp(-t * (9.0f + 5.0f * k)) / float(k + 1);
    s.pcm[i] = v;
  }
  Normalise(s.pcm, 0.55f);
  return s;
}

// The hit marker's knock (12 Dec 2026): a short wooden tock, two damped modes and a click of noise.
Sound MakeKnock(float pitch, float damp, uint32_t seed) {
  Sound s;
  const size_t n = size_t(0.12f * kRate);
  s.pcm.resize(n);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    float v = std::sin(2 * kPi * pitch * t) * std::exp(-t * 45.0f * damp) +
              0.55f * std::sin(2 * kPi * pitch * 2.27f * t) * std::exp(-t * 80.0f * damp) +
              0.5f * noise(rng) * std::exp(-t * 400.0f);
    s.pcm[i] = v;
  }
  Normalise(s.pcm, 0.5f);
  return s;
}

// The three stage fight's sounds (10 Dec 2026), made here as the first ones are: thunder and lightning, the waves'
// rush and crash, the minions' cries and their ends, a stage's gong, the rise's rumble, a strike's charge, a fuse,
// the crews' repairs, the storm's ice; and two loops (the storm's wind, the drips off the tree).
float Ease(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
float Uni(std::mt19937& r) { return std::uniform_real_distribution<float>(0.0f, 1.0f)(r); }

Sound MakeThunder(float seconds, bool close, uint32_t seed) {
  Sound s;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(seed);
  LowPass lp1, lp2, lp3;
  float roll = 0.5f, target = 0.5f;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    if (i % 2400 == 0) target = 0.25f + 0.75f * Uni(r);  // its rolls: a new swell every 50 ms
    roll += (target - roll) * 0.0009f;
    const float env = std::min(1.0f, t / (close ? 0.02f : 0.35f)) * std::exp(-t * (close ? 0.85f : 0.6f));
    const float low = lp1(Noise(r), 130.0f) * 7.0f * roll;
    const float mid = lp2(Noise(r), 650.0f) * 1.6f * roll * std::exp(-t * 1.4f);
    const float crack = close ? Noise(r) * std::exp(-t * 16.0f) * 1.1f + lp3(Noise(r), 3200.0f) * std::exp(-t * 5.0f) * 0.9f : 0.0f;
    s.pcm[i] = std::tanh((low + mid) * env * 1.3f + crack);
  }
  Echo(s.pcm, 0.43f, 0.22f);
  Normalise(s.pcm, 0.95f);
  return s;
}

Sound MakeRush(float seconds) {
  Sound s;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(21);
  Reso band;
  LowPass lp;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate, u = t / seconds;
    if (i % 64 == 0) band.Set(220.0f + 1100.0f * u, 520.0f);
    const float env = std::pow(std::sin(kPi * std::min(1.0f, u * 1.15f)), 0.6f) * (0.35f + 0.65f * u);
    s.pcm[i] = (band(Noise(r)) * 3.2f + lp(Noise(r), 110.0f) * 5.0f * u) * env;
  }
  Normalise(s.pcm, 0.85f);
  return s;
}

Sound MakeCrash() {
  Sound s;
  const float seconds = 4.0f;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(23);
  LowPass lp, hiss_lo, sub;
  float ph = 0;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    ph += (42.0f + 25.0f * std::exp(-t * 5.0f)) / kRate;
    const float thump = std::sin(2 * kPi * ph) * std::exp(-t * 3.0f) * 1.2f;
    const float body = lp(Noise(r), 900.0f * std::exp(-t * 0.8f) + 150.0f) * std::exp(-t * 1.1f) * 3.0f;
    const float x = Noise(r);
    const float hiss = (x - hiss_lo(x, 1800.0f)) * std::min(1.0f, t / 0.3f) * std::exp(-t * 0.75f) * 0.9f;
    const float rumble = sub(Noise(r), 70.0f) * std::exp(-t * 0.9f) * 4.0f;
    s.pcm[i] = std::tanh(thump + body + hiss + rumble);
  }
  Normalise(s.pcm, 0.95f);
  return s;
}

Sound MakeScreech(uint32_t seed) {
  Sound s;
  const size_t n = size_t(0.9f * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(seed);
  const float starts[3] = {0.0f, 0.17f, 0.38f};
  for (float st : starts) {
    const float len = 0.11f + 0.04f * Uni(r), f0 = 4800.0f + 900.0f * Uni(r);
    float ph = 0;
    for (size_t i = 0; i < size_t(len * kRate); ++i) {
      const size_t k = size_t(st * kRate) + i;
      if (k >= n) break;
      const float t = float(i) / kRate, u = t / len;
      ph += (f0 * (1.0f - 0.45f * u) + 300.0f * std::sin(2 * kPi * 55.0f * t)) / kRate;
      s.pcm[k] += std::sin(2 * kPi * ph) * std::sin(kPi * u) * 0.7f;
    }
  }
  for (int p = 0; p < 6; ++p) {  // the glass of its body tinkling
    const float at = 0.05f + 0.7f * Uni(r), f = 3000.0f + 3500.0f * Uni(r);
    for (size_t i = 0; i < size_t(0.15f * kRate); ++i) {
      const size_t k = size_t(at * kRate) + i;
      if (k >= n) break;
      const float t = float(i) / kRate;
      s.pcm[k] += std::sin(2 * kPi * f * t) * std::exp(-t * 40.0f) * 0.25f;
    }
  }
  Normalise(s.pcm, 0.6f);
  return s;
}

Sound MakeCackle() {
  // "Hee hee hee": a small high voice (a pulse train at 300 Hz through the "ee" vowel's formants), crumbs under it.
  Sound s;
  const size_t n = size_t(1.1f * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(29);
  for (int k = 0; k < 4; ++k) {
    Reso f1, f2, f3;
    f1.Set(320.0f, 80.0f), f2.Set(2300.0f, 200.0f), f3.Set(3000.0f, 260.0f);
    const float st = 0.17f * float(k), len = 0.13f;
    float ph = 0;
    for (size_t i = 0; i < size_t(len * kRate); ++i) {
      const size_t at = size_t(st * kRate) + i;
      if (at >= n) break;
      const float t = float(i) / kRate, u = t / len;
      const float f0 = (330.0f - 12.0f * float(k)) * (1.0f - 0.12f * u);
      ph += f0 / kRate;
      float pulse = 0.0f;
      if (ph >= 1.0f) ph -= 1.0f, pulse = 1.0f;
      const float h = t < 0.025f ? Noise(r) * 0.3f : 0.0f;
      const float env = std::min(1.0f, t / 0.015f) * std::pow(1.0f - u, 0.5f);
      const float x = pulse * 5.0f + h;
      s.pcm[at] += (f1(x) * 1.2f + f2(x) * 1.0f + f3(x) * 0.6f) * env;
    }
  }
  for (float& x : s.pcm) x = std::tanh(x * 2.0f);
  Normalise(s.pcm, 0.7f);
  return s;
}

Sound MakeChoir() {
  // A low minor chord sung on "ah" by a few detuned voices, swelling and fading: the dark angels.
  Sound s;
  const float seconds = 3.8f;
  const size_t n = size_t(seconds * kRate);
  s.pcm.assign(n, 0.0f);
  const float notes[5] = {110.0f, 130.81f, 164.81f, 220.6f, 261.0f};
  for (int v = 0; v < 5; ++v) {
    Reso f1, f2, f3;
    f1.Set(700.0f, 110.0f), f2.Set(1150.0f, 140.0f), f3.Set(2700.0f, 300.0f);
    float ph = 0;
    for (size_t i = 0; i < n; ++i) {
      const float t = float(i) / kRate, u = t / seconds;
      const float f0 = notes[v] * (1.0f + 0.004f * std::sin(2 * kPi * (4.8f + 0.3f * float(v)) * t) + 0.002f * float(v - 2));
      ph += f0 / kRate;
      float pulse = 0.0f;
      if (ph >= 1.0f) ph -= 1.0f, pulse = 1.0f;
      const float env = Ease(0.0f, 0.3f, u) * (1.0f - Ease(0.7f, 1.0f, u));
      s.pcm[i] += (f1(pulse * 4.0f) * 1.3f + f2(pulse * 4.0f) * 0.8f + f3(pulse * 4.0f) * 0.25f) * env;
    }
  }
  Echo(s.pcm, 0.37f, 0.35f);
  for (float& x : s.pcm) x = std::tanh(x * 1.5f);
  Normalise(s.pcm, 0.75f);
  return s;
}

Sound MakeShatter(uint32_t seed) {
  Sound s;
  const size_t n = size_t(1.0f * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(seed);
  for (size_t i = 0; i < size_t(0.08f * kRate); ++i) s.pcm[i] += Noise(r) * std::exp(-float(i) / kRate * 45.0f);
  for (int p = 0; p < 28; ++p) {
    const float at = 0.5f * Uni(r) * Uni(r), f = 2400.0f + 5200.0f * Uni(r), d = 25.0f + 40.0f * Uni(r);
    for (size_t i = 0; i < size_t(0.2f * kRate); ++i) {
      const size_t k = size_t(at * kRate) + i;
      if (k >= n) break;
      const float t = float(i) / kRate;
      s.pcm[k] += std::sin(2 * kPi * f * t) * std::exp(-t * d) * 0.35f;
    }
  }
  Normalise(s.pcm, 0.75f);
  return s;
}

Sound MakeCrumble() {
  Sound s;
  const size_t n = size_t(0.7f * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(31);
  for (int b = 0; b < 9; ++b) {
    LowPass lp;
    const float at = 0.45f * Uni(r), d = 30.0f + 40.0f * Uni(r), cut = 900.0f + 1600.0f * Uni(r);
    for (size_t i = 0; i < size_t(0.12f * kRate); ++i) {
      const size_t k = size_t(at * kRate) + i;
      if (k >= n) break;
      const float t = float(i) / kRate;
      s.pcm[k] += lp(Noise(r), cut) * std::exp(-t * d) * 3.0f;
    }
  }
  Normalise(s.pcm, 0.8f);
  return s;
}

Sound MakeGong() {
  // A deep struck gong (its partials not in tune with each other), a slow beat, the strike's noise: a stage's change.
  Sound s;
  const float seconds = 5.0f;
  const size_t n = size_t(seconds * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(37);
  const float ratios[6] = {1.0f, 1.47f, 2.09f, 2.56f, 3.18f, 4.1f}, f0 = 58.0f;
  for (int k = 0; k < 6; ++k) {
    const float d = 0.5f + 0.35f * float(k), a = 1.0f / (1.0f + 0.5f * float(k));
    for (size_t i = 0; i < n; ++i) {
      const float t = float(i) / kRate;
      const float beat = 1.0f + 0.25f * std::sin(2 * kPi * (0.7f + 0.2f * float(k)) * t);
      s.pcm[i] += std::sin(2 * kPi * f0 * ratios[k] * t) * std::exp(-t * d) * a * beat;
    }
  }
  LowPass lp;
  for (size_t i = 0; i < size_t(0.3f * kRate); ++i) s.pcm[i] += lp(Noise(r), 1500.0f) * std::exp(-float(i) / kRate * 12.0f) * 2.0f;
  Echo(s.pcm, 0.41f, 0.3f);
  for (float& x : s.pcm) x = std::tanh(x * 1.2f);
  Normalise(s.pcm, 0.95f);
  return s;
}

Sound MakeRumble(float seconds) {
  // The sea heaving as the tree comes up through it: a deep rumble, water churning in bursts.
  Sound s;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(41);
  LowPass lo, churn_lo, churn_hi;
  float swell = 0.5f, target = 0.5f;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate, u = t / seconds;
    if (i % 4800 == 0) target = 0.3f + 0.7f * Uni(r);
    swell += (target - swell) * 0.0004f;
    const float env = Ease(0.0f, 0.15f, u) * (1.0f - Ease(0.75f, 1.0f, u));
    const float x = Noise(r);
    const float churn = (churn_lo(x, 900.0f) - churn_hi(x, 250.0f)) * swell * 2.2f;
    s.pcm[i] = std::tanh((lo(Noise(r), 70.0f) * 9.0f + churn) * env);
  }
  Normalise(s.pcm, 0.9f);
  return s;
}

Sound MakeBuzz() {
  // A strike's charge: an electric hum rising in pitch and strength, crackles thickening.
  Sound s;
  const float seconds = kBoltWarn;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(43);
  float ph = 0;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate, u = t / seconds;
    ph += (95.0f + 110.0f * u * u) / kRate, ph -= std::floor(ph);
    const float hum = (2.0f * ph - 1.0f) * (0.2f + 0.6f * u);
    const float crackle = Uni(r) < 0.002f + 0.02f * u * u ? Noise(r) * 1.5f : 0.0f;
    s.pcm[i] = std::tanh(hum + crackle) * Ease(0.0f, 0.1f, u);
  }
  Normalise(s.pcm, 0.6f);
  return s;
}

Sound MakeHiss() {
  Sound s;
  const size_t n = size_t(1.2f * kRate);
  s.pcm.resize(n);
  std::mt19937 r(47);
  LowPass lo;
  float flutter = 1.0f;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    if (i % 480 == 0) flutter = 0.5f + Uni(r);
    const float x = Noise(r);
    s.pcm[i] = (x - lo(x, 3000.0f)) * flutter * std::min(1.0f, t / 0.05f) * std::min(1.0f, (1.2f - t) * 4.0f);
  }
  Normalise(s.pcm, 0.45f);
  return s;
}

Sound MakeClank() {
  // The crews' repairs: three hammer blows on steel.
  Sound s;
  const size_t n = size_t(1.3f * kRate);
  s.pcm.assign(n, 0.0f);
  const float parts[4] = {930.0f, 1660.0f, 2710.0f, 3940.0f};
  for (int hit = 0; hit < 3; ++hit) {
    const size_t from = size_t(0.33f * float(hit) * kRate);
    for (size_t i = from; i < n; ++i) {
      const float t = float(i - from) / kRate;
      float v = 0;
      for (int k = 0; k < 4; ++k) v += std::sin(2 * kPi * parts[k] * (1.0f + 0.02f * float(hit)) * t) * std::exp(-t * (14.0f + 6.0f * k)) / float(k + 1);
      s.pcm[i] += v + (t < 0.004f ? 0.6f : 0.0f);
    }
  }
  Normalise(s.pcm, 0.55f);
  return s;
}

Sound MakeVolley() {
  // Ice shards leaving the storm: a falling whistle through a cold wind, a scatter of tinkles.
  Sound s;
  const float seconds = 1.6f;
  const size_t n = size_t(seconds * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(53);
  Reso band;
  float ph = 0;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate, u = t / seconds;
    if (i % 64 == 0) band.Set(1800.0f - 900.0f * u, 300.0f);
    ph += (2600.0f - 1500.0f * u) / kRate;
    const float env = std::sin(kPi * u);
    s.pcm[i] = (std::sin(2 * kPi * ph) * 0.25f + band(Noise(r)) * 2.5f) * env;
  }
  for (int p = 0; p < 10; ++p) {
    const float at = 0.2f + 1.2f * Uni(r), f = 3500.0f + 3000.0f * Uni(r);
    for (size_t i = 0; i < size_t(0.12f * kRate); ++i) {
      const size_t k = size_t(at * kRate) + i;
      if (k >= n) break;
      s.pcm[k] += std::sin(2 * kPi * f * float(i) / kRate) * std::exp(-float(i) / kRate * 45.0f) * 0.3f;
    }
  }
  Normalise(s.pcm, 0.65f);
  return s;
}

// A loop: made a little longer and its end crossfaded into its start, so it runs on without a seam.
void Seamless(std::vector<float>& v, float fade) {
  const size_t f = size_t(fade * kRate);
  if (v.size() <= f * 2) return;
  const size_t keep = v.size() - f;
  for (size_t i = 0; i < f; ++i) {
    const float a = float(i) / float(f);
    v[i] = v[i] * a + v[keep + i] * (1.0f - a);
  }
  v.resize(keep);
}

Sound MakeWind() {
  // The storm's wind: bands of noise moving slowly, gusts, a howl now and then.
  Sound s;
  const float seconds = 9.0f;
  const size_t n = size_t(seconds * kRate);
  s.pcm.resize(n);
  std::mt19937 r(59);
  Reso a, b;
  LowPass lo;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    if (i % 64 == 0) {
      a.Set(380.0f + 220.0f * std::sin(2 * kPi * 0.11f * t) + 90.0f * std::sin(2 * kPi * 0.37f * t), 160.0f);
      b.Set(900.0f + 400.0f * std::sin(2 * kPi * 0.07f * t + 1.0f), 260.0f);
    }
    const float gust = 0.55f + 0.45f * std::sin(2 * kPi * 0.13f * t) * std::sin(2 * kPi * 0.31f * t + 0.5f);
    const float x = Noise(r);
    s.pcm[i] = (a(x) * 2.4f + b(x) * 1.2f + lo(x, 140.0f) * 3.0f) * gust;
  }
  Seamless(s.pcm, 1.0f);
  Normalise(s.pcm, 0.7f);
  return s;
}

Sound MakeDrips() {
  // Water off the tree: drops into the sea (little plinks falling in pitch) over a soft patter.
  Sound s;
  const float seconds = 7.0f;
  const size_t n = size_t(seconds * kRate);
  s.pcm.assign(n, 0.0f);
  std::mt19937 r(61);
  LowPass lo, hi;
  for (size_t i = 0; i < n; ++i) {
    const float x = Noise(r);
    s.pcm[i] = (lo(x, 5000.0f) - hi(x, 1200.0f)) * 0.12f;
  }
  for (int d = 0; d < 90; ++d) {
    const float at = (seconds - 0.3f) * Uni(r), f = 900.0f + 1800.0f * Uni(r), g = 0.3f + 0.7f * Uni(r);
    float ph = 0;
    for (size_t i = 0; i < size_t(0.09f * kRate); ++i) {
      const size_t k = size_t(at * kRate) + i;
      if (k >= n) break;
      const float t = float(i) / kRate;
      ph += f * (1.0f + 6.0f * t) / kRate;
      s.pcm[k] += std::sin(2 * kPi * ph) * std::exp(-t * 55.0f) * g;
    }
  }
  Seamless(s.pcm, 0.8f);
  Normalise(s.pcm, 0.6f);
  return s;
}

struct Voice {
  std::shared_ptr<const Sound> sound;
  size_t at = 0;
  float gain_l = 1, gain_r = 1;
};
// A loop's voice: its gain eased toward its target as the mix runs (no clicks).
struct LoopVoice {
  std::shared_ptr<const Sound> sound;
  size_t at = 0;
  float gain = 0.0f, target = 0.0f;
};

struct Mixer {
  std::mutex mutex;
  std::array<std::shared_ptr<const Sound>, kSndCount> sounds;
  std::vector<Voice> voices;
  std::array<LoopVoice, 2> loops;  // 0 the storm's wind, 1 the drips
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
      for (LoopVoice& l : g_mix.loops) {
        if (!l.sound || l.sound->pcm.empty() || (l.gain <= 0.0005f && l.target <= 0.0f)) continue;
        const std::vector<float>& p = l.sound->pcm;
        for (int i = 0; i < frames; ++i) {
          l.gain += (l.target - l.gain) * 0.00012f;
          const float x = p[l.at] * l.gain * 0.7071f;
          buffer[i * 2] += x, buffer[i * 2 + 1] += x;
          if (++l.at >= p.size()) l.at = 0;
        }
      }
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
    {"tree_roar", 0.95f},  {"tree_laugh", 0.9f},  {"giant_boom", 0.95f}, {"splash", 0.9f},       {"chime", 0.7f},
    {"whoosh", 0.6f},      {"wrench", 0.55f},     {"tree_groan", 0.9f},  {"thunder", 0.95f},     {"thunder_crack", 0.95f},
    {"wave_rush", 0.85f},  {"wave_crash", 0.95f}, {"bat_screech", 0.6f}, {"cackle", 0.7f},       {"choir", 0.75f},
    {"shatter", 0.75f},    {"crumble", 0.8f},     {"gong", 0.95f},       {"rumble", 0.9f},       {"buzz", 0.6f},
    {"fuse", 0.45f},       {"clank", 0.55f},      {"ice_volley", 0.65f}, {"storm_wind", 0.7f},   {"drips", 0.6f},
    {"knock", 0.5f},       {"knock_high", 0.5f},  {"knock_dull", 0.5f},  {"tick", 0.55f}};

Sound MakeSound(int id) {
  Sound s;
  if (xmas_sfx::Load(kRecorded[id].name, kRecorded[id].peak, s.pcm)) return s;
  switch (id) {
    case kSndRoar: s = MakeRoar(3.4f, 78.0f, 46.0f, 1); break;
    case kSndLaugh: s = MakeLaugh(); break;
    case kSndBoom: s = MakeBoom(1.6f, 52.0f, 2); break;
    case kSndSplash: s = MakeSplash(); break;
    case kSndChime: s = MakeChime(); break;
    case kSndWhoosh: s = MakeWhoosh(); break;
    case kSndClink: s = MakeClink(); break;
    case kSndGroan: s = MakeRoar(1.8f, 120.0f, 64.0f, 9); break;
    case kSndThunder: s = MakeThunder(6.0f, false, 67); break;
    case kSndCrack: s = MakeThunder(3.5f, true, 71); break;
    case kSndRush: s = MakeRush(6.0f); break;
    case kSndCrash: s = MakeCrash(); break;
    case kSndScreech: s = MakeScreech(73); break;
    case kSndCackle: s = MakeCackle(); break;
    case kSndChoir: s = MakeChoir(); break;
    case kSndShatter: s = MakeShatter(79); break;
    case kSndCrumble: s = MakeCrumble(); break;
    case kSndGong: s = MakeGong(); break;
    case kSndRumble: s = MakeRumble(14.0f); break;
    case kSndBuzz: s = MakeBuzz(); break;
    case kSndHiss: s = MakeHiss(); break;
    case kSndClank: s = MakeClank(); break;
    case kSndVolley: s = MakeVolley(); break;
    case kSndWind: s = MakeWind(); break;
    case kSndDrips: s = MakeDrips(); break;
    case kSndKnock: s = MakeKnock(420.0f, 1.0f, 83); break;
    case kSndKnockHigh: s = MakeKnock(760.0f, 1.0f, 89); break;
    case kSndKnockDull: s = MakeKnock(260.0f, 2.2f, 97); break;
    case kSndTick: s = MakeClink(); break;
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

float EffectsVolume() {
  return float(std::clamp(REXCVAR_GET(bf_master_volume), 0.0, 100.0) / 100.0 *
               std::clamp(REXCVAR_GET(bf_effects_volume), 0.0, 100.0) / 100.0);
}

// The sound device's stream, opened on the first sound (the lock held; let go while opening: its callback takes it).
bool OpenStream(std::unique_lock<std::mutex>& lock) {
  if (g_mix.stream) return true;
  if (g_mix.no_device) return false;
  const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kRate};
  lock.unlock();
  SDL_AudioStream* stream = audio_devices::OpenStream(audio_devices::Role::kGame, spec, Mix, nullptr,
                                                      "the Christmas boss's sounds");
  lock.lock();
  if (!stream) {
    g_mix.no_device = true;
    REXLOG_WARN("BF xmas boss: no sound device for its sounds ({}): silent", SDL_GetError());
    return false;
  }
  if (g_mix.stream) {
    lock.unlock();
    audio_devices::CloseStream(stream);
    lock.lock();
  } else {
    g_mix.stream = stream;
  }
  return true;
}

// The tree's own voice and what happens to a carrier carry over the whole fight (both decks stand 370 to 420 m from
// the tree, 760 m from each other): heard full within 300 m, as before.
constexpr float kBigReach = 2400.0f;

// A sound from a place in the world (null: from everywhere at once: the announcer's cues), as loud as `gain` close by,
// quieter further and not heard past `reach` (xmas_sfx::Falloff: the tree's own voice carries over the whole fight,
// a present shot down or an ornament broken only round it), to the left or right as it is from the camera.
void Play(int id, const float* at, float gain, float reach = kBigReach) {
  const float vol = EffectsVolume();
  if (vol <= 0.0f || gain <= 0.0f) return;
  float l = gain, r = gain;
  float cam[3], right[3], back[3];
  if (at && comms::Camera(cam, right, back)) {
    const float d[3] = {at[0] - cam[0], at[1] - cam[1], at[2] - cam[2]};
    const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float fall = xmas_sfx::Falloff(dist, reach, 60.0f, 840.0f);
    if (xmas_sfx::LogSounds()) REXLOG_INFO("BF xmas boss: sound {} {:.0f} m off (reach {:.0f}): {:.3f}", id, dist, reach, fall);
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
  if (!OpenStream(lock)) return;
  if (g_mix.voices.size() < 32) g_mix.voices.push_back({sound, 0, l, r});
}

// A loop's level now (0 silent): eased to it in the mix.
void SetLoop(int which, int id, float target) {
  std::unique_lock lock(g_mix.mutex);
  LoopVoice& l = g_mix.loops[which];
  if (target <= 0.0f && l.gain <= 0.0005f) {
    l.target = 0.0f;
    return;
  }
  g_mix.volume = EffectsVolume();
  if (!l.sound) l.sound = Made(id);
  l.target = std::clamp(target, 0.0f, 1.0f);
  if (target > 0.0f) {
    g_mix.last_sound = Now();
    OpenStream(lock);
  }
}

// The stream let go once the mode has been gone a while and nothing sounds.
void SoundIdle(bool mode_on) {
  if (!mode_on) SetLoop(0, kSndWind, 0.0f), SetLoop(1, kSndDrips, 0.0f);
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

// How far it has risen, by the phase and the time in it (the server's own sums).
float Rise(const State& s, float phase_time) {
  switch (s.phase) {
    case kAwaken: return std::clamp(phase_time / kBossRiseSeconds, 0.0f, 1.0f);
    case kFight: return 1.0f;
    case kSaved: return std::max(0.0f, 1.0f - std::max(0.0f, phase_time - 4.0f) / 6.0f);
    case kLost: return std::max(0.0f, 1.0f - std::max(0.0f, phase_time - 3.0f) / 9.0f);
    default: return 0.0f;
  }
}

struct Banner {
  std::string title, line;
  ImU32 colour = IM_COL32(240, 238, 228, 255);
  double from = -1e9, until = -1e9;
};

class Overlay final : public rex::ui::ImGuiDialog {
 public:
  explicit Overlay(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    const double now = Now();
    frame_dt_ = std::clamp(io.DeltaTime, 0.001f, 0.1f);
    State s;
    std::vector<Event> events;
    double age = 0.0;
    float hurt = 0.0f;
    {
      std::lock_guard lock(c.mutex);
      age = now - c.heard_at;
      if (age > 5.0 && c.heard_at > -1e8) {
        REXLOG_INFO("BF xmas boss: no state for 5 s: the boss mode's look gone");
        Forget();
      }
      s = c.st;
      events.swap(c.fresh);
      hurt = c.hurt * float(std::max(0.0, 1.0 - (now - c.hurt_at) / 0.25));
    }
    // The game has no draw: its end of round screen names the team whose tickets it counted last as the winner (run
    // xb3). After the saved ending, a ribbon over it says the round was a draw.
    if (s.phase == kSaved && age < 5.0) saved_at_ = now;
    if (s.phase == kLost && s.ending == 4 && age < 5.0) ruined_at_ = now;  // (the time ran out: the tree won)
    if (InMatch() && std::strcmp(diagnostics::SceneName(), "end of round") == 0) {
      if (now - saved_at_ < 40.0) DrawRibbon(io, false);
      else if (now - ruined_at_ < 40.0) DrawRibbon(io, true);
    }
    const bool live = age < 5.0 && s.phase != kOff;
    native_x_renderer::SetBossRound(live);  // D610: the boss round's own sunny sky and light snow
    if (live) Preload();
    const bool fight_on = live && s.phase >= kAwaken && s.phase <= kLost;
    // The fight owns the top of the HUD (TekRantGaming, 10 Dec 2026: the game's ticket bars and flag row hidden and
    // our bars moved up into their place). The flag row is skipped by the hook at this file's end; the ticket bars are
    // clips of the game's Flash HUD movie (_root.fCap.home and .away, drawn by their own script), emptied each time the
    // player enters the playing scene: the HUD movie has them again after every deploy screen (13 Dec 2026: emptied
    // once a fight, they came back with the first respawn, run u0boss), and a second time a moment later in case the
    // movie was not yet there.
    g_hud_owned = fight_on;
    const bool playing = InMatch() && std::strcmp(diagnostics::SceneName(), "playing") == 0;
    if (!fight_on || !playing) {
      bars_emptied_ = 0;
    } else if (bars_emptied_ < 2 && now - bars_since_ > (bars_emptied_ ? 1.5 : 0.0)) {
      if (bars_emptied_ == 0) bars_since_ = now;
      ++bars_emptied_;
      FlashCall("unload:_root.fCap.home");
      FlashCall("unload:_root.fCap.away");
      if (bars_emptied_ == 1) REXLOG_INFO("BF xmas boss: the fight's HUD: the game's ticket bars and flag row hidden");
    }
    SoundIdle(live);
    if (!live) {
      if (drawn_) native_x_renderer::SetBoss(native_x_renderer::BossScene{}), drawn_ = false;
      return;
    }
    const float dt = float(std::clamp(age, 0.0, 0.5));  // (the time since the message: its clocks run on)
    const float phase_time = s.phase_time + dt;
    // The player's own carrier (0 the US one, 1 the Japanese one; -1 not known).
    const int team = comms::Team();
    const bool swapped = (s.flags & 4) != 0;
    own_ = team == 1 ? (swapped ? 1 : 0) : team == 2 ? (swapped ? 0 : 1) : -1;
    float cam[3] = {}, right[3] = {}, back[3] = {};
    const bool have_cam = comms::Camera(cam, right, back);

    Effects(s, events, now, have_cam ? cam : nullptr);
    Scene(s, phase_time, dt, hurt, now, fight_on, have_cam ? cam : nullptr);

    // The HUD: only in the match itself (not on its menus, the launcher, a loading screen).
    if (!InMatch() || LauncherShowing() || std::strcmp(diagnostics::SceneName(), "playing") != 0) return;
    // Nor while the player is dead: the game's own score screen before the deploy screen counts as "playing" (run
    // b6: the awakening's banner and the bars over its "SCORES!" page). Alive: on foot or in a seat (as
    // game_menu.cpp tells the deploy screen); a moment's gap is let through.
    if (LocalOnFoot() || LocalSeatedNow()) {
      // (A send back's death seen as a gap in this: the score and deploy screens between are not always "playing".)
      if (stay_sent_pending_ > 0.0 && now - alive_at_ > 1.0) stay_sent_dead_ = true;
      alive_at_ = now;
      if (have_cam) std::copy(cam, cam + 3, alive_cam_), alive_cam_at_ = now;
    }
    // D427: the "stay on your carrier" line's turns, each round (see Hud): a new round lets them be shown again; a send
    // back waits for the death it brings before its banner (shown once the player is on the deck again).
    if (s.phase == kOff || s.phase == kMatch) stay_start_shown_ = stay_sent_shown_ = false, stay_sent_pending_ = -1e9;
    if (stay_sent_pending_ > 0.0) {
      if (now - stay_sent_pending_ > 30.0) stay_sent_pending_ = -1e9, stay_sent_dead_ = false;
      else if (!(LocalOnFoot() || LocalSeatedNow())) stay_sent_dead_ = true;
    }
    if (now - alive_at_ > 0.6) return;
    Hud(io, s, phase_time, now, have_cam ? cam : nullptr);
  }

 private:
  // ---- the events' sounds, shakes, pop ups and banners
  void Effects(const State& s, const std::vector<Event>& events, double now, const float* cam) {
    for (const Event& e : events) {
      const int carrier = int(e.team) - 1;  // (-1: none)
      const bool mine = carrier >= 0 && carrier == own_;
      switch (e.type) {
        case kEvRoar:
          Play(kSndRoar, e.pos, 1.0f);
          native_x_renderer::BossQuake(0.75f, 2.6f);
          break;
        case kEvThrow:
          Play(kSndWhoosh, e.pos, 0.6f, 900.0f);
          break;
        case kEvShotDown:
          Play(kSndChime, e.pos, 1.0f, 500.0f);
          break;
        case kEvImpact:
          Play(kSndBoom, e.pos, 1.0f, 1200.0f);
          if (mine) native_x_renderer::BossQuake(0.45f, 0.9f);
          break;
        case kEvWaveHit:
          Play(kSndCrash, e.pos, 1.0f, 1500.0f);
          Spot(e.pos, now, 50.0f, kSpotPlume);
          if (mine) native_x_renderer::BossQuake(1.0f, 2.2f);
          if (mine) Show(TR("YOUR CARRIER IS HIT"), TR("The wave struck: break the next one before it rolls"),
                         IM_COL32(236, 90, 70, 255), now, 3.0);
          break;
        case kEvStagger:
          Play(kSndGroan, e.pos, 1.0f);
          Show(TR("THE WAVE IS BROKEN"), TR("The tree staggers: keep shooting"), IM_COL32(150, 220, 255, 255), now, 2.5);
          break;
        case kEvRage:
          Show(TR("THE TREE RAGES"), TR("It throws faster now: shoot its presents down"), IM_COL32(236, 80, 60, 255),
               now, 3.5);
          break;
        case kEvDeath:
          Play(kSndRoar, e.pos, 1.0f);
          Play(kSndBoom, e.pos, 1.0f);
          Play(kSndRumble, e.pos, 1.0f);
          native_x_renderer::BossQuake(1.0f, 3.5f);
          break;
        case kEvLaugh:
          Play(kSndLaugh, e.pos, 1.0f);
          break;
        case kEvCarrierSunk:
          Play(kSndBoom, e.pos, 1.0f);
          Play(kSndCrash, e.pos, 1.0f);
          if (mine) native_x_renderer::BossQuake(1.0f, 3.0f);
          break;
        case kEvWrench:
          if (carrier >= 0) {
            pops_.push_back({carrier, now});
            if (mine) Play(kSndClink, nullptr, 0.8f);
          }
          break;
        case kEvRedeploy:
          // A soldier sent back to its deck: when it was this player (the camera where it was: D427, within 6 m, not
          // 40, which told everyone near a teammate sent back), once a round; its banner waits for the player's death
          // and its spawn on the deck (Hud), the banner's 3 s having passed on the score screen before.
          // (Measured from where the camera last was while this player was alive: the death the send back brings can
          // move the camera before the event is read.)
          if (carrier >= 0 && mine && !stay_sent_shown_ && alive_cam_at_ > 0.0 && now - alive_cam_at_ < 3.0) {
            const float d = std::hypot(alive_cam_[0] - e.pos[0], alive_cam_[2] - e.pos[2]);
            if (d < 8.0f) stay_sent_pending_ = now, stay_sent_dead_ = false;
            REXLOG_INFO("BF xmas boss: a soldier of this carrier sent back {:.1f} m from this player's camera{}", d,
                        d < 8.0f ? ": this player" : "");
          }
          break;
        case kEvStage:
          Play(kSndGong, nullptr, 1.0f);
          Play(kSndRoar, e.pos, 1.0f);
          native_x_renderer::BossQuake(0.8f, 3.0f);
          if (e.team == 2) {
            Show(TR("THE TIDE TURNS"), TR("Waves now roll at both carriers: shoot the tree while it charges to break them"),
                 IM_COL32(120, 210, 255, 255), now, 6.0);
          } else if (e.team == 3) {
            Show(TR("THE STORM BREAKS"),
                 TR("Shoot down its ice and its angels, and clear the decks where lightning is marked"),
                 IM_COL32(190, 150, 255, 255), now, 6.0);
          }
          break;
        case kEvBoltMark:
          marks_.push_back({{e.pos[0], e.pos[1], e.pos[2]}, now, carrier});
          Play(kSndBuzz, e.pos, mine ? 1.0f : 0.6f, 400.0f);
          break;
        case kEvBolt:
          strikes_.push_back({{e.pos[0], e.pos[1], e.pos[2]}, now, uint32_t(e.id) * 2654435761u + 17u, carrier});
          Play(kSndCrack, e.pos, 1.0f, 1500.0f);
          Play(kSndThunder, nullptr, 0.5f);
          Flash(now, 1.0f);
          if (mine) native_x_renderer::BossQuake(0.55f, 1.2f);
          break;
        case kEvMinionDown: {
          const int kind = int(e.team) - 1;
          Play(kind == kGinger ? kSndCrumble : kSndShatter, e.pos, 1.0f, 500.0f);
          if (kind == kAngel) Play(kSndBoom, e.pos, 0.5f, 800.0f);
          Spot(e.pos, now, kind == kAngel ? 26.0f : 14.0f, kind == kGinger ? kSpotGlowGold : kSpotGlowIce);
          break;
        }
        case kEvMinionBoom:
          Play(kSndBoom, e.pos, 1.0f, 800.0f);
          Spot(e.pos, now, 22.0f, kSpotGlowRed);
          if (mine) native_x_renderer::BossQuake(0.4f, 0.8f);
          break;
        case kEvSwarm: {
          const int kind = int(e.team) - 1;
          Play(kind == kBat ? kSndScreech : kind == kGinger ? kSndCackle : kSndChoir, e.pos, 1.0f, 1200.0f);
          break;
        }
        case kEvRepair:
          if (mine) {
            Play(kSndClank, nullptr, 0.8f);
            toast_ = TR("YOUR CREWS PATCHED THE CARRIER"), toast_until_ = now + 4.0;
          }
          break;
        case kEvWaveCharge:
          Play(kSndBoom, e.pos, 0.9f, 1500.0f);
          Play(kSndRush, e.pos, 1.0f, 1500.0f);
          native_x_renderer::BossQuake(0.35f, 1.5f);
          Spot(e.pos, now, 160.0f, kSpotRing);
          Spot(e.pos, now, 55.0f, kSpotPlume);
          break;
        case kEvShardVolley:
          Play(kSndVolley, e.pos, 1.0f, 1200.0f);
          break;
        default:
          break;
      }
    }
    // The phase's own banners, once each.
    if (s.phase != banner_phase_) {
      banner_phase_ = s.phase;
      if (s.phase == kMatch) {
        Show(TR("CHRISTMAS ON WAKE ISLAND"), TR("Take flags to earn wrenches: each one strengthens your carrier for later"),
             IM_COL32(240, 238, 228, 255), now, 7.0);
      } else if (s.phase == kAwaken) {
        Play(kSndRumble, kBossAt, 1.0f);
        Show(TR("THE TREE AWAKENS"), TR("Everyone to their carrier! Defend it and bring the tree down together"),
             IM_COL32(150, 230, 140, 255), now, 9.0);
      } else if (s.phase == kSaved) {
        Show(TR("YOU SAVED CHRISTMAS"), TR("The tree is beaten. Both teams share the win: the round is a draw"),
             IM_COL32(255, 214, 90, 255), now, 12.0);
      } else if (s.phase == kLost && s.ending == 4) {
        Show(TR("CHRISTMAS IS RUINED"), TR("The time ran out and the tree still stands. It wins: everyone loses"),
             IM_COL32(236, 80, 60, 255), now, 14.0);
      } else if (s.phase == kLost) {
        const std::string line = s.ending == 2 ? TR("The Japanese carrier sank. The US team wins")
                                               : TR("The US carrier sank. The Japanese team wins");
        Show(TR("CHRISTMAS IS LOST"), line, IM_COL32(236, 80, 60, 255), now, 14.0);
      }
    }
    // The fight's clock (kFightLimit): a warning at two minutes and at one, a tick each of the last ten seconds.
    if (s.phase == kFight) {
      const float left = kFightLimit - s.fight_time;
      if (clock_left_ > 120.0f && left <= 120.0f) {
        Play(kSndGong, nullptr, 0.8f);
        Show(TR("TWO MINUTES LEFT"), TR("Bring the tree down before the time runs out, or Christmas is ruined"),
             IM_COL32(255, 200, 90, 255), now, 4.0);
      } else if (clock_left_ > 60.0f && left <= 60.0f) {
        Play(kSndGong, nullptr, 1.0f);
        Show(TR("ONE MINUTE LEFT"), TR("Everything on the tree!"), IM_COL32(255, 120, 80, 255), now, 4.0);
      } else if (left <= 10.0f && left > 0.0f && std::ceil(clock_left_) != std::ceil(left)) {
        Play(kSndTick, nullptr, 1.0f);
      }
      clock_left_ = left;
    } else {
      clock_left_ = 1e9f;
    }
  }

  void Show(const std::string& title, const std::string& line, ImU32 colour, double now, double seconds) {
    banner_ = {title, line, colour, now, now + seconds};
  }
  enum SpotKind { kSpotPlume, kSpotRing, kSpotGlowIce, kSpotGlowGold, kSpotGlowRed };
  void Spot(const float* pos, double now, float size, int kind) {
    if (spots_.size() < 48) spots_.push_back({{pos[0], pos[1], pos[2]}, now, size, kind});
  }
  // A lightning flash: the sky lit, the tree and the storm lit by it (its light falls off over a fifth of a second,
  // a second flicker after it).
  void Flash(double now, float strength) {
    flash_at_ = now, flash_strength_ = std::max(strength, FlashNow(now));
  }
  float FlashNow(double now) const {
    const float a = float(now - flash_at_);
    if (a < 0.0f || a > 1.0f) return 0.0f;
    return flash_strength_ * (std::exp(-a * 9.0f) + (a > 0.12f ? 0.6f * std::exp(-(a - 0.12f) * 10.0f) : 0.0f));
  }

  // ---- the renderer's scene
  void Scene(const State& s, float phase_time, float dt, float hurt, double now, bool fight_on, const float* cam) {
    namespace nxr = native_x_renderer;
    nxr::BossScene b;
    b.on = fight_on;
    const float rise = Rise(s, phase_time);
    if (!b.on || (rise <= 0.0f && s.phase != kAwaken)) {
      if (drawn_) nxr::SetBoss(nxr::BossScene{}), drawn_ = false;
      SetLoop(0, kSndWind, 0.0f), SetLoop(1, kSndDrips, 0.0f);
      return;
    }
    const float t = float(std::fmod(now, 10000.0));
    b.scale = kBossScale;
    b.at[0] = kBossAt[0], b.at[1] = kBossAt[1] + BossLift(rise), b.at[2] = kBossAt[2];
    b.stage = std::max<uint8_t>(1, s.stage);
    b.wet = std::clamp(s.wet, 0.0f, 1.0f);
    // The wake: from the sea's breaking as it rises (and again as it sinks), fading after.
    b.wake_rise = rise;
    if (s.phase == kAwaken) b.wake = phase_time;
    else if (s.phase == kFight && phase_time < 60.0f) b.wake = kBossRiseSeconds + phase_time;
    else if (s.phase == kSaved && phase_time > 4.0f) b.wake = phase_time - 4.0f;
    else if (s.phase == kLost && phase_time > 3.0f) b.wake = phase_time - 3.0f;
    // The storm: its strength from the server; flickers in its cloud now and then (quiet thunder far off).
    b.storm = std::clamp(s.storm, 0.0f, 1.0f);
    std::copy(kStormAt, kStormAt + 3, b.storm_at);
    b.storm_radius = kStormRadius;
    if (b.storm > 0.4f && now > next_flicker_) {
      std::uniform_real_distribution<float> u(0.0f, 1.0f);
      Flash(now, 0.3f + 0.3f * u(rng_));
      next_flicker_ = now + 1.6 + 4.0 * u(rng_);
      Play(kSndThunder, kStormAt, 0.35f);
    }
    b.flash = std::min(1.0f, FlashNow(now));
    flash_ = b.flash;
    // The ambience: the storm's wind (everywhere), the drips (by how far the camera is from the tree).
    float near_tree = 0.4f;
    if (cam) near_tree = 1.0f / (1.0f + std::max(0.0f, std::hypot(cam[0] - kBossAt[0], cam[2] - kBossAt[2]) - 120.0f) / 220.0f);
    SetLoop(0, kSndWind, b.storm * 0.75f);
    SetLoop(1, kSndDrips, rise > 0.3f && b.wet > 0.08f ? b.wet * 0.9f * near_tree : 0.0f);
    // It turns to the carrier it means to hit, as a giant would: slowly.
    const Carrier& k = kCarriers[std::min<int>(s.target, 1)];
    const float want = std::atan2(k.origin[0] - kBossAt[0], k.origin[2] - kBossAt[2]);
    if (!yaw_set_) yaw_ = want, yaw_set_ = true;
    float dy = std::remainder(want - yaw_, 2.0f * kPi);
    yaw_ += std::clamp(dy, -0.9f * frame_dt_, 0.9f * frame_dt_);
    b.yaw = yaw_;
    const float fx = std::sin(yaw_), fz = std::cos(yaw_);  // its face's way
    auto lean = [&](float forward, float side) {
      b.lean[0] += fx * forward + fz * side;
      b.lean[1] += fz * forward - fx * side;
    };
    // Idle: a slow sway, its arms drifting, its mouth just open, its eyes on.
    lean(1.2f * std::sin(t * 0.43f), 2.0f * std::sin(t * 0.31f + 1.0f));
    b.arms[0] = 0.15f + 0.08f * std::sin(t * 0.9f), b.arms[1] = 0.15f + 0.08f * std::sin(t * 0.8f + 2.0f);
    b.mouth = 0.08f, b.eyes = 1.0f;
    const float a = s.anim_time + dt;
    const bool left_throws = s.target == 0;  // (its hand toward that carrier's side: HandAt)
    switch (s.anim) {
      case kAnimRise:
        b.eyes = Smooth(0.3f, 0.8f, rise) * 1.4f;
        b.arms[0] = b.arms[1] = 0.6f * rise;
        b.mouth = 0.05f;
        break;
      case kAnimRoar: {
        const float o = Smooth(0.0f, 0.35f, a) * (1.0f - Smooth(2.6f, 3.4f, a));
        b.mouth = 0.1f + 0.9f * o;
        b.arms[0] = b.arms[1] = 0.15f + 0.9f * o;
        b.eyes = 1.0f + 0.8f * o;
        lean(-6.0f * o, 0.0f);
        break;
      }
      case kAnimThrow: {
        const float wind = Smooth(0.0f, 0.45f, a) * (1.0f - Smooth(0.45f, 0.6f, a));
        const float fling = Smooth(0.45f, 0.65f, a) * (1.0f - Smooth(0.9f, 1.4f, a));
        float& arm = left_throws ? b.arms[0] : b.arms[1];
        arm = 0.15f - 0.5f * wind + 1.5f * fling;
        lean(-2.0f * wind + 4.0f * fling, 0.0f);
        b.mouth = 0.1f + 0.3f * fling;
        break;
      }
      case kAnimCharge: {
        const float u = std::clamp(a / 6.0f, 0.0f, 1.0f);
        b.roots = Smooth(0.0f, 0.8f, u) * (0.75f + 0.25f * std::sin(t * 9.0f));
        b.arms[0] = b.arms[1] = 0.15f + 1.15f * Smooth(0.0f, 0.4f, u);
        b.mouth = 0.2f + 0.4f * u;
        b.eyes = 1.2f + 0.6f * u;
        lean(-3.0f * u, 0.6f * std::sin(t * 13.0f) * u);
        break;
      }
      case kAnimStagger: {
        const float e = std::exp(-a * 1.2f);
        lean(-4.0f * e, 9.0f * std::sin(a * 5.0f) * e);
        b.arms[0] = b.arms[1] = -0.2f;
        b.mouth = 0.6f * e + 0.1f;
        b.eyes = 0.4f + 0.6f * (0.5f + 0.5f * std::sin(t * 30.0f));
        break;
      }
      case kAnimWave: {
        const float slam = Smooth(0.0f, 0.35f, a);
        b.arms[0] = b.arms[1] = 1.3f - 1.6f * slam;
        lean(8.0f * slam * (1.0f - Smooth(1.0f, 2.0f, a)), 0.0f);
        b.mouth = 0.7f;
        b.eyes = 1.7f;
        break;
      }
      case kAnimDie: {
        const float u = std::clamp(a / 10.0f, 0.0f, 1.0f);
        lean(38.0f * Smooth(0.05f, 0.6f, u), 4.0f * std::sin(a * 3.0f) * (1.0f - u));
        b.squash = 1.0f - 0.08f * u;
        b.eyes = std::max(0.0f, 1.6f * (1.0f - Smooth(0.1f, 0.5f, u)) * (0.6f + 0.4f * std::sin(t * 25.0f)));
        b.mouth = 0.7f * (1.0f - u);
        b.arms[0] = 1.2f * (1.0f - u), b.arms[1] = 0.9f * (1.0f - u);
        break;
      }
      case kAnimLaugh: {
        const float ho = 0.5f + 0.5f * std::sin(a * kPi * 3.3f);
        b.mouth = 0.3f + 0.65f * ho;
        lean(-3.0f + 2.0f * std::sin(a * 4.0f), 1.5f * std::sin(a * 2.1f));
        b.arms[0] = b.arms[1] = 0.8f + 0.25f * std::sin(a * 9.0f);
        b.eyes = 1.8f;
        break;
      }
      case kAnimShift2:
      case kAnimShift3: {
        // A stage's change: it convulses, arms thrown up, its shell hardening and glowing.
        const float u = std::clamp(a / kShiftSeconds, 0.0f, 1.0f);
        const float conv = std::sin(u * kPi);
        b.arms[0] = 0.2f + 1.3f * conv + 0.15f * std::sin(t * 7.0f);
        b.arms[1] = 0.2f + 1.3f * conv + 0.15f * std::sin(t * 7.0f + 1.5f);
        b.mouth = 0.3f + 0.6f * conv;
        b.eyes = 1.2f + 0.8f * conv;
        b.roots = s.anim == kAnimShift2 ? conv : 0.4f * conv;
        lean(-5.0f * conv, 2.5f * std::sin(t * 5.0f) * conv);
        b.shift = Smooth(0.0f, 0.12f, u) * (1.0f - Smooth(0.85f, 1.0f, u));
        break;
      }
      case kAnimSummon: {
        // Calling on its storm: both arms high, its mouth wide.
        const float o = Smooth(0.0f, 0.5f, a) * (1.0f - Smooth(2.5f, 3.2f, a));
        b.arms[0] = b.arms[1] = 0.15f + 1.6f * o;
        b.mouth = 0.2f + 0.6f * o;
        b.eyes = 1.3f + 0.7f * o;
        lean(-4.0f * o, 0.0f);
        break;
      }
      default:
        break;
    }
    if (s.flags & 8) b.shift = std::max(b.shift, 0.35f);  // (hardened: hits do nothing)
    b.hurt = hurt;
    b.rage = (s.flags & 1) != 0;
    if (b.rage) b.eyes = std::max(b.eyes, 1.5f);
    // Its projectiles: each where its arc has it now; shot down, a burst of sparks there; landed, a blast.
    for (const Projectile& p : s.projectiles) {
      nxr::BossScene::Thing th;
      th.colour = uint8_t(p.id % 4);
      const float apex = ApexOf(p.kind);
      if (p.state == kFlying) {
        const float at = std::min(p.age + dt, p.flight);
        ArcAt(p.from, p.to, p.flight, apex, at, th.pos);
        if (p.kind == kShard) {
          float ahead[3];
          ArcAt(p.from, p.to, p.flight, apex, std::min(at + 0.05f, p.flight + 0.05f), ahead);
          const float d[3] = {ahead[0] - th.pos[0], ahead[1] - th.pos[1], ahead[2] - th.pos[2]};
          const float l = std::max(1e-3f, std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]));
          for (int i = 0; i < 3; ++i) th.fwd[i] = d[i] / l;
          th.kind = nxr::BossScene::kShardIce;
          th.size = 2.2f;
          th.turn = at * 3.0f + float(p.id);
        } else {
          th.kind = p.kind == kBauble ? nxr::BossScene::kBauble : nxr::BossScene::kPresent;
          th.size = p.kind == kBauble ? 3.6f : 6.0f;
          th.turn = at * (p.kind == kBauble ? 1.0f : 2.4f) + float(p.id);
        }
        b.things.push_back(th);
        // Where it will land: a cross on the deck (red; an ice shard's ice blue), brighter as it comes.
        const float u = std::clamp(at / p.flight, 0.0f, 1.0f);
        const float g = 0.4f + 2.2f * u * u * (0.7f + 0.3f * std::sin(t * 12.0f));
        const float r = p.kind == kBauble ? 7.0f : p.kind == kShard ? 4.0f : 4.5f;
        for (int arm = 0; arm < 2; ++arm) {
          nxr::BossScene::Strip st;
          const float ang = (arm ? 0.785f : -0.785f);
          st.from[0] = p.to[0] - std::cos(ang) * r, st.from[2] = p.to[2] - std::sin(ang) * r;
          st.to[0] = p.to[0] + std::cos(ang) * r, st.to[2] = p.to[2] + std::sin(ang) * r;
          st.from[1] = st.to[1] = p.to[1] - 0.45f;
          st.width = 1.2f, st.glow = g, st.colour = p.kind == kShard ? 2 : 0;
          b.strips.push_back(st);
        }
        continue;
      }
      auto [it, fresh] = ended_.emplace(p.id, now);
      const float since = float(now - it->second);
      if (p.state == kShotDown) {
        ArcAt(p.from, p.to, p.flight, apex, p.age, th.pos);
        th.kind = nxr::BossScene::kSparks;
        th.size = p.kind == kBauble ? 22.0f : p.kind == kShard ? 10.0f : 14.0f;
        th.turn = since / 1.3f;
      } else {
        std::copy(p.to, p.to + 3, th.pos);
        th.kind = nxr::BossScene::kBlast;
        th.size = p.kind == kBauble ? 26.0f : p.kind == kShard ? 11.0f : 15.0f;
        th.turn = since / 1.6f;
      }
      if (th.turn < 1.0f) b.things.push_back(th);
    }
    if (ended_.size() > 200)
      for (auto it = ended_.begin(); it != ended_.end();) it = now - it->second > 10.0 ? ended_.erase(it) : std::next(it);
    // Its minions: each where its path has it now (bats and angels flying, gingerbread men climbing and running);
    // down, a burst where it fell; at their mark, a blast.
    ginger_on_deck_ = false;
    for (const Minion& n : s.minions) {
      const float at = n.state == kMinLive ? std::min(n.age + dt, n.length) : n.age;
      nxr::BossScene::Thing th;
      float fwd[3];
      MinionPose(n.kind, n.from, n.to, n.seed, n.length, at, th.pos, fwd);
      if (n.state == kMinLive) {
        th.kind = n.kind == kBat ? nxr::BossScene::kBat : n.kind == kGinger ? nxr::BossScene::kGinger : nxr::BossScene::kAngel;
        th.turn = at + float(n.seed);
        th.colour = uint8_t(n.seed & 3);
        if (n.kind == kGinger) {
          const float dx = n.to[0] - n.from[0], dz = n.to[2] - n.from[2], l = std::max(0.01f, std::hypot(dx, dz));
          th.fwd[0] = dx / l, th.fwd[1] = 0.0f, th.fwd[2] = dz / l;
          const bool climbing = at < kGingerEmerge + kGingerClimb;
          if (climbing) th.colour |= 4;
          th.amount = std::clamp((at - (n.length - kGingerFuse)) / kGingerFuse, 0.0f, 1.0f);
          if (th.amount > 0.0f && fused_.insert(n.id).second) Play(kSndHiss, th.pos, 1.0f, 250.0f);
          if (!climbing && n.target == own_) ginger_on_deck_ = true;
        } else {
          std::copy(fwd, fwd + 3, th.fwd);
        }
        b.things.push_back(th);
        continue;
      }
      auto [it, fresh] = minion_ended_.emplace(n.id, now);
      const float since = float(now - it->second);
      if (n.state == kMinDown) {
        th.kind = nxr::BossScene::kSparks;
        th.size = n.kind == kAngel ? 20.0f : n.kind == kBat ? 12.0f : 8.0f;
        th.turn = since / 1.3f;
      } else {
        th.kind = nxr::BossScene::kBlast;
        th.size = n.kind == kAngel ? 20.0f : 14.0f;
        th.turn = since / 1.6f;
      }
      th.colour = uint8_t(n.id % 4);
      if (th.turn < 1.0f) b.things.push_back(th);
    }
    if (minion_ended_.size() > 200)
      for (auto it = minion_ended_.begin(); it != minion_ended_.end();)
        it = now - it->second > 10.0 ? minion_ended_.erase(it) : std::next(it);
    if (fused_.size() > 400) fused_.clear();
    // Its waves (a pair since the second stage, one at each carrier): a wall rolling from it to its carrier, rising
    // as it comes (half as high when its charge was broken); on the hit, a great plume against the hull.
    bool wave_at[2] = {false, false};
    for (const Wave& w : s.waves) {
      const int tc = std::min<int>(w.target, 1);
      const float wa = w.age + dt;
      if (w.state == 0 || w.state == 1) wave_at[tc] = true;
      if (w.state == 1) {
        const float u = std::clamp(wa / std::max(w.length, 0.1f), 0.0f, 1.0f);
        nxr::BossScene::Wall wall;
        WaveFront(tc, 0.08f + 0.86f * u, wall.at);
        const float dx = kCarriers[tc].origin[0] - kBossAt[0], dz = kCarriers[tc].origin[2] - kBossAt[2];
        const float l = std::max(1.0f, std::hypot(dx, dz));
        wall.dir[0] = dx / l, wall.dir[1] = dz / l;
        wall.width = 120.0f + 80.0f * u;
        wall.height = (5.0f + 13.0f * Smooth(0.0f, 0.7f, u)) * (w.weak ? 0.5f : 1.0f);
        wall.at[1] = kSeaLevel - 1.0f;
        b.walls.push_back(wall);
      } else if (w.state == 3) {
        nxr::BossScene::Thing th;
        WaveFront(tc, 0.95f, th.pos);
        th.pos[1] = kSeaLevel + 2.0f;
        th.kind = nxr::BossScene::kSplash;
        th.size = w.weak ? 32.0f : 55.0f;
        th.turn = wa / std::max(w.length, 0.1f);
        th.colour = 1;
        b.things.push_back(th);
      }
    }
    // The events' own effects: plumes, rings on the sea, glows.
    for (const SpotFx& sp : spots_) {
      const float life = sp.kind == kSpotRing ? 18.0f : sp.kind == kSpotPlume ? 3.2f : 1.0f;
      const float u = float(now - sp.at) / life;
      if (u >= 1.0f) continue;
      nxr::BossScene::Thing th;
      std::copy(sp.pos, sp.pos + 3, th.pos);
      th.size = sp.size, th.turn = u;
      if (sp.kind == kSpotRing) {
        th.kind = nxr::BossScene::kRing, th.pos[1] = kSeaLevel, th.amount = 1.0f;
      } else if (sp.kind == kSpotPlume) {
        th.kind = nxr::BossScene::kPlume;
      } else {
        th.kind = nxr::BossScene::kGlow;
        th.colour = sp.kind == kSpotGlowIce ? 0 : sp.kind == kSpotGlowGold ? 1 : 2;
      }
      th.colour |= uint8_t((size_t(&sp - spots_.data()) * 3) & 0xF0);
      b.things.push_back(th);
    }
    spots_.erase(std::remove_if(spots_.begin(), spots_.end(), [&](const SpotFx& sp) { return now - sp.at > 20.0; }),
                 spots_.end());
    // Lightning's marks on the decks (a ring and a pillar of cold light, growing) and its strikes.
    for (const Mark& mk : marks_) {
      const float u = float(now - mk.at) / kBoltWarn;
      if (u >= 1.0f) continue;
      nxr::BossScene::Thing th;
      std::copy(mk.pos, mk.pos + 3, th.pos);
      th.kind = nxr::BossScene::kBoltMark, th.turn = u;
      b.things.push_back(th);
      const float g = 0.8f + 2.0f * u * (0.6f + 0.4f * std::sin(t * 18.0f));
      for (int e = 0; e < 14; ++e) {
        const float a0 = 2.0f * kPi * float(e) / 14.0f, a1 = 2.0f * kPi * float(e + 1) / 14.0f, r = 9.0f;
        nxr::BossScene::Strip st;
        st.from[0] = mk.pos[0] + std::cos(a0) * r, st.from[2] = mk.pos[2] + std::sin(a0) * r;
        st.to[0] = mk.pos[0] + std::cos(a1) * r, st.to[2] = mk.pos[2] + std::sin(a1) * r;
        st.from[1] = st.to[1] = mk.pos[1] - 0.4f;
        st.width = 1.0f, st.glow = g, st.colour = 2;
        b.strips.push_back(st);
      }
    }
    marks_.erase(std::remove_if(marks_.begin(), marks_.end(), [&](const Mark& mk) { return now - mk.at > kBoltWarn + 0.5; }),
                 marks_.end());
    for (const Strike& sk : strikes_) {
      const float u = float(now - sk.at) / 0.75f;
      if (u >= 1.0f) continue;
      nxr::BossScene::Bolt bolt;
      std::copy(sk.pos, sk.pos + 3, bolt.to);
      bolt.from[0] = kStormAt[0] + (sk.pos[0] - kStormAt[0]) * 0.35f;
      bolt.from[1] = kStormAt[1] - 14.0f;
      bolt.from[2] = kStormAt[2] + (sk.pos[2] - kStormAt[2]) * 0.35f;
      bolt.age = u, bolt.seed = sk.seed;
      b.bolts.push_back(bolt);
    }
    strikes_.erase(std::remove_if(strikes_.begin(), strikes_.end(), [&](const Strike& sk) { return now - sk.at > 1.0; }),
                   strikes_.end());
    // The decks' edges (the walls no one may cross): a faint gold line round each, red and pulsing on a carrier a
    // wave is coming at.
    if (s.phase == kAwaken || s.phase == kFight) {
      for (int ci = 0; ci < 2; ++ci) {
        const Carrier& kc = kCarriers[ci];
        float p[4][3];
        DeckPoint(ci, -kc.half_len, -kc.half_wid, p[0]);
        DeckPoint(ci, kc.half_len, -kc.half_wid, p[1]);
        DeckPoint(ci, kc.half_len, kc.half_wid, p[2]);
        DeckPoint(ci, -kc.half_len, kc.half_wid, p[3]);
        for (int e = 0; e < 4; ++e) {
          nxr::BossScene::Strip st;
          std::copy(p[e], p[e] + 3, st.from), std::copy(p[(e + 1) % 4], p[(e + 1) % 4] + 3, st.to);
          st.from[1] = st.to[1] = kc.deck_y + 0.15f;
          st.width = 0.7f;
          st.colour = wave_at[ci] ? 0 : 1;
          st.glow = wave_at[ci] ? 1.2f + 1.6f * (0.5f + 0.5f * std::sin(t * 7.0f)) : 0.55f;
          b.strips.push_back(st);
        }
      }
    }
    nxr::SetBoss(b);
    drawn_ = true;
    static int said = 0;
    if (said < 1 && s.phase == kFight && ++said)
      REXLOG_INFO("BF xmas boss: the scene: stage {}, {} things, {} bolts, storm {:.2f}, wet {:.2f}", int(b.stage),
                  b.things.size(), b.bolts.size(), b.storm, b.wet);
  }

  // ---- the HUD, in the game's own manner (TekRantGaming, 13 Dec 2026: "fit the event's UI into the game's
  // pre-existing UI", the game's own wrench for one): its fonts and lettering, its ticket bars and wrench, laid out on
  // its 1280 x 720 stage (xmas_hud.h). Places in stage pixels; the game's ticket bars are at x 456..636 and 644..824,
  // y 58..75, its flag row under them (measured on run u0boss).
  static std::string ClockText(float seconds) {
    const int secs = std::max(0, int(std::ceil(seconds)));
    char clock[16];
    std::snprintf(clock, sizeof clock, "%d:%02d", secs / 60, secs % 60);
    return clock;
  }

  // The hit marker (TekRantGaming, 12 Dec 2026: "a visual indicator that shooting the tree is damaging it"): the
  // server's own judgement of this player's shots (State::hits, its line found by its name's hash), shown on the
  // crosshair: white on the bark, gold and bigger on the face (double damage), grey on the hardened shell (none),
  // small on a thrown thing or a minion; a knock with each.
  void HitMarker(const State& s, double now, float W, float H, float u, ImDrawList* d) {
    if (now - name_at_ > 2.0) name_at_ = now, me_ = PlayerName().empty() ? 0u : HitName(PlayerName());
    if (s.seq != hit_seq_) {
      hit_seq_ = s.seq;
      const Hit* mine = nullptr;
      for (const Hit& h : s.hits)
        if (me_ && h.who == me_) mine = &h;
      if (!mine) {
        hit_count_ = -1;
      } else {
        const int fresh = hit_count_ < 0 ? mine->count : (int(mine->count) - hit_count_) & 0xFF;
        hit_count_ = mine->count;
        if (fresh > 0 && fresh < 64 && !marker_logged_) {
          marker_logged_ = true;
          REXLOG_INFO("BF xmas boss: this player's first hit seen (its name's hash {:06x}, kind {}): its hit marker", me_,
                      mine->kind);
        }
        if (fresh > 0 && fresh < 64) {
          marker_at_ = now, marker_kind_ = mine->kind;
          if (now - knock_at_ > 0.07) {
            knock_at_ = now;
            Play(mine->kind == kHitFace ? kSndKnockHigh : mine->kind == kHitShielded ? kSndKnockDull : kSndKnock, nullptr,
                 mine->kind == kHitThing ? 0.35f : 0.55f);
          }
        }
      }
    }
    const float a = float(now - marker_at_);
    if (a < 0.0f || a > 0.28f) return;
    const float fade = 1.0f - Smooth(0.12f, 0.28f, a), pop = 1.0f + 0.35f * (1.0f - std::min(1.0f, a / 0.08f));
    const bool face = marker_kind_ == kHitFace, shell = marker_kind_ == kHitShielded, thing = marker_kind_ == kHitThing;
    const float gap = (face ? 7.0f : thing ? 4.5f : 5.5f) * u * pop, len = (face ? 9.0f : thing ? 5.0f : 7.0f) * u * pop;
    const float th = (face ? 2.6f : 2.0f) * u;
    const ImU32 col = face ? IM_COL32(255, 214, 90, int(255 * fade))
                      : shell ? IM_COL32(150, 170, 190, int(200 * fade))
                              : IM_COL32(250, 250, 245, int(255 * fade));
    const ImVec2 c(0.5f * W, 0.5f * H);
    for (int k = 0; k < 4; ++k) {
      const float sx = (k & 1) ? 1.0f : -1.0f, sy = (k & 2) ? 1.0f : -1.0f, r = 0.7071f;
      const ImVec2 p0(c.x + sx * gap * r, c.y + sy * gap * r), p1(c.x + sx * (gap + len) * r, c.y + sy * (gap + len) * r);
      d->AddLine(p0, p1, IM_COL32(0, 0, 0, int(150 * fade)), th + 2.0f * u);
      d->AddLine(p0, p1, col, th);
    }
  }

  void Hud(ImGuiIO& io, const State& s, float phase_time, double now, const float* cam) {
    const float H = io.DisplaySize.y, W = io.DisplaySize.x;
    const hud::Stage st = hud::HudStage(io.DisplaySize);
    const float u = st.k, cx = st.At(640, 0).x;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const int own = own_ < 0 ? 0 : own_, other = 1 - own;
    // A lightning flash: the whole view lit for a moment (under the HUD).
    if (flash_ > 0.02f)
      ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(W, H),
                                                    IM_COL32(215, 228, 255, int(std::min(0.32f, flash_ * 0.3f) * 255)));
    HitMarker(s, now, W, H, u, d);
    const float pulse = 0.5f + 0.5f * float(std::sin(now * 8.0));
    // The time until the tree wakes (State::match_limit), right of the game's flag row (Wake Island's five flags; under
    // it, the game's "... CAPTURED" lines ran into it, run b20), in the row's own lettering; red in its last minute.
    // A gong a minute before, a tick in each of the last ten seconds.
    if (s.phase == kMatch) {
      const float left = std::max(0.0f, s.match_limit - phase_time);
      const bool last = left <= 60.0f;
      const ImVec2 at = st.At(727, 82);
      const float lw = hud::Text(d, hud::Face::kTextSmall, 9 * u, ImVec2(at.x, at.y + 3 * u), hud::kInk, TR("THE TREE WAKES IN"), 0.4f * u);
      const float pulse6 = 0.5f + 0.5f * float(std::sin(now * 6.0));
      hud::Text(d, hud::Face::kText, (last ? 14.0f : 12.0f) * u, ImVec2(at.x + lw + 6 * u, at.y - (last ? 1.0f : 0.0f) * u),
                last ? hud::WithAlpha(hud::kRed, int(170 + 85 * pulse6)) : hud::kInk, ClockText(left), 0.5f * u);
      if (match_left_ > 60.0f && left <= 60.0f && s.match_limit > 90.0f) {
        Play(kSndGong, nullptr, 0.8f);
        Show(TR("THE TREE STIRS"), TR("One minute until it wakes: take flags for wrenches while you can"),
             IM_COL32(170, 230, 150, 255), now, 5.0);
      } else if (left <= 10.0f && left > 0.0f && std::ceil(match_left_) != std::ceil(left)) {
        Play(kSndTick, nullptr, 0.7f);
      }
      match_left_ = left;
    } else {
      match_left_ = 1e9f;
    }
    // The wrenches, by the game's ticket bars: the player's team's left of its (blue) home bar, the other's right of
    // the away bar; the game's own wrench (the repair tool's icon). In the fight, by the carriers' bars instead.
    if (s.phase == kMatch) {
      const float y = st.At(0, 66.5f).y, sz = 18 * u, cap = 12 * u;
      const std::string mine = std::to_string(s.wrenches[own]), theirs = std::to_string(s.wrenches[other]);
      const float xl = st.At(450, 0).x, xr = st.At(830, 0).x;
      const float wm = hud::Width(hud::Face::kText, cap, mine, 0.3f * u);
      const float wt = hud::Width(hud::Face::kText, cap, theirs, 0.3f * u);
      hud::Text(d, hud::Face::kText, cap, ImVec2(xl - wm, y - cap * 0.5f), hud::kInk, mine, 0.3f * u);
      hud::Wrench(d, ImVec2(xl - wm - 4 * u - sz * 0.5f, y), sz);
      hud::Wrench(d, ImVec2(xr + sz * 0.5f, y), sz);
      hud::Text(d, hud::Face::kText, cap, ImVec2(xr + sz + 4 * u, y - cap * 0.5f), hud::kInk, theirs, 0.3f * u);
      // "+1 WRENCH" rising beside the side that took a flag, in its HUD colour.
      for (const Pop& p : pops_) {
        const float a = float(now - p.at);
        if (a > 2.2f) continue;
        const int alpha = int(255 * (1.0f - Smooth(1.4f, 2.2f, a)));
        const bool left = p.carrier == own;
        const std::string text = TR("+1 WRENCH");
        const float tcap = 10.5f * u, tw = hud::Width(hud::Face::kText, tcap, text, 0.5f * u);
        const float x = left ? xl - wm - 8 * u - sz - tw : xr + sz + 10 * u + wt;
        hud::Text(d, hud::Face::kText, tcap, ImVec2(x, y - tcap * 0.5f + 14 * u * (1.0f - std::min(1.0f, a * 2.0f))),
                  hud::WithAlpha(left ? hud::kBlue : hud::kRed, alpha), text, 0.5f * u);
      }
    }
    pops_.erase(std::remove_if(pops_.begin(), pops_.end(), [&](const Pop& p) { return now - p.at > 3.0; }), pops_.end());
    // The bars: the tree's across the top in its three stages' thirds (up where the game's ticket bars and flag row
    // were: they are hidden in the fight, TekRantGaming 10 Dec 2026), drawn as the game's ticket bar's frame; the
    // carriers' under it as the game's own ticket bars (the player's own at home, on the left), each with its flag.
    if (s.phase >= kAwaken && s.phase <= kLost) {
      const float bw = 460 * u, x0 = cx - bw * 0.5f, y0 = st.At(0, 50).y, bh = 17 * u;
      const int stage = std::clamp<int>(s.stage, 1, kStages);
      hud::Centred(d, hud::Face::kHeadline, 13 * u, cx, y0 - 18 * u, hud::kInk, TR("THE TREE THAT ATE CHRISTMAS"), 0.6f * u);
      float fill = s.boss_max > 0 ? s.boss_hp / s.boss_max : 0.0f;
      if (s.phase == kAwaken) fill = Rise(s, phase_time);  // (filling as it rises)
      const bool hardened = (s.flags & 8) != 0;
      const ImU32 fills[3] = {hud::kGreen, hud::kBlue, hud::kViolet};
      ImU32 tree = fills[stage - 1];
      if ((s.flags & 1) && !hardened && pulse > 0.5f) tree = hud::kRed;  // (enraged: blinking red)
      hud::Bar(d, ImVec2(x0, y0), ImVec2(x0 + bw, y0 + bh), fill, tree);
      // Its thirds: a notch across the well at each stage's line, in the frame's dark and light.
      for (int k = 1; k < kStages; ++k) {
        const float x = std::round(x0 + 3 * u + (bw - 7 * u) * float(k) / float(kStages));
        d->AddRectFilled(ImVec2(x - 1.5f * u, y0 + 1 * u), ImVec2(x + 1.5f * u, y0 + bh - 1 * u), IM_COL32(10, 10, 8, 235));
        d->AddRectFilled(ImVec2(x - 0.5f * u, y0 + 1 * u), ImVec2(x + 0.5f * u, y0 + bh - 1 * u), hud::WithAlpha(hud::kWhite, 200));
      }
      if (hardened && s.phase == kFight) {  // its shell hardened while it changes: a shimmer over the well
        d->AddRectFilled(ImVec2(x0 + 3 * u, y0 + 3 * u), ImVec2(x0 + bw - 4 * u, y0 + 14 * u), IM_COL32(230, 240, 255, int(60 + 80 * pulse)));
        hud::Centred(d, hud::Face::kTextSmall, 7.5f * u, cx, y0 + 4.8f * u, hud::kInk, TR("HARDENED: IT IS CHANGING"), 0.6f * u);
      }
      // The time left (kFightLimit), under the bar's middle: red and pulsing in its last minute.
      if (s.phase == kAwaken || s.phase == kFight) {
        const float left = s.phase == kAwaken ? kFightLimit : std::max(0.0f, kFightLimit - (s.fight_time + (phase_time - s.phase_time)));
        const bool last = left <= 60.0f;
        hud::Centred(d, hud::Face::kText, (last ? 14.0f : 12.0f) * u, cx, y0 + bh + 4 * u,
                     last ? hud::WithAlpha(hud::kRed, int(170 + 85 * pulse)) : hud::kInk, ClockText(left), 0.5f * u);
      }
      if (s.phase == kFight) {
        const std::string label = stage == 1   ? TR("STAGE 1 OF 3: THE THROWER")
                                  : stage == 2 ? TR("STAGE 2 OF 3: THE TIDE")
                                               : TR("STAGE 3 OF 3: THE STORM");
        hud::Right(d, hud::Face::kTextSmall, 9 * u, x0 + bw, y0 + bh + 4 * u, hud::kInk, label, 0.4f * u);
      }
      const float cy = y0 + 54 * u;  // (under the clock)
      for (int side = 0; side < 2; ++side) {
        const int ci = side == 0 ? own : other;
        const ImVec2 tl(side == 0 ? x0 : x0 + bw - 180 * u, cy);
        const std::string label = ci == 0 ? TR("US CARRIER") : TR("JAPANESE CARRIER");
        const float lcap = 9 * u, ly = cy - lcap - 4 * u;
        // Its name at its outer end, its wrenches (the game's wrench and the count) at its inner end.
        const std::string wn = std::to_string(s.wrenches[ci]);
        const float ww = hud::Width(hud::Face::kText, lcap, wn, 0.3f * u), wsz = 14 * u;
        if (side == 0) {
          hud::Text(d, hud::Face::kTextSmall, lcap, ImVec2(tl.x, ly), hud::kInk, label, 0.4f * u);
          hud::Text(d, hud::Face::kText, lcap, ImVec2(tl.x + 180 * u - ww, ly), hud::kInk, wn, 0.3f * u);
          hud::Wrench(d, ImVec2(tl.x + 180 * u - ww - 3 * u - wsz * 0.5f, ly + lcap * 0.5f), wsz);
        } else {
          hud::Right(d, hud::Face::kTextSmall, lcap, tl.x + 180 * u, ly, hud::kInk, label, 0.4f * u);
          hud::Wrench(d, ImVec2(tl.x + wsz * 0.5f, ly + lcap * 0.5f), wsz);
          hud::Text(d, hud::Face::kText, lcap, ImVec2(tl.x + wsz + 3 * u, ly), hud::kInk, wn, 0.3f * u);
        }
        const float cf = s.carrier_max[ci] > 0 ? s.carrier_hp[ci] / s.carrier_max[ci] : 0.0f;
        const bool coming = std::any_of(s.waves.begin(), s.waves.end(),
                                        [&](const Wave& w) { return w.target == ci && w.state <= 1; });
        hud::TicketBar(d, tl, u, cf, side == 0, side == 0, ci == 0);
        if (coming && pulse > 0.5f) {  // a wave coming at it: its well lit gold
          const float wx = tl.x + (side == 0 ? 3 : 21) * u;
          d->AddRectFilled(ImVec2(wx, cy + 3 * u), ImVec2(wx + 155 * u, cy + 14 * u), hud::WithAlpha(hud::kGold, 130));
        }
      }
      // The warnings under the bars, the most urgent first: lightning marked by the player, a wave charging at the
      // player's carrier, gingerbread men on its deck.
      float wy = cy + 17 * u + 10 * u;
      // Its bark cracked (the last stretch of a stage): first in the stack, gold (13 Dec 2026: under the bar's left
      // end it ran into the clock, run u1boss).
      if (s.phase == kFight && (s.flags & 64) && !hardened) {
        hud::Centred(d, hud::Face::kText, 10 * u, cx, wy, hud::WithAlpha(hud::kGold, int(190 + 65 * pulse)),
                     TR("ITS BARK CRACKS: EVERY HIT COUNTS MORE"), 0.4f * u, 0.9f * W);
        wy += 16 * u;
      }
      bool bolt_close = false, bolt_mine = false;
      for (const Mark& mk : marks_) {
        if (now - mk.at > kBoltWarn || mk.carrier != own_ || own_ < 0) continue;
        bolt_mine = true;
        if (cam && std::hypot(cam[0] - mk.pos[0], cam[2] - mk.pos[2]) < 22.0f) bolt_close = true;
      }
      if (bolt_close) {
        hud::Centred(d, hud::Face::kHeadline, 20 * u, cx, 0.56f * H, hud::WithAlpha(hud::kBlue, int(180 + 75 * pulse)),
                     TR("LIGHTNING! GET CLEAR"), 1.0f * u, 0.9f * W);
      } else if (bolt_mine) {
        hud::Centred(d, hud::Face::kText, 11 * u, cx, wy, hud::kBlue, TR("LIGHTNING MARKED ON YOUR DECK"), 0.5f * u, 0.9f * W);
        wy += 16 * u;
      }
      for (const Wave& w : s.waves) {
        if (w.target != own_ || w.state > 1) continue;
        const std::string text = w.state == 0 ? TR("A WAVE IS COMING: SHOOT THE TREE TO BREAK IT") : TR("BRACE FOR THE WAVE");
        hud::Centred(d, hud::Face::kText, 11.5f * u, cx, wy, hud::WithAlpha(hud::kRed, int(190 + 65 * pulse)), text, 0.5f * u, 0.9f * W);
        wy += 16 * u;
        break;
      }
      if (ginger_on_deck_) {
        hud::Centred(d, hud::Face::kText, 11 * u, cx, wy, hud::kGold, TR("GINGERBREAD MEN ON YOUR DECK: SHOOT THEM"), 0.5f * u, 0.9f * W);
        wy += 16 * u;
      }
      if (now < toast_until_) {
        const float a = 1.0f - Smooth(-0.8f, 0.0f, float(now - toast_until_));
        hud::Centred(d, hud::Face::kTextSmall, 10 * u, cx, wy, hud::WithAlpha(hud::kGold, int(255 * a)), toast_, 0.4f * u, 0.9f * W);
      }
      // D427 (TekRantGaming's playtest of 10 Dec 2026: the line was on screen too much; it was drawn whenever the
      // player stood within 6 m of the deck's edge, through the whole fight): "STAY ON YOUR CARRIER" once at the fight's
      // start, for every player (its first moments alive in it), 6 s; then only for a player the sea sends back, once
      // (its banner, above); then not again this round. Above the game's "press to enter" line (run b5).
      if (own_ >= 0 && (s.phase == kFight || s.phase == kAwaken) && !stay_start_shown_) {
        stay_start_shown_ = true, stay_start_at_ = now;
        REXLOG_INFO("BF xmas boss: \"stay on your carrier\" at the fight's start (6 s)");
      }
      if (now - stay_start_at_ < 6.0) {
        const float a = 1.0f - Smooth(5.2f, 6.0f, float(now - stay_start_at_));
        hud::Centred(d, hud::Face::kHeadline, 17 * u, cx, 0.55f * H, hud::WithAlpha(hud::kGold, int(255 * a)),
                     TR("STAY ON YOUR CARRIER"), 0.8f * u, 0.9f * W);
      }
      if (stay_sent_pending_ > 0.0 && stay_sent_dead_ && !stay_sent_shown_) {
        stay_sent_shown_ = true, stay_sent_pending_ = -1e9, stay_sent_dead_ = false;
        REXLOG_INFO("BF xmas boss: \"stay on your carrier\": this player was sent back to the deck (once this round)");
        Show(TR("STAY ON YOUR CARRIER"), TR("The sea is the tree's: you were sent back to your deck"),
             IM_COL32(240, 200, 90, 255), now, 5.0);
      }
    }
    // The banner, as the game's capture messages: its title large in Artbrush, its line under it in Eurostile, no box;
    // in and out over half a second.
    if (now < banner_.until) {
      const float a = float(std::min(Smooth(0.0f, 0.4f, float(now - banner_.from)), 1.0f - Smooth(-0.6f, 0.0f, float(now - banner_.until))));
      hud::Banner(d, cx, 0.30f * H, u, banner_.title, banner_.line, banner_.colour, int(255 * std::clamp(a, 0.0f, 1.0f)), 0.86f * W);
    }
  }

  // The saved ending's ribbon over the game's end of round screen.
  // (ruined: the time ran out and the tree won; the game's screen names a winner all the same.)
  void DrawRibbon(ImGuiIO& io, bool ruined) {
    // Laid over the game's own slanted "YOUR TEAM WON THE MATCH!" banner (TekRantGaming, 10 Dec 2026: the event's
    // word over the game's, which has no draw and names a winner), tilted as it is. Its place measured on the end of
    // round screen (runs b6 to b8, 3200 x 1800): the banner from 33 % to 82 % across, its middle 22.5 % down, its
    // right end higher by 4.5 degrees. The game's page is 16:9, pillarboxed on a wider screen. The plate is the game's
    // own black brush stroke (its menus' heading plate), solid under the words so the game's banner never shows
    // through (b17), the words in its Artbrush and Eurostile.
    const float H = io.DisplaySize.y, W = io.DisplaySize.x;
    const float bw = std::min(W, H * 16.0f / 9.0f), bh = bw * 9.0f / 16.0f, bx = (W - bw) * 0.5f, by = (H - bh) * 0.5f;
    const float u = bh / 720.0f;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const std::string title = ruined ? TR("THE TREE WINS: CHRISTMAS IS RUINED") : TR("A DRAW: CHRISTMAS IS SAVED");
    const std::string line = ruined ? TR("The time ran out before the tree fell. Everyone lost this round")
                                    : TR("Both teams beat the tree together. Nobody lost this round");
    // (to the page's right edge: longer translations of the game's banner, Italian's for one, reach past the English
    // one's 82 %, runs u4it)
    const ImVec2 c(bx + 0.649f * bw, by + 0.216f * bh);
    const float pw = 0.702f * bw, ph = 0.125f * bh;
    const int first = d->VtxBuffer.Size;
    const float x0 = c.x - pw * 0.5f, x1 = c.x + pw * 0.5f, y0 = c.y - ph * 0.5f, y1 = c.y + ph * 0.5f;
    hud::Plate(d, ImVec2(x0, y0), ImVec2(x1, y1), true);
    const float tcap = 22 * u, lcap = 11 * u, ty = c.y - (tcap + 7 * u + lcap) * 0.5f;
    hud::Centred(d, hud::Face::kHeadline, tcap, c.x, ty, ruined ? IM_COL32(236, 104, 84, 255) : hud::kGold, title, 0.8f * u,
                 pw - 40 * u);
    hud::Centred(d, hud::Face::kText, lcap, c.x, ty + tcap + 7 * u, hud::kWhite, line, 0.3f * u, pw - 40 * u);
    // Tilted as the game's banner: everything just drawn turned about its middle.
    const float a = -0.0794f, ca = std::cos(a), sa = std::sin(a);  // (-4.55 degrees: its right end up)
    for (int i = first; i < d->VtxBuffer.Size; ++i) {
      ImVec2& v = d->VtxBuffer[i].pos;
      const float px = v.x - c.x, py = v.y - c.y;
      v = ImVec2(c.x + px * ca - py * sa, c.y + px * sa + py * ca);
    }
  }

  struct Pop {
    int carrier = 0;
    double at = 0;
  };
  struct Mark {  // a lightning strike's mark (its warning)
    float pos[3];
    double at;
    int carrier;
  };
  struct Strike {  // a strike seen (its bolt drawn for 0.75 s)
    float pos[3];
    double at;
    uint32_t seed;
    int carrier;
  };
  struct SpotFx {  // an event's effect: a plume, a ring on the sea, a glow
    float pos[3];
    double at;
    float size;
    int kind;
  };
  std::vector<Pop> pops_;
  std::vector<Mark> marks_;
  std::vector<Strike> strikes_;
  std::vector<SpotFx> spots_;
  Banner banner_;
  uint8_t banner_phase_ = kOff;
  double saved_at_ = -1e9;  // when the saved ending was last heard (the end of round ribbon's clock)
  double ruined_at_ = -1e9;  // the same for the time running out
  float clock_left_ = 1e9f;  // the fight's time left at the last frame (its warnings)
  float match_left_ = 1e9f;  // the same for the time until the tree wakes (phase 1)
  // The hit marker: this player's name hash (looked up every 2 s), the last state read, its count there (-1: no line),
  // the marker's start and kind, the last knock.
  uint32_t me_ = 0;
  double name_at_ = -1e9;
  uint16_t hit_seq_ = 0;
  int hit_count_ = -1;
  double marker_at_ = -1e9, knock_at_ = -1e9;
  uint8_t marker_kind_ = kHitBody;
  bool marker_logged_ = false;
  int bars_emptied_ = 0;       // the game's ticket bars emptied since the player entered the playing scene (0-2)
  double bars_since_ = 0.0;    // when that was
  double alive_at_ = -100.0;   // the last frame the local soldier was alive (on foot or seated)
  // D427: "stay on your carrier": shown at the fight's start this round; when; the send back's banner shown this round;
  // a send back of this player's heard (when), and its death seen since.
  bool stay_start_shown_ = false, stay_sent_shown_ = false, stay_sent_dead_ = false;
  double stay_start_at_ = -1e9, stay_sent_pending_ = -1e9;
  float alive_cam_[3] = {};      // (the camera while this player was last alive, and when)
  double alive_cam_at_ = -1e9;
  std::map<uint16_t, double> ended_;  // projectiles shot down or landed: when first seen so (their bursts' clock)
  std::map<uint16_t, double> minion_ended_;  // minions down or blown: the same
  std::set<uint16_t> fused_;  // gingerbread men whose fuse's hiss was played
  std::string toast_;
  double toast_until_ = -1e9;
  double flash_at_ = -1e9, next_flicker_ = 0.0;
  float flash_strength_ = 0.0f, flash_ = 0.0f;
  bool ginger_on_deck_ = false;
  std::mt19937 rng_{12345};
  int own_ = -1;
  bool drawn_ = false, yaw_set_ = false;
  float yaw_ = 0.0f, frame_dt_ = 1.0f / 60.0f;
};

Overlay* g_overlay = nullptr;

}  // namespace

bool HudOwned() { return g_hud_owned.load(); }

}  // namespace bf1943::xmas_boss

// The HUD's row of capture point flags under the ticket bars (capture_points.cpp: sub_82457EE8, draw only; its sprites
// queued, nothing of the game's state changed): not drawn while the fight owns the top of the HUD.
REX_EXTERN(__imp__sub_82457EE8);
REX_HOOK_RAW(sub_82457EE8) {
  if (bf1943::xmas_boss::HudOwned()) return;
  __imp__sub_82457EE8(ctx, base);
}

namespace bf1943 {
void CreateXmasBossOverlay(rex::ui::ImGuiDrawer* drawer) {
  if (!xmas_boss::g_overlay) xmas_boss::g_overlay = new xmas_boss::Overlay(drawer);  // lives for the session
}
}  // namespace bf1943
