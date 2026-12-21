// SPDX-License-Identifier: MIT OR Apache-2.0
// Copyright (c) 2026 Bryan J. Amrein (ZALIAS™).
//
// NativeXRenderer - the 1943 maps' Christmas event (D316; christmas.h).

#include "christmas.h"
#include "xmas_boss.h"  // BossStormNow (D426)

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <mutex>
#include <cmath>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>  // NightRoom
#include "glsl.h"
#include "terrain.h"  // TerrainFrame
#include "sky.h"    // SkyLightUnderClouds
#include "christmas_models.h"  // D417
#include "christmas_textures.h"  // D601
#include "Sampler.h"

using namespace Diligent;

namespace native_x_renderer {

// ---------------------------------------------------------------------------------------------------------------
// The switch.

namespace {
std::atomic<bool> g_on_now{false};  // ChristmasOn's last answer, for the game's thread (ChristmasBlast)
}  // namespace

// The event server decides (TekRantGaming, 9 Dec 2026: "it's purely going to be enabled or disabled through access to
// an event server, much like how we controlled the previous community event server"): no date and no setting of the
// player's. SetChristmas comes from the game's comms (an official server's kEvents); off at the start and off the
// server.
namespace {
std::atomic<bool> g_server_on{false};
}  // namespace

void ClearGroundWeather(const char* why);  // (native_x_renderer.h, D640)
void SetChristmas(bool on) {
  if (g_server_on.exchange(on) != on) {
    REXLOG_INFO("[native_x_renderer] Christmas event (D316): {} (the event server)", on ? "on" : "off");
    if (!on) ClearGroundWeather("the Christmas event is off: its snow goes with it");  // D640
  }
}

bool ChristmasOn() {
  const bool on = g_server_on.load(std::memory_order_relaxed);
  g_on_now.store(on, std::memory_order_relaxed);
  return on;
}

// ---------------------------------------------------------------------------------------------------------------
// D317: the weather preset "Christmas" (the user, 8 Dec 2026: "Interactive snow on ground, light overcast snow fall,
// dusk time"). The weather model's state quantities set while the event is on: the hour held at dusk, a light overcast,
// the light snow's own fall (D298's rain_here, at a temperature where all of it is snow, D302) and its lying cover.

// Santa's Air Raid's snow (SetEventSnow): its amounts and when last set.
namespace {
std::mutex g_event_snow_mutex;
float g_event_fall = 0.0f, g_event_cover = 0.0f;
std::chrono::steady_clock::time_point g_event_snow_at{};
bool EventSnow(float* fall, float* cover) {
  std::lock_guard lock(g_event_snow_mutex);
  if (g_event_snow_at == std::chrono::steady_clock::time_point{} ||
      std::chrono::steady_clock::now() - g_event_snow_at > std::chrono::seconds(1))
    return false;
  *fall = g_event_fall, *cover = g_event_cover;
  return true;
}
}  // namespace

void SetEventSnow(float fall, float cover) {
  std::lock_guard lock(g_event_snow_mutex);
  const bool fresh = g_event_snow_at == std::chrono::steady_clock::time_point{} ||
                     std::chrono::steady_clock::now() - g_event_snow_at > std::chrono::seconds(1);
  g_event_fall = std::isfinite(fall) ? std::clamp(fall, 0.0f, 1.0f) : 0.0f;
  g_event_cover = std::isfinite(cover) ? std::clamp(cover, 0.0f, 0.75f) : 0.0f;
  g_event_snow_at = std::chrono::steady_clock::now();
  if (fresh) REXLOG_INFO("[native_x_renderer] Christmas: Santa's Air Raid's weather (the host's world, its own snow)");
}

// D545 (the user: "Christmas event snow weather have dynamic storm enabled following our new dynamic storm rules"):
// the host runs the event's blizzard as a dynamic storm (gmhost.py's christmas_storm), so its clouds, weather, wind and
// fog are taken as the match sends them, the hour, the cold and the lying snow still the event's. A host that sends
// no falling snow (one from before, or --no-christmas-storm) keeps the event's own overcast. The boss's hurricane
// (D426) still darkens it at the least to its own. native_x_renderer_christmas_storm, once a frame.
namespace {
std::atomic<bool> g_christmas_storm{true};
bool HostStorm(const WorldState& w) {
  return g_christmas_storm.load(std::memory_order_relaxed) && w.valid && w.weather >= 0.55f;
}
std::atomic<bool> g_host_storm_now{false};  // HostStorm's last answer, for ChristmasWeather
std::atomic<bool> g_boss_sunny_now{false};  // D610: ChristmasWorld drew the boss round's own weather, for ChristmasWeather
constexpr float kBossSnowFall = 0.12f;      // D610: the boss round's light snowfall (rain_here; Santa's Air Raid's most 0.34)
constexpr float kPresentSnowFall = 0.16f;   // D613: Present Run's, a little more
std::atomic<float> g_sunny_fall{0.0f};      // the sunny round's snowfall now (ChristmasWeather)
}  // namespace

// D611: the Christmas light show's dusk (below): how far the boss round's sky has gone to it, 0 to 1.
Disco DiscoNow();  // (community_show.cpp, or sky.cpp's none)
static float ShowDusk() {
  using Clock = std::chrono::steady_clock;
  static float dusk = 0.0f;
  static Clock::time_point at = Clock::now();
  const Clock::time_point now = Clock::now();
  const float dt = std::clamp(std::chrono::duration<float>(now - at).count(), 0.0f, 0.25f);
  at = now;
  const Disco d = DiscoNow();
  const bool on = d.show == 4 && d.show_amount > 0.001f;
  dusk = std::clamp(dusk + (on ? dt : -dt) / 2.5f, 0.0f, 1.0f);  // 2.5 s each way (the song's own 2.5 s of quiet first)
  return dusk;
}

namespace {
std::atomic<bool> g_christmas_snow_bursts{false};
}
void SetChristmasSnowBursts(bool on) { g_christmas_snow_bursts.store(on, std::memory_order_relaxed); }
bool ChristmasSnowBursts() { return g_christmas_snow_bursts.load(std::memory_order_relaxed); }
void SetChristmasStorm(bool on) { g_christmas_storm.store(on, std::memory_order_relaxed); }

void ChristmasWorld(WorldState& w) {
  if (!ChristmasOn()) return;
  float fall = 0.0f, cover = 0.0f;
  if (EventSnow(&fall, &cover)) {
    // Santa's Air Raid: the host's own hour and sky (Daybreak's dawn), the clouds gathering as the snow falls.
    w.cloud_cover = std::max(w.cloud_cover, 0.65f * fall);
    w.weather = std::max(w.weather, 0.22f * fall);
    return;
  }
  // D609 (TekRantGaming, 14 Dec 2026: an admin on the event server "can play around with time of day and weather"): once
  // the match's admin has set the world (the host's flag 8 on a server that is not Night Ops or Daybreak), its hour,
  // clouds, weather and fog are drawn as the host sends them; the cold and the lying snow stay the event's.
  static std::atomic<int> said{-1};
  const bool admin = w.valid && w.admin_held;
  if (said.exchange(admin ? 1 : 0) != (admin ? 1 : 0))
    REXLOG_INFO("[native_x_renderer] Christmas (D609): {}", admin ? "an admin set the world: the host's hour and weather"
                                                                   : "the event's own hour and weather");
  if (admin) {
    g_host_storm_now.store(true, std::memory_order_relaxed), g_boss_sunny_now.store(false, std::memory_order_relaxed);
    return;
  }
  // D610 (TekRantGaming, 14 Dec 2026: the boss fight's weather was "too intense": "a nice Sunny day with light
  // snowfall"): a boss round (every phase of it) is early afternoon sun under a few fair weather clouds, no fog, no storm
  // and no lightning, a light snow falling everywhere (ChristmasWeather). The host's storm is not taken (the host stops
  // it in boss rounds too) and the boss's hurricane (stage 3) no longer darkens the whole sky: its own clouds, shards
  // and lightning over the tree stay the fight's.
  // D613: a Present Run round (Iwo Jima) has its own: a low late afternoon sun (15:45), a little more cloud and snow.
  const bool boss_round = BossRoundNow(), present_round = !boss_round && PresentRoundNow();
  const bool sunny = boss_round || present_round;
  static std::atomic<int> said_sunny{-1};
  const int kind = boss_round ? 1 : present_round ? 2 : 0;
  if (said_sunny.exchange(kind) != kind)
    REXLOG_INFO("[native_x_renderer] Christmas (D610, D613): {}",
                kind == 1   ? "a boss round: a sunny day with light snowfall"
                : kind == 2 ? "a Present Run round: a late afternoon's sun with light snowfall"
                            : "not a boss or Present Run round: the event's own weather");
  g_boss_sunny_now.store(sunny, std::memory_order_relaxed);
  g_sunny_fall.store(present_round ? kPresentSnowFall : kBossSnowFall, std::memory_order_relaxed);
  if (present_round) {
    g_host_storm_now.store(false, std::memory_order_relaxed);
    w.day_night = true, w.day_minutes = 0.0, w.hour = 15.75;
    w.cloud_cover = 0.32f, w.weather = 0.05f, w.storm = 0.0f, w.storm_none = true, w.fog = 0.0f, w.ground_fog = 0.0f;
    w.wind = std::min(w.wind, 0.3f);
    return;
  }
  if (sunny) {
    g_host_storm_now.store(false, std::memory_order_relaxed);
    // D611: while the Christmas light show plays (Kinetic Krampus at the countdown's 7:00), night falls (TekRantGaming,
    // 14 Dec 2026: "just before the song begins ... a smooth kind of transition to go to the night, play the song with
    // the light show, and then at the end ... back up to day ... within the space of a couple of seconds ... nice
    // gradual"): 2.5 s each way, eased in and out (the song's file starts with 2.5 s of quiet, so the night is in
    // before its first note).
    const float dusk = ShowDusk(), e = dusk * dusk * dusk * (dusk * (dusk * 6.0f - 15.0f) + 10.0f);
    w.day_night = true, w.day_minutes = 0.0, w.hour = 13.0 + (18.6 - 13.0) * e;
    w.cloud_cover = 0.2f, w.weather = 0.0f, w.storm = 0.0f, w.storm_none = true, w.fog = 0.0f, w.ground_fog = 0.0f;
    w.wind = std::min(w.wind, 0.25f);
    return;
  }
  w.day_night = true, w.day_minutes = 0.0, w.hour = 17.17;
  // D426: the boss's hurricane (stage 3) darkens it: heavier cloud, more weather (kept under the storm's own lightning,
  // which is the match's: the boss's strikes are its own).
  const float boss = BossStormNow();
  const bool host = HostStorm(w);
  g_host_storm_now.store(host, std::memory_order_relaxed);
  if (host) {  // D545: the host's blizzard
    if (boss > 0.0f)
      w.cloud_cover = std::max(w.cloud_cover, 0.75f + 0.2f * boss), w.weather = std::max(w.weather, 0.3f + 0.22f * boss);
    return;
  }
  // D636 (15 Dec 2026, the Guadalcanal CTF round on the test server: 76 FPS against 108 on Wake): the event's own weather
  // has no storm (as its storm = 0 here always meant), but renderer.cpp's World() made the storm from the weather after
  // this, so its 30% (a storm's from 25%) put a thunderstorm 3 to 4 km off the map every round that was neither boss nor
  // Present Run nor the host's blizzard: its far snow curtains marched at 20 steps instead of 12 with a weather texture
  // look each, its fluid clouds stepped, its field in the clouds' march. storm_none keeps it off; the weather at the
  // eye is the same (the storm's "outside", 15%, as before: the storm never reached the map).
  w.cloud_cover = 0.75f + 0.2f * boss, w.weather = 0.3f + 0.22f * boss, w.storm = 0.0f, w.storm_none = true;
}

void ChristmasWeather(float* temperature, float* snow_cover, float* rain_here) {
  if (!ChristmasOn()) return;
  if (temperature && !(*temperature <= -3.0f)) *temperature = -3.0f;
  float fall = 0.0f, cover = 0.0f;
  if (EventSnow(&fall, &cover)) {
    if (snow_cover) *snow_cover = cover;
    if (rain_here) *rain_here = 0.34f * fall;
    return;
  }
  if (snow_cover) *snow_cover = 0.75f;
  if (g_boss_sunny_now.load(std::memory_order_relaxed)) {  // D610, D613: the sunny round's light snowfall
    if (rain_here) *rain_here = g_sunny_fall.load(std::memory_order_relaxed);
    return;
  }
  // D545: under the host's blizzard the snow falls where its clouds and storm are (rain_here as the player set it,
  // -1 by default); the boss's storm still drives it at the least to its own.
  const float boss = BossStormNow();
  if (g_host_storm_now.load(std::memory_order_relaxed)) {
    if (rain_here && boss > 0.0f) *rain_here = std::max(*rain_here, 0.3f + 0.35f * boss);
    return;
  }
  if (rain_here) *rain_here = 0.3f + 0.35f * boss;  // D426: the snow driving in the boss's storm
}

// ---------------------------------------------------------------------------------------------------------------
// D318: the blasts that cleared the snow: the newest 48, each kept until it has filled in again (kRefill seconds).

namespace {
struct Crater {
  float at[3], radius;
  double when;
  uint32_t seed;
};
constexpr double kRefill = 180.0;
constexpr size_t kMaxCraters = 48;
std::mutex g_craters_mutex;
std::vector<Crater> g_craters;
uint32_t g_crater_seed = 0;
double Seconds() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
}  // namespace

void ChristmasBlast(const float position[3], float radius) {
  if (!position || !g_on_now.load(std::memory_order_relaxed)) return;
  if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]) || !std::isfinite(radius))
    return;
  Crater c;
  std::memcpy(c.at, position, sizeof(c.at));
  c.radius = std::clamp(radius, 1.5f, 12.0f);
  c.when = Seconds();
  std::lock_guard lock(g_craters_mutex);
  c.seed = ++g_crater_seed * 2654435761u;
  if (g_craters.size() >= kMaxCraters) g_craters.erase(g_craters.begin());
  g_craters.push_back(c);
}

// ---------------------------------------------------------------------------------------------------------------
// The meshes: every vertex three vec4: its offset from its anchor and its colour kind; its anchor and whether the
// anchor is put on the terrain (1); its normal and how much it glows.

namespace {

enum Kind { kSnow, kCarrot, kCoal, kStick, kFir, kTrunk, kRed, kGold, kBlue, kSilver, kStar, kTinsel, kTinselSilver, kGreen };

struct V3 {
  float x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 Norm(V3 a) {
  const float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
  return l > 1e-6f ? a * (1.0f / l) : V3{0, 1, 0};
}

struct Mesh {
  std::vector<float> data;
  V3 anchor;
  float snap = 0;
  void Vert(V3 p, V3 n, int kind, float glow) {
    const float v[12] = {p.x, p.y, p.z, float(kind), anchor.x, anchor.y, anchor.z, snap, n.x, n.y, n.z, glow};
    data.insert(data.end(), v, v + 12);
  }
  // A sphere (its height squashed by sy).
  void Sphere(V3 c, float r, int slices, int stacks, int kind, float glow = 0, float sy = 1) {
    const float pi = 3.14159265f;
    auto at = [&](int i, int j, V3& p, V3& n) {
      const float th = pi * float(i) / float(stacks), ph = 2 * pi * float(j) / float(slices);
      n = {std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph)};
      p = c + V3{n.x * r, n.y * r * sy, n.z * r};
    };
    for (int i = 0; i < stacks; ++i)
      for (int j = 0; j < slices; ++j) {
        V3 p[4], n[4];
        at(i, j, p[0], n[0]), at(i + 1, j, p[1], n[1]), at(i + 1, j + 1, p[2], n[2]), at(i, j + 1, p[3], n[3]);
        for (int k : {0, 1, 2, 0, 2, 3}) Vert(p[k], n[k], kind, glow);
      }
  }
  // A cone from its base's middle along `axis` (unit), with its base closed.
  void Cone(V3 base, V3 axis, float len, float r, int slices, int kind, float glow = 0) {
    const V3 a = Norm(axis), side = Norm(Cross(std::abs(a.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}, a)), up = Cross(a, side);
    const V3 tip = base + a * len;
    for (int j = 0; j < slices; ++j) {
      const float p0 = 6.2831853f * float(j) / float(slices), p1 = 6.2831853f * float(j + 1) / float(slices);
      const V3 d0 = side * std::cos(p0) + up * std::sin(p0), d1 = side * std::cos(p1) + up * std::sin(p1);
      const V3 n0 = Norm(d0 * len + a * r), n1 = Norm(d1 * len + a * r), nt = Norm((d0 + d1) * (0.5f * len) + a * r);
      Vert(base + d0 * r, n0, kind, glow), Vert(base + d1 * r, n1, kind, glow), Vert(tip, nt, kind, glow);
      const V3 down = a * -1.0f;
      Vert(base, down, kind, glow), Vert(base + d1 * r, down, kind, glow), Vert(base + d0 * r, down, kind, glow);
    }
  }
  // An open tube (a stick, a trunk).
  void Tube(V3 base, V3 axis, float len, float r, int slices, int kind) {
    const V3 a = Norm(axis), side = Norm(Cross(std::abs(a.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}, a)), up = Cross(a, side);
    for (int j = 0; j < slices; ++j) {
      const float p0 = 6.2831853f * float(j) / float(slices), p1 = 6.2831853f * float(j + 1) / float(slices);
      const V3 d0 = side * std::cos(p0) + up * std::sin(p0), d1 = side * std::cos(p1) + up * std::sin(p1);
      const V3 b0 = base + d0 * r, b1 = base + d1 * r, t0 = b0 + a * len, t1 = b1 + a * len;
      Vert(b0, d0, kind, 0), Vert(b1, d1, kind, 0), Vert(t1, d1, kind, 0);
      Vert(b0, d0, kind, 0), Vert(t1, d1, kind, 0), Vert(t0, d0, kind, 0);
    }
  }
  // D317: a small bulb (an octahedron, eight faces).
  void Gem(V3 c, float r, int kind, float glow) {
    const V3 p[6] = {{r, 0, 0}, {-r, 0, 0}, {0, r, 0}, {0, -r, 0}, {0, 0, r}, {0, 0, -r}};
    for (int x : {0, 1})
      for (int y : {2, 3})
        for (int z : {4, 5}) {
          const V3 n = Norm(p[x] + p[y] + p[z]);
          Vert(c + p[x], n, kind, glow), Vert(c + p[y], n, kind, glow), Vert(c + p[z], n, kind, glow);
        }
  }
};

// D317: a garland of tinsel with bulbs hanging from a to b (offsets from the mesh's anchor): a twisted ribbon 16 cm wide
// along a sag of 6% of its length, a bulb every 1.5 m a little under it, in four colours, each twinkling slowly on its own
// beat (glow 3 to 4: its fraction the beat's phase, kPS).
// (D539: each bulb also into `lights`, if given: where it hangs in the world, its colour and its beat, 5 floats.)
void Garland(Mesh& m, V3 a, V3 b, uint32_t seed, bool silver, std::vector<float>* lights = nullptr) {
  const V3 d = b - a;
  const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
  if (len < 1.0f) return;
  const float sag = 0.06f * len;
  const int segs = std::max(2, int(len / 0.5f));
  const V3 along = Norm(d), side = Norm(Cross(V3{0, 1, 0}, along));
  auto at = [&](float s) { return a + d * s + V3{0, -sag * 4.0f * s * (1.0f - s), 0}; };
  const int kind = silver ? kTinselSilver : kTinsel;
  for (int i = 0; i < segs; ++i) {
    const float s0 = float(i) / float(segs), s1 = float(i + 1) / float(segs);
    const float t0 = s0 * len * 2.2f, t1 = s1 * len * 2.2f;  // (the ribbon turning about its line)
    const V3 w0 = (side * std::cos(t0) + V3{0, 1, 0} * std::sin(t0)) * 0.08f;
    const V3 w1 = (side * std::cos(t1) + V3{0, 1, 0} * std::sin(t1)) * 0.08f;
    const V3 p0 = at(s0), p1 = at(s1);
    const V3 n0 = Norm(Cross(along, w0)), n1 = Norm(Cross(along, w1));
    m.Vert(p0 - w0, n0, kind, 0.35f), m.Vert(p0 + w0, n0, kind, 0.35f), m.Vert(p1 + w1, n1, kind, 0.35f);
    m.Vert(p0 - w0, n0, kind, 0.35f), m.Vert(p1 + w1, n1, kind, 0.35f), m.Vert(p1 - w1, n1, kind, 0.35f);
  }
  const int colours[4] = {kRed, kGold, kBlue, kGreen};
  const int bulbs = int(len / 1.5f);
  for (int i = 1; i < bulbs; ++i) {
    const float s = float(i) / float(bulbs);
    const uint32_t h = (seed + uint32_t(i) * 747796405u) * 2891336453u;
    m.Gem(at(s) + V3{0, -0.12f, 0}, 0.09f, colours[(seed + i) % 4], 3.0f + float(h >> 24) / 256.0f);
    if (lights) {
      const V3 w = m.anchor + at(s) + V3{0, -0.12f, 0};
      lights->insert(lights->end(), {w.x, w.y, w.z, float(colours[(seed + i) % 4]), 3.0f + float(h >> 24) / 256.0f});
    }
  }
}

// A snowman of size s on the ground at the mesh's anchor (put on the terrain), facing f (level, unit).
void Snowman(Mesh& m, V3 f, float s) {
  const V3 up{0, 1, 0}, right = Norm(Cross(up, f));
  const V3 base{0, 0.40f * s, 0}, mid{0, 1.10f * s, 0}, head{0, 1.62f * s, 0};
  m.Sphere(base, 0.52f * s, 18, 10, kSnow, 0, 0.92f);  // (its foot a little into the ground: slopes)
  m.Sphere(mid, 0.37f * s, 16, 9, kSnow);
  m.Sphere(head, 0.26f * s, 14, 8, kSnow);
  m.Cone(head + f * (0.22f * s), f, 0.24f * s, 0.045f * s, 8, kCarrot);
  for (float side : {-1.0f, 1.0f}) {
    m.Sphere(head + f * (0.22f * s) + right * (0.09f * side * s) + up * (0.08f * s), 0.035f * s, 6, 4, kCoal);
    // A stick arm: out and up from the middle ball, with a twig.
    const V3 from = mid + right * (0.32f * side * s) + up * (0.05f * s);
    const V3 dir = Norm(right * side + up * 0.55f);
    m.Tube(from, dir, 0.62f * s, 0.022f * s, 5, kStick);
    m.Tube(from + dir * (0.42f * s), Norm(dir + up * 0.9f), 0.18f * s, 0.014f * s, 4, kStick);
  }
  for (int b = 0; b < 3; ++b) {
    const float h = (0.98f + 0.14f * float(b)) * s, out = std::sqrt(std::max(0.37f * 0.37f * s * s - (h - mid.y) * (h - mid.y), 0.0f));
    m.Sphere(V3{0, h, 0} + f * (out - 0.005f), 0.03f * s, 6, 4, kCoal);
  }
}

// A decorated fir of height h on the mesh's anchor (a room's floor).
void Fir(Mesh& m, float h, uint32_t seed) {
  const V3 up{0, 1, 0};
  m.Tube({0, 0, 0}, up, 0.2f * h, 0.045f * h, 8, kTrunk);
  const int kTiers = 4;
  const int colours[4] = {kRed, kGold, kBlue, kSilver};
  int bauble = int(seed % 4);
  for (int i = 0; i < kTiers; ++i) {
    const float bottom = h * (0.12f + 0.19f * float(i)), tall = h * 0.36f, r = h * (0.34f - 0.065f * float(i));
    m.Cone({0, bottom, 0}, up, tall, r, 16, kFir);
    const int n = 6 - i;
    for (int k = 0; k < n; ++k) {
      const float a = 6.2831853f * float(k) / float(n) + 0.7f * float(i) + float(seed % 7) * 0.3f;
      const float f = 0.18f + 0.1f * float((k + i) % 2), rr = r * (1.0f - f) + 0.004f * h;
      m.Sphere(V3{std::cos(a) * rr, bottom + f * tall, std::sin(a) * rr}, 0.024f * h, 6, 4, colours[bauble++ % 4], 1.0f);
    }
  }
  m.Sphere({0, h * 0.995f, 0}, 0.045f * h, 8, 6, kStar, 2.5f);
  m.Cone({0, h * 0.99f, 0}, up, 0.07f * h, 0.022f * h, 6, kStar, 2.5f);
}

struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float scale[4], offset[4], uv[4];
  float height[4];  // how the heightmap's view holds the guest's 16 bits (as terrain.cpp), its size
  float to_sun[4];
  float key[4], sky[4];
  float gain[4];  // the sun's, the sky's, the glow's
};

constexpr const char* kCommon = R"GLSL(
#version 450
layout(std140, set = 0, binding = 0) uniform XmasConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_scale, k_offset, k_uv;
  vec4 k_height;
  vec4 k_sun, k_key, k_sky, k_gain;
};
)GLSL";

constexpr const char* kVS = R"GLSL(
layout(std430, set = 0, binding = 1) readonly buffer XmasVerts { vec4 g_v[]; };
layout(set = 0, binding = 2) uniform sampler2DArray g_height;
layout(location = 0) out vec3 v_n;
layout(location = 1) flat out int v_kind;
layout(location = 2) flat out float v_glow;
layout(location = 3) out vec3 v_w;  // D601: the world place (the photo textures': the decorations stand still)
float Texel(ivec2 p) {
  int n = max(int(k_height.y), 1);
  p = clamp(p, ivec2(0), ivec2(n - 1));
  float h = texelFetch(g_height, ivec3(p, 0), 0).r;
  if (k_height.x == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (k_height.x == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float Height(vec2 xz) {
  vec2 g = (xz - k_offset.xz) / k_scale.xz;
  vec2 t = (g * k_uv.xy + k_uv.zw) * k_height.y - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(Texel(i), Texel(i + ivec2(1, 0)), f.x);
  float b = mix(Texel(i + ivec2(0, 1)), Texel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * k_scale.y + k_offset.y;
}
void main() {
  int i = gl_VertexIndex * 3;
  vec4 a = g_v[i], b = g_v[i + 1], c = g_v[i + 2];
  vec3 anchor = b.xyz;
  vec4 p;
  if (b.w > 1.5) {
    // D318: a cleared patch's vertex, a.y over the terrain where it is; none where the blast was over 4 m off the ground
    // (in the air, on a roof).
    float hc = Height(anchor.xz);
    vec2 q = anchor.xz + a.xz;
    float h = Height(q);
    if (isnan(h) || isinf(h) || isnan(hc) || isinf(hc) || (anchor.y > -9000.0 && abs(anchor.y - hc) > 4.0)) {
      gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
      v_n = vec3(0.0), v_kind = 0, v_glow = 0.0, v_w = vec3(0.0);
      return;
    }
    p = vec4(q.x, h + a.y, q.y, 1.0);
  } else {
    if (b.w > 0.5) {
      float h = Height(anchor.xz);
      if (!isnan(h) && !isinf(h)) anchor.y = h;
    }
    p = vec4(anchor + a.xyz, 1.0);
  }
  vec4 clip = vec4(dot(k_wvp[0], p), dot(k_wvp[1], p), dot(k_wvp[2], p), dot(k_wvp[3], p));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_n = c.xyz;
  v_kind = int(a.w + 0.5);
  v_glow = c.w;
  v_w = p.xyz;
}
)GLSL";

constexpr const char* kPS = R"GLSL(
layout(location = 0) in vec3 v_n;
layout(location = 1) flat in int v_kind;
layout(location = 2) flat in float v_glow;
layout(location = 3) in vec3 v_w;
layout(location = 0) out vec4 o_color;
const vec3 kAlbedo[14] = vec3[](vec3(0.90, 0.92, 0.96), vec3(0.95, 0.42, 0.08), vec3(0.035, 0.035, 0.04),
                                vec3(0.26, 0.16, 0.08), vec3(0.05, 0.20, 0.08), vec3(0.30, 0.18, 0.09),
                                vec3(1.0, 0.10, 0.07), vec3(1.0, 0.70, 0.16), vec3(0.18, 0.38, 1.0),
                                vec3(0.85, 0.90, 1.0), vec3(1.0, 0.86, 0.38), vec3(0.85, 0.62, 0.18),
                                vec3(0.75, 0.80, 0.88), vec3(0.12, 1.0, 0.22));
void main() {
  vec3 n = normalize(v_n);
  vec3 albedo = kAlbedo[clamp(v_kind, 0, 13)];
  // D601: the photo textures (christmas_textures.h) on the snowmen, their arms, the firs' needles and trunks and the
  // tinsel (the baubles, bulbs, star, carrots and coal keep their colours). The colour as the photo's or its detail
  // over the kind's own (measured against its mean), the normal bent; in the world's metres (they stand still).
  if (XmasPhotoReady()) {
    float layer = -1.0, tiles = 1.0, own = 0.0, bend = 0.6;
    // (Run b28: with the photo's own colour, 0.9 of it, the snowmen came out a dirty grey: its grain only now.)
    if (v_kind == 0) layer = 3.0, tiles = 1.2, bend = 0.6;                   // snow
    else if (v_kind == 3) layer = 9.0, tiles = 3.0, own = 0.7, bend = 0.5;   // a stick arm: wood
    else if (v_kind == 4) layer = 1.0, tiles = 1.5, own = 0.4, bend = 0.8;   // a fir's needles
    else if (v_kind == 5) layer = 0.0, tiles = 2.0, own = 0.6, bend = 0.9;   // its trunk: bark
    else if (v_kind == 11 || v_kind == 12) layer = 12.0, tiles = 5.0, bend = 0.8;  // tinsel: foil
    vec4 c;
    float h;
    vec3 bent = n;
    if (layer >= 0.0 && XmasPhoto(layer, v_w, v_w, tiles, bend, bent, c, h)) {
      vec3 mean = XmasPhotoMean(layer);
      albedo = mix(albedo * clamp(c.rgb / max(mean, vec3(0.02)), 0.0, 3.0), c.rgb, own);
      n = bent;
    }
  }
  float sun = max(dot(n, k_sun.xyz), 0.0);
  vec3 light = k_key.rgb * (sun * k_gain.x) + k_sky.rgb * ((0.6 + 0.4 * n.y) * k_gain.y);
  float glow = v_glow;
  if (glow >= 3.0) {  // D317: a bulb, twinkling slowly on its own beat (the fraction its phase)
    float beat = fract(glow) * 6.2831853;
    glow = 2.6 * (0.25 + 0.75 * smoothstep(-0.4, 0.9, sin(k_gain.w * (0.8 + 0.5 * fract(glow * 7.0)) + beat)));
  }
  o_color = vec4(albedo * light + albedo * (glow * k_gain.z), 1.0);
}
)GLSL";

// D318: a cleared patch in the blocker map: its edge ragged (v_n.xz the place over its radius, v_glow its seed).
constexpr const char* kCraterPS = R"GLSL(
layout(location = 0) in vec3 v_n;
layout(location = 1) flat in int v_kind;
layout(location = 2) flat in float v_glow;
layout(location = 0) out vec4 o_color;
void main() {
  float r = length(v_n.xz);
  float a = atan(v_n.z, v_n.x);
  float edge = 0.8 + 0.09 * sin(a * 5.0 + v_glow) + 0.06 * sin(a * 11.0 + v_glow * 2.7);
  if (r > edge) discard;
  o_color = vec4(1.0);
}
)GLSL";

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const char* body, const char* name) {
  RefCntAutoPtr<IShader> shader;
  std::vector<uint32_t> spirv =
      CompileGlsl(type == SHADER_TYPE_VERTEX ? GlslStage::kVertex : GlslStage::kPixel,
                  std::string(kCommon) + (body == kPS ? std::string("#define XMAS_PHOTO_BINDING 3\n") + kXmasPhotoGlsl : "") +
                      body,
                  name);
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Where they stand: from the night rooms (D222), each room a box in a placed building (its floor, its axes).
// Trees: one in each building's first room (at most 32, the nearest the buildings' middle first), half way from the
// room's middle to a corner, as tall as the room allows (1.2 to 1.9 m). Snowmen: six, spread over the map's buildings
// (the one nearest their middle, then each time the one farthest from those chosen), each 3 m out from its building's
// room on its -z side, facing away, on the terrain's height there.
void ChristmasDecorations::Layout(IRenderDevice* device, const std::vector<NightRoom>& rooms,
                                  const std::vector<NightLamp>& lamps) {
  vertices_.Release();
  vertex_count_ = 0;
  std::vector<float> all;
  tree_spots_.clear();
  bulbs_.clear();
  // D317: tinsel on the telegraph poles' lines. The poles from the level's lamps (night_lamps.cpp: Wake Island's 92
  // lampposts, each two lamps either side of its pole at 6.35 m): lamps within 1.6 m of each other are one pole. Each
  // pole to its two nearest within 8 to 70 m (and within 6 m of its height): the lines run pole to pole along the roads.
  // A garland hangs from 0.5 m over the lamps to the next pole's, at most 160.
  uint32_t garlands = 0;
  {
    struct Pole {
      V3 at;
      int lamps = 0;
    };
    std::vector<Pole> poles;
    for (const NightLamp& l : lamps) {
      const V3 p{l.position[0], l.position[1], l.position[2]};
      bool joined = false;
      for (Pole& q : poles) {
        const V3 avg = q.at * (1.0f / float(q.lamps));
        if ((avg.x - p.x) * (avg.x - p.x) + (avg.z - p.z) * (avg.z - p.z) < 1.6f * 1.6f && std::abs(avg.y - p.y) < 1.0f) {
          q.at = q.at + p, ++q.lamps, joined = true;
          break;
        }
      }
      if (!joined) poles.push_back({p, 1});
    }
    std::vector<V3> tops;
    for (const Pole& q : poles)
      if (q.lamps >= 2) tops.push_back(q.at * (1.0f / float(q.lamps)) + V3{0, 0.5f, 0});
    std::vector<std::pair<size_t, size_t>> pairs;
    for (size_t i = 0; i < tops.size(); ++i) {
      size_t best[2] = {SIZE_MAX, SIZE_MAX};
      float best_d[2] = {1e30f, 1e30f};
      for (size_t j = 0; j < tops.size(); ++j) {
        if (j == i || std::abs(tops[i].y - tops[j].y) > 6.0f) continue;
        const float d = (tops[i].x - tops[j].x) * (tops[i].x - tops[j].x) + (tops[i].z - tops[j].z) * (tops[i].z - tops[j].z);
        if (d < 8.0f * 8.0f || d > 70.0f * 70.0f) continue;
        if (d < best_d[0]) best_d[1] = best_d[0], best[1] = best[0], best_d[0] = d, best[0] = j;
        else if (d < best_d[1]) best_d[1] = d, best[1] = j;
      }
      for (size_t j : best)
        if (j != SIZE_MAX) pairs.emplace_back(std::min(i, j), std::max(i, j));
    }
    std::string first;
    std::sort(pairs.begin(), pairs.end());
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    for (const auto& [i, j] : pairs) {
      if (garlands >= 160) break;
      Mesh m;
      m.anchor = tops[i];
      Garland(m, {0, 0, 0}, tops[j] - tops[i], uint32_t(i * 31 + j), garlands % 3 == 2, &bulbs_);
      all.insert(all.end(), m.data.begin(), m.data.end());
      if (garlands < 4)
        first += fmt::format(" ({:.0f}, {:.0f}, {:.0f} to {:.0f}, {:.0f}, {:.0f})", tops[i].x, tops[i].y, tops[i].z, tops[j].x,
                             tops[j].y, tops[j].z);
      ++garlands;
    }
    REXLOG_INFO("[native_x_renderer] Christmas (D317): {} garlands of tinsel between {} poles (from {} lamps); the first{}",
                garlands, tops.size(), lamps.size(), first);
  }
  struct Building {
    const NightRoom* room;
    V3 at;
  };
  std::vector<Building> buildings;
  for (const NightRoom& r : rooms) {
    const V3 at{r.building[0], r.building[1], r.building[2]};
    bool seen = false;
    for (const Building& b : buildings) {
      const V3 d = b.at - at;
      if (d.x * d.x + d.y * d.y + d.z * d.z < 0.25f) seen = true;
    }
    if (!seen) buildings.push_back({&r, at});
  }
  if (buildings.empty()) REXLOG_INFO("[native_x_renderer] Christmas (D316): no buildings with rooms on this map");
  V3 middle;
  for (const Building& b : buildings) middle = middle + b.at * (1.0f / float(buildings.size()));
  auto flat2 = [](V3 a, V3 b) { return (a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z); };
  std::stable_sort(buildings.begin(), buildings.end(),
                   [&](const Building& a, const Building& b) { return flat2(a.at, middle) < flat2(b.at, middle); });
  // The trees.
  uint32_t trees = 0;
  std::string tree_at;  // (the nearest four, and their rooms' middles: for a camera to look in)
  for (size_t i = 0; i < buildings.size() && trees < 32; ++i) {
    const NightRoom& r = *buildings[i].room;
    if (r.half[0] < 0.9f || r.half[2] < 0.9f) continue;
    const float lx = std::min(0.5f * r.half[0], r.half[0] - 0.6f), lz = std::min(0.5f * r.half[2], r.half[2] - 0.6f);
    const float room_height = 2.0f * r.half[1] - r.slope[0] * lx - r.slope[1] * lz;
    const float h = std::min(1.9f, room_height - 0.3f);
    if (h < 1.2f) continue;
    const V3 a0{r.to_local[0][0], r.to_local[0][1], r.to_local[0][2]}, a1{r.to_local[1][0], r.to_local[1][1], r.to_local[1][2]},
        a2{r.to_local[2][0], r.to_local[2][1], r.to_local[2][2]};
    Mesh m;
    m.anchor = V3{r.centre[0], r.centre[1], r.centre[2]} + a0 * lx + a1 * -r.half[1] + a2 * lz;
    Fir(m, h, uint32_t(i) * 2654435761u >> 8);
    {
      const V3 x = Norm(V3{a0.x, 0.0f, a0.z}), z = Norm(V3{a2.x, 0.0f, a2.z});
      tree_spots_.push_back({{m.anchor.x, m.anchor.y, m.anchor.z}, {x.x, x.z}, {z.x, z.z}, h});
    }
    if (trees < 4)
      tree_at += fmt::format(" ({:.1f}, {:.1f}, {:.1f} in a room round {:.1f}, {:.1f}, {:.1f})", m.anchor.x, m.anchor.y,
                             m.anchor.z, r.centre[0], r.centre[1], r.centre[2]);
    all.insert(all.end(), m.data.begin(), m.data.end());
    ++trees;
  }
  // The snowmen.
  std::vector<size_t> chosen;
  if (!buildings.empty()) chosen.push_back(0);
  while (chosen.size() < std::min<size_t>(6, buildings.size())) {
    size_t best = 0;
    float best_d = -1.0f;
    for (size_t i = 0; i < buildings.size(); ++i) {
      float d = 1e30f;
      for (size_t c : chosen) d = std::min(d, flat2(buildings[i].at, buildings[c].at));
      if (d > best_d) best_d = d, best = i;
    }
    if (best_d <= 0.0f) break;
    chosen.push_back(best);
  }
  std::string where;
  for (size_t n = 0; n < chosen.size(); ++n) {
    const NightRoom& r = *buildings[chosen[n]].room;
    const V3 z = Norm(V3{r.to_local[2][0], 0.0f, r.to_local[2][2]});
    // Out past the room's -z face and to one side, so it is not in a doorway's middle (D317: 8 m out, not 3: at 3 they
    // stood against the buildings' walls and props, one leaning on crates).
    const V3 x = Norm(V3{r.to_local[0][0], 0.0f, r.to_local[0][2]});
    Mesh m;
    m.anchor = V3{r.centre[0], 0.0f, r.centre[2]} + z * -(r.half[2] + 8.0f) + x * (0.5f * r.half[0]);
    m.snap = 1;
    Snowman(m, z * -1.0f, 0.95f + 0.05f * float(n % 3));
    all.insert(all.end(), m.data.begin(), m.data.end());
    where += fmt::format(" ({:.0f}, {:.0f})", m.anchor.x, m.anchor.z);
  }
  vertex_count_ = uint32_t(all.size() / 12);
  if (vertex_count_) {
    BufferDesc desc;
    desc.Name = "NativeXRenderer Christmas decorations";
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    desc.Mode = BUFFER_MODE_STRUCTURED;
    desc.ElementByteStride = 16;
    desc.Size = all.size() * sizeof(float);
    BufferData data(all.data(), desc.Size);
    device->CreateBuffer(desc, &data, &vertices_);
  }
  if (!vertices_) vertex_count_ = 0;
  REXLOG_INFO("[native_x_renderer] Christmas (D316): {} trees and {} snowmen at{} ({} buildings with rooms, {} vertices); "
              "trees at{}",
              trees, chosen.size(), where, buildings.size(), vertex_count_, tree_at);
}

bool ChristmasDecorations::Start(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    device_ = device;
    vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer Christmas VS");
    ps_ = MakeShader(device, SHADER_TYPE_PIXEL, kPS, "NativeXRenderer Christmas PS");
    crater_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, kCraterPS, "NativeXRenderer Christmas cleared snow PS");
    BufferDesc desc;
    desc.Name = "NativeXRenderer Christmas constants";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = sizeof(Constants);
    device->CreateBuffer(desc, nullptr, &constants_);
    ready_ = vs_ && ps_ && crater_ps_ && constants_;
    if (!ready_) REXLOG_ERROR("[native_x_renderer] Christmas (D316): could not start (shaders or constants)");
  }
  return ready_;
}

ChristmasDecorations::Pass* ChristmasDecorations::GetPass(TEXTURE_FORMAT color, TEXTURE_FORMAT depth, uint8_t depth_func,
                                                          uint32_t samples, bool crater) {
  const auto key = std::make_tuple(int(color), int(depth), int(depth_func), int(samples), int(crater));
  auto it = passes_.find(key);
  if (it != passes_.end()) return it->second.srb ? &it->second : nullptr;
  Pass& pass = passes_[key];
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = crater ? "NativeXRenderer Christmas cleared snow" : "NativeXRenderer Christmas decorations";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = color;
  info.GraphicsPipeline.DSVFormat = depth;
  info.GraphicsPipeline.SmplDesc.Count = Uint8(std::max(samples, 1u));
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.ScissorEnable = True;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(depth_func);
  info.GraphicsPipeline.BlendDesc.RenderTargets[0].RenderTargetWriteMask =
      crater ? COLOR_MASK_RED : COLOR_MASK_RGB;  // (the target's alpha kept)
  info.pVS = vs_;
  info.pPS = crater ? crater_ps_ : ps_;
  // (D601: the decorations' pass's photo textures too; not the cleared snow's.)
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "XmasVerts", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_VERTEX, "g_height", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_xmas_c", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_xmas_n", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  SamplerDesc photo;
  photo.MinFilter = photo.MagFilter = photo.MipFilter = FILTER_TYPE_ANISOTROPIC;
  photo.MaxAnisotropy = 8;
  photo.AddressU = photo.AddressV = photo.AddressW = TEXTURE_ADDRESS_WRAP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_VERTEX, "g_height", point},
                                     {SHADER_TYPE_PIXEL, "t_xmas_c", photo},
                                     {SHADER_TYPE_PIXEL, "t_xmas_n", photo}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = crater ? 2u : uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = crater ? 1u : uint32_t(std::size(samplers));
  device_->CreateGraphicsPipelineState(info, &pass.pso);
  if (!pass.pso) {
    REXLOG_ERROR("[native_x_renderer] Christmas (D316): no pipeline for formats {} {}", int(color), int(depth));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "XmasConstants")) v->Set(constants_);
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
  return pass.srb ? &pass : nullptr;
}

namespace {
void HeightConstants(const TerrainFrame& t, Constants& k) {
  std::memcpy(k.scale, t.scale, sizeof(k.scale));
  std::memcpy(k.offset, t.offset, sizeof(k.offset));
  std::memcpy(k.uv, t.uv, sizeof(k.uv));
  const TEXTURE_FORMAT f = t.height->GetDesc().Format;  // (as terrain.cpp: a guest k_16 heightmap's 16 bits)
  k.height[0] = !t.height_unorm ? 0.0f : f == TEX_FORMAT_R16_FLOAT ? 1.0f : f == TEX_FORMAT_R16_SNORM ? 2.0f : 0.0f;
  k.height[1] = float(std::max(t.height_size, 1u));
}
}  // namespace

bool ChristmasDecorations::Draw(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& t,
                                const std::vector<NightRoom>& rooms, uint64_t rooms_version,
                                const std::vector<NightLamp>& lamps, double hour, float weather, float noon_azimuth,
                                ITextureView* color_rtv, ITextureView* depth_dsv) {
  if (!device || !context || !color_rtv || !depth_dsv || !t.valid || !t.height || !t.partition_count) return false;
  if (!Start(device)) return false;
  // NXR_XMAS_BLAST=<x>,<z>,<radius>,<seconds> (a developer's): one blast on the ground there, that many seconds after the
  // decorations were first drawn (for the cleared snow's pictures without a fight).
  {
    static const std::array<float, 4> test = [] {
      std::array<float, 4> q{0.0f, 0.0f, 0.0f, -1.0f};
      const char* v = std::getenv("NXR_XMAS_BLAST");
      if (!v || std::sscanf(v, "%f,%f,%f,%f", &q[0], &q[1], &q[2], &q[3]) != 4) q[3] = -1.0f;
      return q;
    }();
    static bool fired = false;
    if (!fired && test[3] >= 0.0f && Seconds() >= double(test[3])) {
      fired = true;
      const float at[3] = {test[0], -10000.0f, test[1]};  // (y under -9000: on the terrain, wherever it is)
      ChristmasBlast(at, test[2]);
      REXLOG_INFO("[native_x_renderer] Christmas (D318): the test's blast at {:.0f}, {:.0f}, radius {:.1f}", test[0], test[1],
                  test[2]);
    }
  }
  // (The lamps' list by its size and first and last places: it comes with the level, as the rooms do.)
  uint64_t lamps_key = lamps.size();
  if (!lamps.empty()) {
    for (const NightLamp* l : {&lamps.front(), &lamps.back()})
      for (float v : l->position) {
        uint32_t u;
        std::memcpy(&u, &v, 4);
        lamps_key = lamps_key * 1000003u ^ u;
      }
  }
  if (laid_version_ != rooms_version || laid_lamps_ != lamps_key) {
    laid_version_ = rooms_version, laid_lamps_ = lamps_key;
    Layout(device, rooms, lamps);
  }
  if (!vertices_ || !vertex_count_) return false;
  ITexture* color = color_rtv->GetTexture();
  Pass* pass = GetPass(color_rtv->GetDesc().Format, depth_dsv->GetDesc().Format, t.depth_func,
                       color ? color->GetDesc().SampleCount : 1u);
  if (!pass) return false;

  Constants k{};
  HeightConstants(t, k);
  // The light: the sky's sun (or the moon, opposite it, once the sun is down) and ambient multipliers.
  const SkyLight at = SkyLightUnderClouds(hour, weather);
  const float rad = 3.14159265f / 180.0f;
  const float el = at.sun_elevation * rad, az = (noon_azimuth - at.sun_turn) * rad;
  float to_sun[3] = {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
  if (at.sun_elevation < -3.0f)
    for (float& v : to_sun) v = -v;
  for (int i = 0; i < 3; ++i) {
    k.to_sun[i] = to_sun[i];
    k.key[i] = std::isfinite(at.key[i]) ? std::clamp(at.key[i], 0.0f, 4.0f) : 1.0f;
    k.sky[i] = std::isfinite(at.sky[i]) ? std::clamp(at.sky[i], 0.0f, 4.0f) : 1.0f;
  }
  // The game lights its world about twice as bright as the sky's own measure (D315's WET_LIGHT, the snow's SNOW_SCENE):
  // without the 2 (run xmas_r5) the white snowmen came out mid grey beside the sunlit sand.
  k.gain[0] = 1.8f, k.gain[1] = 0.9f, k.gain[2] = 2.0f;
  k.gain[3] = float(std::fmod(Seconds(), 3600.0));  // D317: the bulbs' twinkle clock

  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "XmasVerts")->Set(vertices_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "g_height")->Set(t.height);
  {
    const XmasPhotoViews photos = XmasPhotos(device);
    IShaderResourceVariable* photo_c = pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_xmas_c");
    IShaderResourceVariable* photo_n = pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_xmas_n");
    if (!photo_c || !photo_n || !photos.colour || !photos.normal) return false;
    photo_c->Set(photos.colour), photo_n->Set(photos.normal);
  }
  for (uint32_t p = 0; p < t.partition_count && p < t.partitions.size(); ++p) {
    const TerrainFrame::Partition& part = t.partitions[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    void* mapped = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs draw(vertex_count_, DRAW_FLAG_VERIFY_ALL);
    context->Draw(draw);
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return true;
}

// D422: the sweets on the gingerbread houses' roofs (christmas.h).
void ChristmasDecorations::AddSweets(ChristmasModels& models, const std::vector<NightRoom>& rooms,
                                     const std::vector<uint64_t>& seen, uint64_t frame) {
  static const int drop = models.Find("gumdrop.glb");
  if (drop < 0 || !models.Ready(drop)) return;
  static const float kColours[4][3] = {{0.40f, 0.01f, 0.012f}, {0.03f, 0.24f, 0.05f}, {0.55f, 0.16f, 0.01f},
                                       {0.70f, 0.70f, 0.70f}};
  constexpr float kRoof = 0.22f;  // (the roof's outside over the room's top: its boards and tiles)
  for (size_t i = 0; i < rooms.size() && i < seen.size(); ++i) {
    const NightRoom& r = rooms[i];
    if (!seen[i] || frame - seen[i] > 1) continue;
    // The axis the roof falls along (z: the ridge along x; x: along z) by its slope; the beach houses' only.
    const int fall = std::abs(r.slope[1] - 0.495f) < 0.05f ? 2 : std::abs(r.slope[0] - 0.495f) < 0.05f ? 0 : -1;
    if (fall < 0) continue;
    const int ridge = 2 - fall;
    const float s = r.slope[fall == 2 ? 1 : 0];
    const float* ax = r.to_local[ridge];
    const float* up = r.to_local[1];
    const float* out = r.to_local[fall];
    const float half_ridge = r.half[ridge] + 0.3f, half_fall = r.half[fall];
    const int count = std::max(2, int(2.0f * half_ridge / 1.1f));
    // Three rows: the ridge, and half way down each side (the drops stand square to the roof there).
    for (int row = 0; row < 3; ++row) {
      const float side = row == 0 ? 0.0f : row == 1 ? 1.0f : -1.0f;
      const float d = 0.5f * half_fall * side;
      const float n_len = std::sqrt(1.0f + s * s * side * side);
      float n[3], b[3];  // the drop's up (the roof's normal) and its third axis
      for (int k = 0; k < 3; ++k) n[k] = (up[k] + s * side * out[k]) / n_len;
      b[0] = ax[1] * n[2] - ax[2] * n[1], b[1] = ax[2] * n[0] - ax[0] * n[2], b[2] = ax[0] * n[1] - ax[1] * n[0];
      const float y = r.half[1] - s * std::abs(d) + kRoof;
      for (int k = 0; k < count; ++k) {
        const float a = -half_ridge + (k + 0.5f + 0.25f * side) * (2.0f * half_ridge / count);
        float p[3];
        for (int c = 0; c < 3; ++c) p[c] = r.centre[c] + ax[c] * a + up[c] * y + out[c] * d;
        const float sc = 0.9f + 0.25f * float((k * 7 + row * 3 + int(i)) % 4) / 3.0f;
        const float rows[12] = {ax[0] * sc, n[0] * sc, b[0] * sc, p[0], ax[1] * sc, n[1] * sc, b[1] * sc, p[1],
                                ax[2] * sc, n[2] * sc, b[2] * sc, p[2]};
        models.Add(drop, rows, kColours[(k + row * 2 + i) % 4]);
      }
    }
  }
}

// D417: three presents round each tree's foot, on its room's floor: a big one, a small one and one on its side, turned
// each its own way, in four colours (the gift box's red paper turned to the colour, its gold ribbon kept).
void ChristmasDecorations::AddPresents(ChristmasModels& models) {
  if (tree_spots_.empty()) return;
  static const int box = models.Find("gift_box.glb");
  if (box < 0 || !models.Ready(box)) return;
  static const float kColours[4][3] = {{0.34f, 0.005f, 0.006f}, {0.02f, 0.16f, 0.04f}, {0.03f, 0.06f, 0.30f},
                                       {0.55f, 0.55f, 0.58f}};
  struct Spot {
    float along_x, along_z, scale, turn;
  };
  static const Spot kSpots[3] = {{0.42f, 0.18f, 1.15f, 0.35f}, {-0.20f, 0.44f, 0.75f, -0.6f}, {0.12f, -0.46f, 0.9f, 1.2f}};
  for (size_t t = 0; t < tree_spots_.size(); ++t) {
    const TreeSpot& tree = tree_spots_[t];
    const float k = tree.height / 1.9f;  // (a smaller room's tree, smaller presents)
    for (int n = 0; n < 3; ++n) {
      const Spot& s = kSpots[n];
      const float px = tree.at[0] + (tree.x[0] * s.along_x + tree.z[0] * s.along_z) * k;
      const float pz = tree.at[2] + (tree.x[1] * s.along_x + tree.z[1] * s.along_z) * k;
      const float a = s.turn + float(t) * 0.9f, c = std::cos(a), sn = std::sin(a), sc = s.scale * k;
      const float rows[12] = {c * sc, 0.0f, sn * sc, px, 0.0f, sc, 0.0f, tree.at[1], -sn * sc, 0.0f, c * sc, pz};
      models.Add(box, rows, kColours[(t + size_t(n)) % 4], kTintRedTo);
    }
  }
}

// D318: the cleared patches: each a disc of 4 rings and 20 sectors, every vertex 1.6 m over the terrain under it (the
// fog pass's snow is kept off what has a cover over 0.9 m above it, D304), its radius shrinking as it fills in (its area
// by the time left: the edge creeping in), its edge ragged (kCraterPS). Built again every half second while any is left.
namespace {
// D539: a bulb's colour (the glass's: kPS's kAlbedo, christmas_look.cpp's palm lights) and its twinkle at `t` seconds
// for its beat `glow` (kPS: the same clock, k_gain.w), so its light beats with its glass.
void BulbColour(int kind, float* c) {
  switch (kind) {
    case kRed: c[0] = 1.0f, c[1] = 0.10f, c[2] = 0.07f; break;
    case kGold: c[0] = 1.0f, c[1] = 0.70f, c[2] = 0.16f; break;
    case kBlue: c[0] = 0.18f, c[1] = 0.38f, c[2] = 1.0f; break;
    default: c[0] = 0.12f, c[1] = 1.0f, c[2] = 0.22f; break;  // kGreen
  }
}
float BulbTwinkle(float t, float glow) {
  auto fract = [](float x) { return x - std::floor(x); };
  const float beat = fract(glow) * 6.2831853f;
  const float x = std::clamp((std::sin(t * (0.8f + 0.5f * fract(glow * 7.0f)) + beat) + 0.4f) / 1.3f, 0.0f, 1.0f);
  return 0.25f + 0.75f * x * x * (3.0f - 2.0f * x);  // (kPS: 2.6 times this, its glass at full)
}
}  // namespace

void ChristmasDecorations::BulbLights(std::vector<NightLamp>& out, float strength, float range, float halo) const {
  if (bulbs_.empty() || !(strength > 0.0f)) return;
  const float t = float(std::fmod(Seconds(), 3600.0));
  for (size_t i = 0; i + 4 < bulbs_.size(); i += 5) {
    const float twinkle = BulbTwinkle(t, bulbs_[i + 4]);
    NightLamp l;
    l.position[0] = bulbs_[i], l.position[1] = bulbs_[i + 1], l.position[2] = bulbs_[i + 2];
    BulbColour(int(bulbs_[i + 3]), l.color);
    for (float& c : l.color) c *= strength * twinkle;
    l.range = range;
    l.glow = halo;  // the night pass's bloom round its glass (the nearest 64 in view): at dusk its spill is faint
    out.push_back(l);
  }
}

// D539: the palms' strings of bulbs (christmas_look.cpp, drawn on the trunks' own draws) as `count` lights up each
// trunk, from a metre up to `height` metres along its up axis, each a little off the trunk on another side, a colour
// and a beat of its own (from where the palm stands), as the tinsel's (BulbLights).
void ChristmasDecorations::PalmLights(const std::vector<float>& places, std::vector<NightLamp>& out, float strength,
                                      float range, float height, int count) const {
  if (places.empty() || !(strength > 0.0f) || count < 1) return;
  const float t = float(std::fmod(Seconds(), 3600.0));
  for (size_t p = 0; p + 5 < places.size(); p += 6) {
    const float* o = &places[p];
    float up[3] = {o[3], o[4], o[5]};
    const float n = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (!(n > 1e-4f)) continue;
    for (float& v : up) v /= n;
    if (up[1] < 0.5f) up[0] = 0.0f, up[1] = 1.0f, up[2] = 0.0f;  // (a palm stands; a matrix that says not is not one)
    const uint32_t seed = uint32_t(int32_t(std::floor(o[0] * 3.0f)) * 73856093) ^ uint32_t(int32_t(std::floor(o[2] * 3.0f)) * 19349663);
    for (int k = 0; k < count; ++k) {
      const uint32_t h = (seed + uint32_t(k) * 2654435761u) * 2246822519u;
      const float along = 1.0f + (height - 1.0f) * (count > 1 ? float(k) / float(count - 1) : 1.0f);
      const float a = float(seed % 628) * 0.01f + 2.4f * float(k), side = 0.45f;
      NightLamp l;
      l.position[0] = o[0] + up[0] * along + std::cos(a) * side;
      l.position[1] = o[1] + up[1] * along;
      l.position[2] = o[2] + up[2] * along + std::sin(a) * side;
      BulbColour(int((h >> 8) % 4) == 3 ? kGreen : int((h >> 8) % 4) == 2 ? kBlue : int((h >> 8) % 4) == 1 ? kGold : kRed,
                 l.color);
      const float twinkle = BulbTwinkle(t, 3.0f + float(h >> 24) / 256.0f);
      for (float& c : l.color) c *= strength * twinkle;
      l.range = range;
      l.glow = 0.0f;  // (its glass and halo are the palm lights' own)
      out.push_back(l);
    }
  }
}

bool ChristmasDecorations::DrawCraters(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& t,
                                       ITextureView* color_rtv, ITextureView* depth_dsv, const double to_map[16],
                                       uint32_t size) {
  if (!device || !context || !color_rtv || !depth_dsv || !to_map || !size || !t.valid || !t.height) return false;
  if (!Start(device)) return false;
  const double now = Seconds();
  if (craters_built_ < 0.0 || now - craters_built_ >= 0.5) {
    craters_built_ = now;
    std::vector<Crater> live;
    {
      std::lock_guard lock(g_craters_mutex);
      g_craters.erase(std::remove_if(g_craters.begin(), g_craters.end(), [&](const Crater& c) { return now - c.when >= kRefill; }),
                      g_craters.end());
      live = g_craters;
    }
    crater_vertices_.Release();
    crater_vertex_count_ = 0;
    std::vector<float> all;
    constexpr int kRings = 4, kSectors = 20;
    for (const Crater& c : live) {
      const float left = float(1.0 - (now - c.when) / kRefill);
      const float r = c.radius * 1.15f * std::sqrt(std::clamp(left, 0.0f, 1.0f));
      if (r < 0.3f) continue;
      const float seed = float(c.seed >> 8) / float(1u << 24) * 6.2831853f;
      auto vert = [&](int ring, int sector) {
        const float u = float(ring) / float(kRings), a = 6.2831853f * float(sector) / float(kSectors);
        const float dx = std::cos(a) * u, dz = std::sin(a) * u;
        const float v[12] = {dx * r, 1.6f, dz * r, 0.0f, c.at[0], c.at[1], c.at[2], 2.0f, dx, 0.0f, dz, seed};
        all.insert(all.end(), v, v + 12);
      };
      for (int ring = 0; ring < kRings; ++ring)
        for (int s = 0; s < kSectors; ++s) {
          vert(ring, s), vert(ring + 1, s), vert(ring + 1, s + 1);
          vert(ring, s), vert(ring + 1, s + 1), vert(ring, s + 1);
        }
    }
    if (!all.empty()) {
      BufferDesc desc;
      desc.Name = "NativeXRenderer Christmas cleared snow";
      desc.Usage = USAGE_IMMUTABLE;
      desc.BindFlags = BIND_SHADER_RESOURCE;
      desc.Mode = BUFFER_MODE_STRUCTURED;
      desc.ElementByteStride = 16;
      desc.Size = all.size() * sizeof(float);
      BufferData data(all.data(), desc.Size);
      device->CreateBuffer(desc, &data, &crater_vertices_);
      if (crater_vertices_) crater_vertex_count_ = uint32_t(all.size() / 12);
    }
    static size_t said = SIZE_MAX;
    if (live.size() != said) {
      said = live.size();
      REXLOG_INFO("[native_x_renderer] Christmas (D318): {} cleared patches in the snow", live.size());
    }
  }
  if (!crater_vertices_ || !crater_vertex_count_) return false;
  // (The blocker map keeps the highest: its depth test GREATER, D304.)
  Pass* pass = GetPass(color_rtv->GetDesc().Format, depth_dsv->GetDesc().Format, uint8_t(COMPARISON_FUNC_GREATER), 1u, true);
  if (!pass) return false;
  Constants k{};
  HeightConstants(t, k);
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) k.wvp[r][c] = float(to_map[r * 4 + c]);
  k.ndc_scale[0] = k.ndc_scale[1] = k.ndc_scale[2] = 1.0f;
  void* mapped = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
  if (!mapped) return false;
  std::memcpy(mapped, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "XmasVerts")->Set(crater_vertices_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "g_height")->Set(t.height);
  Viewport viewport;
  viewport.TopLeftX = viewport.TopLeftY = 0.0f;
  viewport.Width = viewport.Height = float(size);
  viewport.MinDepth = 0.0f, viewport.MaxDepth = 1.0f;
  const Rect scissor{0, 0, int32_t(size), int32_t(size)};
  context->SetViewports(1, &viewport, 0, 0);
  context->SetScissorRects(1, &scissor, 0, 0);
  context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw(crater_vertex_count_, DRAW_FLAG_VERIFY_ALL);
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return true;
}

}  // namespace native_x_renderer
