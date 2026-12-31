// Santa's Air Raid in a player's game (xmas_coral_client.h; docs/CHRISTMAS-CORAL.md).
//
// The server's state (xmas_coral_shared.h, comms kind 19, ten times a second, from an official Reborn server only) is
// all there is: the match's clock and points, which gifts hang, the crackers' and Santa's clocks on their paths (their
// places worked out here from the same sums, so they fly smoothly between messages), the golden gifts, Krampus's
// depots and the events (a score with who made it, Santa coming, the final minute, the end).
//
// Each frame (the overlay's draw): the things to the renderer (SetBoss, its tree off), no snow (SetEventSnow(0, 0):
// Daybreak's dawn kept, and none of the Christmas event's snow falling or lying), the sounds (made here from sines and
// noise when first wanted: no files; the sleigh's bells heard as it nears), and the HUD: the two teams' points where
// the tickets are, the clock, "+N" pop ups and the score feed with who scored, health bars over what is hurt, the
// depots' markers, Santa's arrow when he is off screen, the banners, and on a draw a ribbon over the game's end of
// round screen.
//
// Nothing here runs without the server's messages: old servers never send kind 19, and a game that is not on an
// official server never takes them (comms.cpp).

#include "xmas_coral_client.h"
#include "xmas_coral_shared.h"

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

namespace bf1943::xmas_coral {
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
    if (said++ < 3) REXLOG_WARN("BF xmas coral: a state message that does not read ({} bytes): dropped", size);
    return;
  }
  std::lock_guard lock(c.mutex);
  if (s.phase != c.said_phase) {
    REXLOG_INFO("BF xmas coral: the server's Santa's Air Raid: phase {} ({:.0f} of {:.0f} s; points {} and {}; team 1 "
                "is {})",
                int(s.phase), s.clock, s.length, s.points[0], s.points[1], (s.flags & 2) ? "Japan" : "the US");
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
  if (c.heard_at > -1e8) REXLOG_INFO("BF xmas coral: left the server: Santa's Air Raid's state dropped");
  Forget();
  c.said_phase = 0xFF;
}

namespace {
float Len3(const float a[3]) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }
float Dist3(const float a[3], const float b[3]) {
  const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
  return Len3(d);
}
}  // namespace

bool DevCamera(float from[3], float to[3]) {
#if defined(BF_DEV_TOOLS)
  static const bool on = [] {
    const char* v = std::getenv("BF_DEV_CORAL_CAM");
    return v && *v == '1';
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
  // BF_DEV_CORAL_BURST=1 with NXR_FRAME_DUMP=<dir>,rain,<frames>: the depot and Santa seen close (25 m, over the
  // island's bushes, and 16 m: Krampus's horns and coal, the reindeer's antlers), frames in a row from 2 s into the
  // first view of each (0.6 s each).
  static const bool burst = [] {
    const char* e = std::getenv("BF_DEV_CORAL_BURST");
    return e && *e == '1';
  }();
  const float near_k = burst ? 0.4f : 1.0f;  // (0.22, 12 m: inside the bushes, run cb1)
  // Views, 8 s each: a gift cluster; chasing a cracker; Santa's sleigh (when he flies: every view is his then);
  // a depot; high over the middle with the islands, the crackers' loops and the depots' beams.
  int v = int(std::fmod(Now() / 8.0, 4.0));
  const bool santa = s.santa.state == kSantaFlying || s.santa.state == kSantaDown || s.santa.state == kSantaComing;
  if (santa && s.santa.state != kSantaComing) v = 10 + int(std::fmod(Now() / 8.0, 2.0));
  float p[3], f[3];
  switch (v) {
    case 0: {
      // The middle cluster of gifts (0 to 4) from 45 m off, a little under.
      const int g = 2;
      GiftAt(g, s.clock + dt, p);
      to[0] = p[0], to[1] = p[1] + 2.0f, to[2] = p[2];
      from[0] = p[0] + 38.0f, from[1] = p[1] - 6.0f, from[2] = p[2] + 26.0f;
      break;
    }
    case 1: {
      int k = 0;
      for (int i = 0; i < kCrackerCount; ++i)
        if (s.crackers[i].state == 0) { k = i; break; }
      CrackerAt(k, s.crackers[k].t + dt, p, f);
      to[0] = p[0], to[1] = p[1], to[2] = p[2];
      from[0] = p[0] - f[0] * 34.0f + f[2] * 10.0f, from[1] = p[1] + 9.0f, from[2] = p[2] - f[2] * 34.0f - f[0] * 10.0f;
      break;
    }
    case 2: {
      const float* site = kDepotSites[0];
      for (const Depot& d : s.depots)
        if (d.state == kDepotStanding) { site = kDepotSites[d.site]; break; }
      to[0] = site[0], to[1] = site[1] + (burst ? 3.0f : 6.0f), to[2] = site[2];
      from[0] = site[0] + 55.0f * near_k, from[1] = site[1] + 32.0f * near_k, from[2] = site[2] + 40.0f * near_k;
      break;
    }
    case 10:
    case 11: {
      const float t = s.santa.state == kSantaFlying ? s.santa.t + dt : 0.0f;
      if (s.santa.state == kSantaDown) {
        std::copy(s.santa.pos, s.santa.pos + 3, p);
        p[1] -= 6.0f * (s.santa.t + dt);
        f[0] = 1, f[1] = 0, f[2] = 0;
      } else {
        SantaAt(s.santa.run, t, p, f);
      }
      to[0] = p[0] + f[0] * 13.0f, to[1] = p[1], to[2] = p[2] + f[2] * 13.0f;
      if (v == 10) {  // beside him
        const float side = burst ? 16.0f : 48.0f;
        from[0] = p[0] + f[2] * side + f[0] * 10.0f, from[1] = p[1] + 6.0f, from[2] = p[2] - f[0] * side + f[2] * 10.0f;
      } else {  // behind, a chasing fighter's view
        from[0] = p[0] - f[0] * 60.0f, from[1] = p[1] + 14.0f, from[2] = p[2] - f[2] * 60.0f;
      }
      break;
    }
    default:
      to[0] = 0, to[1] = kSea, to[2] = 0;
      from[0] = -330.0f, from[1] = 420.0f, from[2] = 380.0f;
      break;
  }
  static int said = -1;
  if (said != v) {
    said = v;
    REXLOG_INFO("BF xmas coral: the test camera's view {}", v);
  }
  if (burst) {
    static int done = 0;  // bit per view: the depot's, Santa's
    static int open = -1;
    static double began = 0;
    const int bit = v == 2 ? 0 : v == 10 ? 1 : -1;
    const double in = std::fmod(Now(), 8.0);
    const bool want = bit >= 0 && !(done & (1 << bit)) && in >= 2.0 && in < 2.6;
    if (want && open != bit) {
      open = bit, began = Now();
      REXLOG_INFO("BF xmas coral: frame burst of view {}", v);
    }
    if (open >= 0 && (!want || Now() - began > 0.6)) done |= 1 << open, open = -1;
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
enum SoundId { kSndPop, kSndBang, kSndHoHo, kSndJingle, kSndBoom, kSndChime, kSndBell, kSndTick, kSndFanfare, kSndCount };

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

// A balloon's pop: a sharp burst of noise, a squeak falling from it.
Sound MakePop() {
  Sound s;
  const size_t n = size_t(0.35f * kRate);
  s.pcm.resize(n);
  std::mt19937 r(21);
  LowPass lp;
  float ph = 0;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    const float burst = (Noise(r) - lp(Noise(r), 900.0f)) * std::exp(-t * 60.0f);
    ph += (1900.0f * std::exp(-t * 9.0f) + 500.0f) / kRate;
    const float squeak = std::sin(2 * kPi * ph) * std::exp(-t * 14.0f) * 0.25f;
    s.pcm[i] = burst * 1.6f + squeak;
  }
  Normalise(s.pcm, 0.8f);
  return s;
}

// A cracker's bang: a snap, its crackle after.
Sound MakeBang() {
  Sound s;
  const size_t n = size_t(0.9f * kRate);
  s.pcm.resize(n);
  std::mt19937 r(31);
  LowPass lp;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / kRate;
    const float snap = Noise(r) * std::exp(-t * 45.0f) * 1.4f;
    const float body = lp(Noise(r), 700.0f) * std::exp(-t * 9.0f) * 2.0f;
    const float crackle = (Noise(r) > 0.985f ? Noise(r) : 0.0f) * std::exp(-t * 3.5f) * 3.0f * (t > 0.06f);
    s.pcm[i] = std::tanh(snap + body + crackle);
  }
  Normalise(s.pcm, 0.85f);
  return s;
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

// Three bright notes up (a point, a golden gift).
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

// A church bell's strike (a banner: Santa coming, the snow, the final minute).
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
    {"pop", 0.8f},  {"cracker", 0.85f}, {"ho_ho_ho", 0.9f}, {"sleigh_bells", 0.7f}, {"boom", 0.95f},
    {"chime", 0.6f}, {"bell", 0.6f},     {"tick", 0.45f},    {"fanfare", 0.75f}};

Sound MakeSound(int id) {
  Sound s;
  if (xmas_sfx::Load(kRecorded[id].name, kRecorded[id].peak, s.pcm)) return s;
  switch (id) {
    case kSndPop: s = MakePop(); break;
    case kSndBang: s = MakeBang(); break;
    case kSndHoHo: s = MakeHoHo(); break;
    case kSndJingle: s = MakeJingle(); break;
    case kSndBoom: s = MakeBoom(1.6f, 52.0f, 2); break;
    case kSndChime: s = MakeChime(1318.5f); break;
    case kSndBell: s = MakeBell(); break;
    case kSndTick: s = MakeTick(); break;
    case kSndFanfare: s = MakeFanfare(); break;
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
    if (xmas_sfx::LogSounds()) REXLOG_INFO("BF xmas coral: sound {} {:.0f} m off (reach {:.0f}): {:.3f}", id, dist, reach, fall);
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
                                                        "Santa's Air Raid's sounds");
    lock.lock();
    if (!stream) {
      g_mix.no_device = true;
      REXLOG_WARN("BF xmas coral: no sound device for its sounds ({}): silent", SDL_GetError());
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
        REXLOG_INFO("BF xmas coral: no state for 5 s: Santa's Air Raid's look gone");
        Forget();
      }
      s = c.st;
      events.swap(c.fresh);
    }
    // The game has no draw: its end of round screen names a winner. After a drawn match, a ribbon over it says so.
    if (s.phase == kOver && s.result == kResultDraw && age < 5.0) draw_at_ = now;
    if (now - draw_at_ < 40.0 && InMatch() && std::strcmp(diagnostics::SceneName(), "end of round") == 0) DrawRibbon(io);
    const bool live = age < 5.0 && s.phase != kOff;
    if (live) Preload();
    SoundIdle(live);
    if (!live) g_hud_owned = false, bars_emptied_ = 0;
    if (!live) {
      if (drawn_) native_x_renderer::SetBoss(native_x_renderer::BossScene{}), drawn_ = false;
      return;
    }
    const float dt = float(std::clamp(age, 0.0, 0.5));  // (the time since the message: its clocks run on)
    const float clock = s.clock + (s.phase == kMatch ? dt : 0.0f);
    // The teams: the player's own on the left of the points (team 1's when not known yet).
    const int team = comms::Team();
    own_ = team == 2 ? 2 : 1;
    team1_japan_ = (s.flags & 2) != 0;
    View v;
    {
      float back[3];
      v.ok = comms::Camera(v.pos, v.r, back);
      if (v.ok) {
        for (int i = 0; i < 3; ++i) v.f[i] = -back[i];
        // up = forward x right (turned up when the game's rows are the other hand)
        v.u[0] = v.f[1] * v.r[2] - v.f[2] * v.r[1], v.u[1] = v.f[2] * v.r[0] - v.f[0] * v.r[2], v.u[2] = v.f[0] * v.r[1] - v.f[1] * v.r[0];
        if (v.u[1] < 0) for (float& x : v.u) x = -x;
        const float fov = g_view_fov.load(std::memory_order_relaxed);
        v.t = std::tan((fov > 0.1f && fov < 3.0f ? fov : 1.2f) * 0.5f);
        v.w = io.DisplaySize.x, v.h = io.DisplaySize.y;
      }
    }

    Effects(s, events, now, clock);
    Scene(s, clock, dt, now);
    // No snow at any point of the round (TekRantGaming, 15 Dec 2026: "Not interested in snow starting us at all now during
    // that particular map"; it fell from 5:00 to 7:30 of a 10 minute match and lay after it). Told every frame all the
    // same: while it is told, christmas.cpp keeps Daybreak's own dawn and none of the event's snow (without it, the
    // event's light snowfall and its lying cover 0.75, on every other event map).
    native_x_renderer::SetEventSnow(0.0f, 0.0f);
    Bells(s, dt, now, v);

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

  // ---- the events: sounds, pop ups, the feed, banners, bursts
  void Effects(const State& s, const std::vector<Event>& events, double now, float clock) {
    for (const Event& e : events) {
      const bool scored = ((e.type >= kEvGift && e.type <= kEvGolden) || e.type == kEvKill) && (e.team == 1 || e.team == 2);
      if (scored) {
        pops_.push_back({int(e.team), int(e.points), now});
        Feed f;
        f.team = e.team, f.points = e.points, f.name = e.name, f.at = now, f.what = e.type;
        feed_.push_front(f);
        if (feed_.size() > 6) feed_.pop_back();
        if (comms::IsMe(e.name)) mine_.push_back({int(e.points), now}), Play(kSndChime, nullptr, 0.55f);
      }
      bursts_.push_back({e.type, {e.pos[0], e.pos[1], e.pos[2]}, now, e.id});
      switch (e.type) {
        case kEvGift: Play(kSndPop, e.pos, 1.0f, 300.0f); break;
        case kEvCracker: Play(kSndBang, e.pos, 1.0f, 500.0f); break;
        case kEvGolden: Play(kSndChime, e.pos, 0.9f, 300.0f), Play(kSndPop, e.pos, 0.8f, 300.0f); break;
        case kEvDepot:
          Play(kSndBoom, e.pos, 1.0f, 900.0f);
          Show(TR("KRAMPUS'S DEPOT DESTROYED"), TRF("{} took 20 points for {}", e.name, SideName(e.team)),
               TeamColour(e.team), now, 3.0, 1);
          break;
        case kEvBomb: Play(kSndBoom, e.pos, 0.8f, 600.0f); break;
        case kEvSanta:
          Play(kSndBoom, e.pos, 1.0f, 1400.0f), Play(kSndHoHo, e.pos, 1.0f, 1400.0f);
          Show(TR("SANTA IS DOWN!"), TRF("{} brought the sleigh down: 50 points for {}", e.name, SideName(e.team)),
               kGoldCol, now, 6.0, 3);
          break;
        case kEvSantaComing:
          Play(kSndBell, nullptr, 0.8f);
          Show(TR("SANTA IS COMING"), TR("His sleigh crosses the sea in 10 seconds: 50 points for the last hit"),
               kGoldCol, now, 6.0, 2);
          break;
        case kEvSantaSpotted:
          Play(kSndHoHo, e.pos, 1.0f, 1400.0f);
          Show(TR("SANTA SPOTTED"), TR("Bring his sleigh down before it leaves the map"), kGoldCol, now, 4.0, 2);
          break;
        case kEvSantaAway:
          Play(kSndHoHo, e.pos, 0.8f, 1400.0f);
          Show(TR("SANTA GOT AWAY"), TR("Nobody brought the sleigh down this time"), kCream, now, 4.0, 2);
          break;
        case kEvSack:
          Play(kSndChime, e.pos, 1.0f, 1400.0f);
          Show(TR("THE SACK SPILLS"), TR("Golden gifts are falling: 3 points each"), kGoldCol, now, 4.0, 2);
          break;
        case kEvHoHo: Play(kSndHoHo, e.pos, 1.0f, 1400.0f); break;
        case kEvDepotNext: Play(kSndTick, e.pos, 0.7f, 700.0f); break;
        case kEvDepotUp: Play(kSndBoom, e.pos, 0.5f, 900.0f); break;
        case kEvSnow: break;  // (no snow since 15 Dec 2026: a server from before says nothing)
        case kEvFinalMinute:
          Play(kSndBell, nullptr, 0.9f);
          Show(TR("FINAL MINUTE"), TR("Every point counts now"), IM_COL32(255, 120, 90, 255), now, 4.0, 2);
          break;
        case kEvStart:
          Play(kSndFanfare, nullptr, 0.6f);
          Show(TR("SANTA'S AIR RAID"),
               TR("Shoot the gifts, crackers, Krampus's depots and Santa's sleigh: the most points in 10 minutes wins"),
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

  // A banner of `rank` replaces one of a lower or equal rank, or one that has run out.
  void Show(const std::string& title, const std::string& line, ImU32 colour, double now, double seconds, int rank) {
    if (now < banner_.until && rank < banner_rank_) return;
    banner_ = {title, line, colour, now, now + seconds};
    banner_rank_ = rank;
  }

  // ---- the renderer's scene
  void Scene(const State& s, float clock, float dt, double now) {
    namespace nxr = native_x_renderer;
    nxr::BossScene b;
    b.on = true;
    b.tree = false;
    const float t = float(std::fmod(now, 10000.0));
    float cam[3] = {}, right[3], back[3];
    const bool have_cam = comms::Camera(cam, right, back);
    auto thing = [&](uint8_t kind, const float p[3], float size, float turn, uint8_t colour) -> nxr::BossScene::Thing& {
      nxr::BossScene::Thing th;
      std::copy(p, p + 3, th.pos);
      th.kind = kind, th.size = size, th.turn = turn, th.colour = colour;
      b.things.push_back(th);
      return b.things.back();
    };
    // The gifts: the far ones as a box and a balloon.
    for (int i = 0; i < kGiftCount; ++i) {
      if (!s.GiftUp(i)) continue;
      float p[3];
      GiftAt(i, clock, p);
      nxr::BossScene::Thing& th = thing(nxr::BossScene::kGift, p, 3.6f, 0.35f * t + float(i), uint8_t(i % 4));
      th.amount = have_cam && Dist3(p, cam) > 420.0f ? 0.0f : 1.0f;
    }
    // The crackers on their loops.
    for (int i = 0; i < kCrackerCount; ++i) {
      if (s.crackers[i].state != 0) continue;
      float p[3], f[3];
      CrackerAt(i, s.crackers[i].t + dt, p, f);
      nxr::BossScene::Thing& th = thing(nxr::BossScene::kCracker, p, 10.0f, 2.2f * t + float(i), uint8_t(i % 4));
      std::copy(f, f + 3, th.fwd);
      th.amount = have_cam && Dist3(p, cam) > 600.0f ? 0.0f : 1.0f;
    }
    // Santa: on his run (coming: already in from beyond the map's edge); shot down, under his parachute; got away,
    // flying on off the map.
    const Santa& sa = s.santa;
    if (sa.state == kSantaComing || sa.state == kSantaFlying || sa.state == kSantaAway) {
      const float st = sa.state == kSantaFlying ? sa.t + dt : sa.state == kSantaComing ? std::min(0.0f, sa.t + dt) : kSantaSeconds + sa.t + dt;
      float p[3], f[3];
      SantaAt(sa.run, st, p, f);
      if (sa.state == kSantaAway) p[1] += 6.0f * (sa.t + dt);  // (climbing away)
      nxr::BossScene::Thing& th = thing(nxr::BossScene::kSleigh, p, 1.0f, t, uint8_t(sa.sack ? 1 : 0));
      std::copy(f, f + 3, th.fwd);
      santa_at_[0] = p[0], santa_at_[1] = p[1], santa_at_[2] = p[2], santa_seen_ = true;
    } else if (sa.state == kSantaDown) {
      const float a = sa.t + dt;
      float p[3] = {sa.pos[0], std::max(kSea + 2.0f, sa.pos[1] - 7.0f * a), sa.pos[2]};
      thing(nxr::BossScene::kChute, p, 6.0f, float(sa.run), 0);
      if (a < 1.6f) thing(nxr::BossScene::kBlast, sa.pos, 30.0f, a / 1.6f, 1);
      // His sleigh and team, tumbling down ahead of him.
      float q[3] = {sa.pos[0] + 12.0f * a, sa.pos[1] - 4.0f * a * a, sa.pos[2] + 8.0f * a};
      if (q[1] > kSea) {
        nxr::BossScene::Thing& th = thing(nxr::BossScene::kSleigh, q, 1.0f, t * 3.0f, 1);
        th.fwd[0] = 0.55f, th.fwd[1] = -0.6f, th.fwd[2] = 0.58f;
      } else if (!splashed_) {
        splashed_ = true;
      }
      santa_at_[0] = p[0], santa_at_[1] = p[1], santa_at_[2] = p[2], santa_seen_ = true;
    } else {
      santa_seen_ = false, splashed_ = false;
    }
    // The golden gifts under their parachutes.
    for (const Golden& g : s.golden) {
      if (g.state != 0) continue;
      float p[3];
      GoldenAt(g, g.age + dt, p);
      thing(nxr::BossScene::kChute, p, 2.6f, float(g.id), 1);
    }
    // Krampus's depots: rising (a gold beam, the depot growing out of the ground over its last 3 s), standing (a red
    // beam over it), wrecked (coal flung out, then gone).
    for (const Depot& d : s.depots) {
      const float* site = kDepotSites[d.site];
      const float a = d.t + dt;
      if (d.state == kDepotComing) {
        thing(nxr::BossScene::kBeam, site, kBeamHeight * 1.4f, float(d.site), 1).amount = 0.5f + 0.5f * Smooth(0.0f, 3.0f, a);
        const float grow = Smooth(kRespawn - 3.0f, kRespawn, a);
        if (grow > 0.0f) {
          float p[3] = {site[0], site[1] - kDepotRadius * 1.2f * (1.0f - grow), site[2]};
          thing(nxr::BossScene::kDepot, p, kDepotRadius, 1.3f * float(d.site), 0).amount = 1.0f;
        }
      } else if (d.state == kDepotStanding) {
        thing(nxr::BossScene::kDepot, site, kDepotRadius, 1.3f * float(d.site), 0).amount = d.max > 0 ? d.hp / d.max : 1.0f;
        thing(nxr::BossScene::kBeam, site, kBeamHeight, float(d.site), 0).amount = 0.45f;
      } else if (a < 2.5f) {
        const float p[3] = {site[0], site[1] + 3.0f, site[2]};
        thing(nxr::BossScene::kCoal, p, 30.0f, a / 2.5f, uint8_t(d.site));
        if (a < 1.6f) thing(nxr::BossScene::kBlast, p, 26.0f, a / 1.6f, uint8_t(d.site));
      }
    }
    // The events' bursts: a gift's sparks, a cracker's confetti and its crown tumbling down, a bomb's blast.
    for (const Burst& e : bursts_) {
      const float a = float(now - e.at);
      switch (e.type) {
        case kEvGift:
        case kEvGolden:
          if (a < 1.3f) thing(nxr::BossScene::kSparks, e.pos, e.type == kEvGolden ? 16.0f : 10.0f, a / 1.3f, uint8_t(e.id));
          break;
        case kEvCracker:
          if (a < 2.2f) thing(nxr::BossScene::kConfetti, e.pos, 22.0f, a / 2.2f, uint8_t(e.id));
          if (a < 5.0f) {
            const float p[3] = {e.pos[0] + 2.0f * a, e.pos[1] - 3.2f * a + 2.0f * std::min(a, 0.6f), e.pos[2] + 1.5f * a};
            thing(nxr::BossScene::kCrown, p, 2.4f, 2.5f * a + float(e.id), uint8_t(e.id % 4));
          }
          break;
        case kEvBomb:
          if (a < 1.6f) thing(nxr::BossScene::kBlast, e.pos, 16.0f, a / 1.6f, uint8_t(e.id));
          break;
        default:
          break;
      }
    }
    nxr::SetBoss(b);
    drawn_ = true;
  }

  // ---- the sleigh's bells: heard within 700 m, louder as it nears; a "ho ho ho" now and then from the server
  void Bells(const State& s, float dt, double now, const View& v) {
    (void)dt;
    if (!santa_seen_ || !v.ok || s.santa.state == kSantaDown) return;
    const float d = Dist3(santa_at_, v.pos);
    if (d > 700.0f || now - jingled_ < 0.95) return;
    jingled_ = now;
    Play(kSndJingle, santa_at_, 0.25f + 0.75f * (1.0f - d / 700.0f), 900.0f);
  }

  // ---- the HUD, in the game's own manner (TekRantGaming, 13 Dec 2026: "fit the event's UI into the game's
  // pre-existing UI"; xmas_hud.h): the points in the game's own ticket bars (theirs hidden while the mode runs), the
  // clock where every match's clock is, the game's fonts and lettering, its flags, diamond and arrow for the markers,
  // its name tag bar over things in the world, its brush plate for the draw. Places on the game's 1280 x 720 HUD stage:
  // its ticket bars at x 456..636 and 644..824, y 58..75 (measured on run u0boss).
  static std::string ClockText(float seconds) {
    const int s = std::max(0, int(std::ceil(seconds)));
    char b[16];
    std::snprintf(b, sizeof(b), "%d:%02d", s / 60, s % 60);
    return b;
  }
  // A small health bar over a world point (when on screen and within reach): the game's name tag bar.
  void WorldBar(ImDrawList* d, const View& v, const float p[3], float lift, float fill, ImU32 col, float reach, float u) {
    const float q[3] = {p[0], p[1] + lift, p[2]};
    ImVec2 at;
    float z = 0;
    if (!v.Project(q, at, &z) || z > reach) return;
    const float w = std::clamp(46.0f * u * (220.0f / std::max(z, 60.0f)), 26.0f * u, 64.0f * u);
    hud::TagBar(d, at, w, fill, col);
  }
  // A marker for a place: the game's icon and its distance; off screen (with `edge`), the game's arrow at the screen's
  // edge turned to it.
  void Marker(ImDrawList* d, const View& v, const float p[3], const char* icon, ImU32 col, const std::string& label, float u, bool edge) {
    ImVec2 at;
    float z = 0;
    const bool on = v.Project(p, at, &z) && at.x > 0 && at.x < v.w && at.y > 0 && at.y < v.h;
    const float dist = Dist3(p, v.pos);
    if (on) {
      if (dist < 70.0f) return;
      const std::string text = label.empty() ? std::to_string(int(dist)) + " m" : label + "  " + std::to_string(int(dist)) + " m";
      hud::MarkerOn(d, at, u, icon, col, text, 18 * u);
      return;
    }
    if (!edge || !v.ok) return;
    // Off screen: its way round the screen's middle (behind: mirrored), at the edge.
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

    // The world's marks first (under the rest): the game's name tag bars, the depots as targets (the game's tagged
    // vehicle corners), Santa as the objective (its gold diamond) with the game's arrow when off screen.
    for (int i = 0; i < kCrackerCount; ++i) {
      if (s.crackers[i].state != 0) continue;
      float p[3], fw[3];
      CrackerAt(i, s.crackers[i].t + dt, p, fw);
      WorldBar(d, v, p, 7.0f, s.crackers[i].hp, hud::kGold, 650.0f, u);
    }
    for (const Depot& dp : s.depots) {
      const float* site = kDepotSites[dp.site];
      const float top[3] = {site[0], site[1] + 12.0f, site[2]};
      if (dp.state == kDepotStanding) {
        WorldBar(d, v, site, 16.0f, dp.max > 0 ? dp.hp / dp.max : 1.0f, hud::kRed, 1200.0f, u);
        Marker(d, v, top, "world_corners", hud::WithAlpha(hud::kRed, 235), TR("DEPOT"), u, false);
      } else if (dp.state == kDepotComing) {
        Marker(d, v, top, "world_corners", hud::WithAlpha(hud::kGold, 220), TRF("NEXT DEPOT {}", ClockText(kRespawn - dp.t - dt)), u, false);
      }
    }
    if (santa_seen_ && (s.santa.state == kSantaFlying || s.santa.state == kSantaComing)) {
      WorldBar(d, v, santa_at_, 12.0f, s.santa.max > 0 ? s.santa.hp / s.santa.max : 1.0f, hud::kGold, 900.0f, u);
      Marker(d, v, santa_at_, "world_diamond", hud::WithAlpha(IM_COL32(255, 255, 255, 255), int(200 + 55 * pulse)), TR("SANTA"), u, true);
    }

    // The points where the game's ticket bars are (hidden while the mode runs), as Present Run's (D614): TekRantGaming,
    // 14 Dec 2026, "the Eojima UI that we now have would work extremely well on our Coral C Christmas event. Instead
    // of gift delivered, we could just say points earned". "POINTS EARNED" in the game's message lettering, under it
    // the countdown in the match clock's lettering between each team's points in the game's figures, each beside its
    // nation's small flag (the ticket bars' own), the player's team on the left. No bars.
    {
      const int pa = s.points[own_ - 1], pb = s.points[other - 1];
      hud::Centred(d, hud::Face::kText, 11 * u, cx, st.At(0, 40).y, hud::kInk, TR("POINTS EARNED"), 0.6f * u);
      // The clock (world_sync.cpp's stays hidden while the mode runs): red and pulsing in the final minute.
      const float left = s.length - clock;
      const bool final = s.phase == kMatch && left <= kFinalMinute;
      const std::string ct = s.phase == kMatch ? ClockText(left) : ClockText(0);
      const float y = st.At(0, 64).y, cap = 20 * u;
      const float cw = ClockAt(d, io, ct, y, final ? hud::WithAlpha(hud::kRed, int(170 + 85 * pulse)) : IM_COL32(240, 238, 228, 255));
      // (white with the dark edge, as the game's own ammo count: dark figures were lost on Santa's Air Raid's dusk sky,
      // run u1coral)
      const float xl = cx - cw * 0.5f - 18 * u, xr = cx + cw * 0.5f + 18 * u;
      const float wa = hud::Right(d, hud::Face::kNumbers, cap, xl, y - cap * 0.5f, hud::kWhite, std::to_string(pa), 0.4f * u);
      const float wb = hud::Text(d, hud::Face::kNumbers, cap, ImVec2(xr, y - cap * 0.5f), hud::kWhite, std::to_string(pb), 0.4f * u);
      hud::Icon(d, UsTeam(own_) ? "hud_flag_us" : "hud_flag_jp", ImVec2(xl - wa - 16 * u, y), 11 * u);
      hud::Icon(d, UsTeam(other) ? "hud_flag_us" : "hud_flag_jp", ImVec2(xr + wb + 16 * u, y), 11 * u);
      // "+N" rising beside each side's points, in its HUD colour.
      for (const Pop& p : pops_) {
        const float a = float(now - p.at);
        const int alpha = int(255 * (1.0f - Smooth(1.4f, 2.4f, a)));
        const bool mine = p.team == own_;
        const std::string t = "+" + std::to_string(p.points);
        const float tcap = 12 * u, rise = 16 * u * std::min(1.0f, a * 1.5f);
        const float off = (mine ? wa : wb) + 30 * u;  // (past the points and their flag)
        if (mine) hud::Right(d, hud::Face::kNumbers, tcap, xl - off, y - tcap * 0.5f - rise, hud::WithAlpha(hud::kBlue, alpha), t, 0.4f * u);
        else hud::Text(d, hud::Face::kNumbers, tcap, ImVec2(xr + off, y - tcap * 0.5f - rise), hud::WithAlpha(hud::kRed, alpha), t, 0.4f * u);
      }
      // Right of the game's flag row, where the boss fight's "THE TREE WAKES IN" is: what is next (Santa's run; the
      // snow too until 15 Dec 2026), in the HUD's lettering. (Under the row the game's "... CAPTURED" lines ran into it,
      // run u6pres.)
      std::string next;
      const float k = s.length / kMatchSeconds;
      for (float run : kSantaRuns) {
        const float in = run * k - clock;
        if (in > 0 && in < 60.0f && s.santa.state == kSantaNone) { next = TRF("SANTA IN {}", ClockText(in)); break; }
      }
      if (!next.empty()) hud::Text(d, hud::Face::kText, 11 * u, st.At(727, 84), hud::kInk, next, 0.6f * u);
    }

    // Santa's health while he flies, under the game's flag row: the game's bar frame with the objective's gold.
    if (s.santa.state == kSantaFlying) {
      const float bw = 300 * u, x0 = cx - bw * 0.5f, y0 = st.At(0, 184).y;
      hud::Centred(d, hud::Face::kHeadline, 12 * u, cx, y0 - 16 * u, hud::kInk, TR("SANTA'S SLEIGH"), 0.6f * u);
      hud::Bar(d, ImVec2(x0, y0), ImVec2(x0 + bw, y0 + 17 * u), s.santa.max > 0 ? s.santa.hp / s.santa.max : 0.0f, hud::kGold);
      hud::Text(d, hud::Face::kText, 11 * u, ImVec2(x0 + bw + 7 * u, y0 + 3 * u), hud::kInk, ClockText(kSantaSeconds - s.santa.t - dt), 0.4f * u);
    }

    // The score feed, right side, in the game's message lettering (no boxes): the side's small flag, the name in its
    // HUD colour, then what it scored.
    {
      float y = st.At(0, 180).y;
      const float x1 = W - 18 * u, cap = 11 * u;
      for (const Feed& fe : feed_) {
        const float a = float(now - fe.at);
        const int alpha = int(255 * (1.0f - Smooth(5.5f, 7.0f, a)));
        const char* what = fe.what == kEvGift ? N_("GIFT") : fe.what == kEvCracker ? N_("CRACKER") : fe.what == kEvDepot ? N_("DEPOT")
                         : fe.what == kEvSanta ? N_("SANTA") : fe.what == kEvKill ? N_("KILL") : N_("GOLDEN GIFT");
        const std::string pts = "+" + std::to_string(fe.points) + "  " + TR(what);
        const bool mine = fe.team == own_;
        const float pw = hud::Right(d, hud::Face::kText, cap, x1, y, hud::WithAlpha(hud::kInk, alpha), pts, 0.4f * u);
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

    // The banner, in the game's capture message manner: its title in Artbrush, its line under it, no box; in and out
    // over half a second.
    if (now < banner_.until) {
      const float a = std::min(Smooth(0.0f, 0.4f, float(now - banner_.from)), 1.0f - Smooth(-0.6f, 0.0f, float(now - banner_.until)));
      hud::Banner(d, cx, st.At(0, 241).y, u, banner_.title, banner_.line, banner_.colour, int(255 * std::clamp(a, 0.0f, 1.0f)),
                  760 * u);  // (under the game's own round messages)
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

  // A drawn match's ribbon over the game's end of round screen, across its foot; and over the game's own headline
  // (it names a winner: the game has no draw) the game's black brush plate on its slant saying it was a draw. The
  // headline's place is the end of round screen's own on a 1280 x 720 stage, fitted whole to the screen and centred as
  // the game's menus are.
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
      // (turned to the plate's slant about its middle)
      const float ang = std::atan2(96.0f - 168.0f, 1092.0f - 436.0f), cs = std::cos(ang), sn = std::sin(ang);
      for (int i = first; i < d->VtxBuffer.Size; ++i) {
        ImVec2& p = d->VtxBuffer[i].pos;
        const float x = p.x - mid.x, y = p.y - mid.y;
        p = ImVec2(mid.x + x * cs - y * sn, mid.y + x * sn + y * cs);
      }
    }
    // Across the foot: the game's brush plate, its title in Artbrush and its line in Eurostile.
    const std::string title = TR("A DRAW: CHRISTMAS IS SHARED");
    const std::string line = TR("Both teams finished Santa's Air Raid on the same points. Nobody lost this round");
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
  Banner banner_;
  int banner_rank_ = 0;
  double draw_at_ = -1e9, jingled_ = -1e9;
  float santa_at_[3] = {};
  bool santa_seen_ = false, splashed_ = false;
  int own_ = 1, ticked_ = -1;
  bool team1_japan_ = false;
  bool drawn_ = false;
  int bars_emptied_ = 0;     // the game's ticket bars emptied since the player entered the playing scene (0-2)
  double bars_since_ = 0.0;  // when that was
};

Overlay* g_overlay = nullptr;

}  // namespace
}  // namespace bf1943::xmas_coral

namespace bf1943::xmas_coral {
bool HudOwned() { return g_hud_owned.load(); }
}  // namespace bf1943::xmas_coral

namespace bf1943 {
void CreateXmasCoralOverlay(rex::ui::ImGuiDrawer* drawer) {
  if (!xmas_coral::g_overlay) xmas_coral::g_overlay = new xmas_coral::Overlay(drawer);  // lives for the session
}
}  // namespace bf1943
