// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// The game port's C++ face (cpp/port) over the core: its types' defaults are the core's, and each module answers
// through it. Built and run by CMake when WeatherSphere is the top-level project (ctest). (That the core gives the same
// results as the C++ these modules were, bit for bit, was proven by an old-against-new harness when they were ported:
// the layout plan's step 5.)
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "port/buffet_input.h"
#include "port/storm_wander.h"
#include "port/weather_mix.h"
#include "port/weather_state_codec.h"
#include "weathersphere.h"

namespace ws = weathersphere;

static int g_failed = 0;
static void Expect(bool ok, const char* what) {
  if (!ok) ++g_failed, std::printf("FAILED: %s\n", what);
}

int main() {
  // The C++ types' defaults (written in the headers) are the core's.
  {
    const ws::WeatherSettings s;
    const WsWeatherSettings c = ws_weather_settings_default();
    Expect(s.day_night == c.day_night && s.hour == c.hour && s.day_minutes == c.day_minutes &&
               s.cloud_cover == c.cloud_cover && s.cloud_rate == c.cloud_rate && s.weather == c.weather &&
               s.fog == c.fog && s.ground_fog == c.ground_fog && s.ground_fog_height == c.ground_fog_height &&
               s.ground_fog_sparse == c.ground_fog_sparse && s.wind == c.wind && s.cloud_height == c.cloud_height &&
               s.dynamic_storm == c.dynamic_storm && s.storm_type == c.storm_type,
           "WeatherSettings' defaults");
    const ws::WorldAnswer a;
    const WsWorldAnswer ca = ws_world_answer_default();
    Expect(a.flags == ca.flags && a.weather_told == ca.weather_told && a.weather_system == ca.weather_system &&
               a.cloud_seconds == ca.cloud_seconds && a.cloud_evolve == ca.cloud_evolve && a.tickets == ca.tickets &&
               a.time_limit == ca.time_limit && a.time_left == ca.time_left,
           "WorldAnswer's defaults");
    const ws::HostChange h;
    const WsHostChange ch = ws_host_change_default();
    Expect(h.day_night == ch.day_night && h.hour == ch.hour && h.cloud_height == ch.cloud_height &&
               h.storm == ch.storm && h.storm_type == ch.storm_type && h.fog_height == ch.fog_height &&
               h.fog_sparse == ch.fog_sparse,
           "HostChange's defaults");
    const ws::HostWorld w;
    const WsHostWorld cw = ws_host_world_default();
    Expect(w.hour == cw.hour && w.cover == cw.cover && w.rate == cw.rate && w.wind == cw.wind &&
               w.cloud_height == cw.cloud_height && w.ground_fog_height == cw.ground_fog_height &&
               w.ground_fog_sparse == cw.ground_fog_sparse && w.seconds_left == cw.seconds_left,
           "HostWorld's defaults");
    const ws::MixerState m;
    const WsMixerState cm = ws_mixer_state_default();
    Expect(m.usual_db == cm.usual_db && m.bed_db == cm.bed_db && m.master == cm.master && m.last_duck == cm.last_duck &&
               m.last_duck_shot == cm.last_duck_shot && m.duck_game == cm.duck_game &&
               m.loops[0].silent_since == cm.loops[0].silent_since,
           "MixerState's defaults");
    const ws::Shot sh;
    const WsShot cs = ws_shot_default();
    Expect(sh.gain == cs.gain && sh.cut == cs.cut && sh.wait == cs.wait && sh.placed == cs.placed, "Shot's defaults");
    const ws::LoopInputs li;
    const WsLoopInputs cl = ws_loop_inputs_default();
    Expect(li.cloud_height == cl.cloud_height && li.wind_here == cl.wind_here && li.playing == cl.playing,
           "LoopInputs' defaults");
  }

  // The sync: a change and an answer both ways.
  {
    ws::WeatherSettings s;
    s.hour = 6.5f, s.weather = 0.9f, s.storm_type = 1, s.day_night = true;
    std::string ask;
    ws::EncodeChange(ask, s);
    Expect(ask.size() == WS_CHANGE_BYTES, "a change's length");
    ws::HostChange c;
    Expect(ws::DecodeChange(ask, 0, c) == ask.size() && c.hour == 6.5 && c.storm_type == 1 && c.day_night == 1,
           "a change read back");
    Expect(ws::DecodeChange(ask.substr(0, 10), 0, c) == std::string::npos, "a short change");
    ws::HostWorld w;
    w.seconds = 77.25, w.tickets = 250;
    std::string reply = "BF43WRLR";
    reply += char(1), reply += char(ws::AnswerFlags(false, true));
    ws::EncodeAnswerBody(reply, w);
    ws::WorldAnswer a;
    Expect(ws::DecodeWorldAnswer(reinterpret_cast<const uint8_t*>(reply.data()), int(reply.size()), a) &&
               a.cloud_seconds == 77.25 && a.tickets == 250 && a.weather_told && a.weather_system,
           "an answer read back");
    Expect(!ws::DecodeWorldAnswer(reinterpret_cast<const uint8_t*>(reply.data()), 40, a), "a short answer");
  }

  // The mix: a loop fades in, a strike's thunder waits for its sound.
  {
    ws::Wave rain;
    for (int i = 0; i < 40000; ++i) rain.lr.push_back(int16_t((i * 37) % 4000 - 2000));
    ws::MakeLoop(rain);
    Expect(rain.frames() == 18000, "a loop's seam cut");
    const ws::Wave* waves[ws::kSoundCount] = {&rain};
    ws::MixerState m;
    m.volume_target = 1.0f, m.loops[ws::kRainSoft].target = 1.0f;
    ws::Listener view;
    const ws::StrikeSound st = ws::StrikeShot(0.0f, 1000.0f, true, 1.0f, view);
    Expect(st.shot.sound == ws::kStrikeDistant && st.shot.wait > 100000 && !st.shot.placed, "a strike's shot");
    m.shots.push_back(st.shot);
    float add[6][ws::kBlock];
    float most = 0.0f;
    for (int b = 0; b < 100; ++b) {
      Expect(ws::Mix(m, waves, view, -40.0f, ws::kBlock, add) == ws::kBlock, "a block mixed");
      for (int i = 0; i < ws::kBlock; ++i) most = std::fmax(most, std::fabs(add[ws::kFL][i]));
    }
    Expect(most > 0.0f && most < 1.0f && m.shots.empty(), "the rain heard, the undecoded thunder dropped");
    std::vector<int16_t> lr;
    ws::FoldToStereo(add, ws::kBlock, lr);
    Expect(lr.size() == 2 * ws::kBlock, "a block folded to stereo");
    Expect(std::strcmp(ws::kSoundFiles[ws::kStrikeClouds], "Lightning_clouds.mp3") == 0, "the sounds' files");
    ws::LoopInputs li;
    li.playing = true, li.weather = 1.0f;
    Expect(ws::LoopTargets(li)[ws::kRainStorm] > 0.89f, "a storm's rain");
    const auto groups = ws::PlayerGroups({{0.0f, 0.0f}, {10.0f, 0.0f}, {900.0f, 0.0f}});
    Expect(groups.size() == 1 && groups[0][0] == 0.0f, "a group of players");
    float x, z, reach;
    Expect(ws::MapArea({{0.0, 0.0}, {200.0, 0.0}}, x, z, reach) && x == 100.0f && reach == 400.0f, "the level's middle");
  }

  // A wet change to and from Soft keeps both ends and moves smoothly.
  {
    const int line = 0, soft = 0;
    auto check = [&](int from, int to) {
      ws::WanderConfig config;
      config.interval_min = config.interval_max = 200.0;
      for (int i = 0; i < ws::kLevelCount; ++i) config.weights[i] = i == to ? 1.0f : 0.0f;
      ws::StormWander w;
      const auto start = ws::Values(line, from), end = ws::Values(line, to);
      w.Start(line, from, start, 1, config);
      Expect(w.Step(200.0) && w.To() == to, "the change began");
      Expect(std::fabs(w.Now().weather - start.weather) < 1e-4f, "the change's start");
      for (int i = 0; i < 140; ++i) {
        const float before = w.Now().weather;
        w.Step(0.5);
        Expect(std::fabs(w.Now().weather - before) <= 0.01f, "no jump in weather");
      }
      Expect(std::fabs(w.Now().weather - end.weather) < 1e-4f, "the change's end");
    };
    check(soft, ws::kLevelFull);
    check(ws::kLevelFull, soft);
  }

  // The buffeting: calm air leaves the sticks, rough air moves them.
  {
    const ws::Sticks rest{};
    const ws::Sticks calm = ws::BuffetSticks(rest, 3.0, 0.0f);
    Expect(calm.lx == 0 && calm.rx == 0, "calm air");
    int moved = 0;
    for (int i = 0; i < 100; ++i) moved += ws::BuffetSticks(rest, i * 0.31, 1.0f).rx != 0;
    Expect(moved > 50, "rough air");
  }

  std::printf("WeatherSphere port (C++ face over core %s): %s\n", ws_version(), g_failed ? "FAILED" : "ok");
  return g_failed ? 1 : 0;
}
