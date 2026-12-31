// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas.cpp of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
#include "weather.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

#include <rex/cvar.h>

#include "common.h"

REXCVAR_DECLARE(bool, native_x_renderer_christmas_storm);  // port/renderer/features/api/settings.cpp

namespace bf::render::event {

// D545 (the user: "Christmas event snow weather have dynamic storm enabled following our new dynamic storm rules"):
// the host runs the event's blizzard as a dynamic storm (gmhost.py's christmas_storm), so its clouds, weather, wind and
// fog are taken as the match sends them, the hour, the cold and the lying snow still the event's. A host that sends
// no falling snow (one from before, or --no-christmas-storm) keeps the event's own overcast. The boss's hurricane
// (D426) still darkens it at the least to its own. native_x_renderer_christmas_storm, once a frame.
namespace {
bool HostStorm(const api::WorldState& w) {
  return REXCVAR_GET(native_x_renderer_christmas_storm) && w.valid && w.weather >= 0.55f;
}
std::atomic<bool> g_host_storm_now{false};  // HostStorm's last answer, for ChristmasWeather
std::atomic<bool> g_boss_sunny_now{false};  // D610: ChristmasWorld drew the boss round's own weather, for ChristmasWeather
constexpr float kBossSnowFall = 0.12f;      // D610: the boss round's light snowfall (rain_here; Santa's Air Raid's most 0.34)
constexpr float kPresentSnowFall = 0.16f;   // D613: Present Run's, a little more
std::atomic<float> g_sunny_fall{0.0f};      // the sunny round's snowfall now (ChristmasWeather)
}  // namespace

// D611: the Christmas light show's dusk (below): how far the boss round's sky has gone to it, 0 to 1.
static float ShowDusk() {
  using Clock = std::chrono::steady_clock;
  static float dusk = 0.0f;
  static Clock::time_point at = Clock::now();
  const Clock::time_point now = Clock::now();
  const float dt = std::clamp(std::chrono::duration<float>(now - at).count(), 0.0f, 0.25f);
  at = now;
  const api::Disco d = api::disco();
  const bool on = d.show == 4 && d.show_amount > 0.001f;
  dusk = std::clamp(dusk + (on ? dt : -dt) / 2.5f, 0.0f, 1.0f);  // 2.5 s each way (the song's own 2.5 s of quiet first)
  return dusk;
}

void christmas_world(api::WorldState& w) {
  if (!api::ChristmasOn()) return;
  float fall = 0.0f, cover = 0.0f;
  if (api::event_snow(&fall, &cover)) {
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
    REXLOG_INFO("event: Christmas (D609): {}", admin ? "an admin set the world: the host's hour and weather"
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
  const bool boss_round = api::boss_round(), present_round = !boss_round && api::present_round();
  const bool sunny = boss_round || present_round;
  static std::atomic<int> said_sunny{-1};
  const int kind = boss_round ? 1 : present_round ? 2 : 0;
  if (said_sunny.exchange(kind) != kind)
    REXLOG_INFO("event: Christmas (D610, D613): {}",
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
  const float boss = api::boss_storm();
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

void christmas_snow(double* temperature, double* snow_cover, double* rain_here) {
  if (!api::ChristmasOn()) return;
  if (temperature && !(*temperature <= -3.0f)) *temperature = -3.0f;
  float fall = 0.0f, cover = 0.0f;
  if (api::event_snow(&fall, &cover)) {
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
  const float boss = api::boss_storm();
  if (g_host_storm_now.load(std::memory_order_relaxed)) {
    if (rain_here && boss > 0.0f) *rain_here = std::max(*rain_here, double(0.3f + 0.35f * boss));
    return;
  }
  if (rain_here) *rain_here = 0.3f + 0.35f * boss;  // D426: the snow driving in the boss's storm
}

}  // namespace bf::render::event
