// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// The weather's sound mix (weather_mix.h): a thin C++ face over the Rust core (crates/weathersphere-core/src/mix.rs,
// through weathersphere.h), which has the levels and their reasons: D185, D187, D207, D208, D212, D225, D298, D299.
#include "weather_mix.h"

#include <algorithm>
#include <cstddef>

#include "weathersphere.h"
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)

namespace weathersphere {

static_assert(kRate == WS_MIX_RATE && kSoundCount == WS_SOUND_COUNT && kLoops == WS_LOOPS && kBlock == WS_BLOCK &&
                  kFL == WS_FL && kFR == WS_FR && kBL == WS_BL && kBR == WS_BR,
              "weather_mix.h's numbers are the core's");
static_assert(kRainSoft == WS_RAIN_SOFT && kRainStorm == WS_RAIN_STORM && kWindTornado == WS_WIND_TORNADO &&
                  kThunderDistant == WS_THUNDER_DISTANT && kStrikeClose == WS_STRIKE_CLOSE &&
                  kStrikeDistant == WS_STRIKE_DISTANT && kStrikeClouds == WS_STRIKE_CLOUDS,
              "weather_mix.h's sounds are the core's");
// A Shot is handed to the core as it is (MixerState::shots' own memory, no copy on the sound thread): its layout is
// WsShot's, field for field.
static_assert(sizeof(Shot) == sizeof(WsShot) && alignof(Shot) == alignof(WsShot), "Shot is WsShot");
static_assert(offsetof(Shot, sound) == offsetof(WsShot, sound) && offsetof(Shot, wait) == offsetof(WsShot, wait) &&
                  offsetof(Shot, at) == offsetof(WsShot, at) && offsetof(Shot, gain) == offsetof(WsShot, gain) &&
                  offsetof(Shot, placed) == offsetof(WsShot, placed) && offsetof(Shot, x) == offsetof(WsShot, x) &&
                  offsetof(Shot, z) == offsetof(WsShot, z) && offsetof(Shot, begun) == offsetof(WsShot, begun) &&
                  offsetof(Shot, pan) == offsetof(WsShot, pan) && offsetof(Shot, cut) == offsetof(WsShot, cut) &&
                  offsetof(Shot, low) == offsetof(WsShot, low),
              "Shot is WsShot, field for field");

const char* const kSoundFiles[kSoundCount] = {
    ws_mix_sound_file(0), ws_mix_sound_file(1), ws_mix_sound_file(2), ws_mix_sound_file(3), ws_mix_sound_file(4),
    ws_mix_sound_file(5), ws_mix_sound_file(6), ws_mix_sound_file(7), ws_mix_sound_file(8)};

namespace {
WsListener ToC(const Listener& v) {
  WsListener c{};
  c.known = v.known;
  for (int k = 0; k < 3; ++k) c.eye[k] = v.eye[k], c.right[k] = v.right[k], c.forward[k] = v.forward[k];
  return c;
}
Shot FromC(const WsShot& c) {
  Shot s;
  s.sound = c.sound, s.wait = c.wait, s.at = c.at, s.gain = c.gain, s.placed = c.placed, s.x = c.x, s.z = c.z;
  s.begun = c.begun, s.cut = c.cut;
  for (int k = 0; k < 4; ++k) s.pan[k] = c.pan[k];
  s.low[0] = c.low[0], s.low[1] = c.low[1];
  return s;
}
}  // namespace

void Resample(const std::vector<float>& lr, int rate, Wave& out) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("port weather_mix"));  // (see NOTICE)
  out.lr.resize(ws_mix_resampled_frames(lr.size() / 2, rate) * 2);
  ws_mix_resample(lr.data(), lr.size(), rate, out.lr.data(), out.lr.size());
}

void MakeLoop(Wave& w) { w.lr.resize(ws_mix_make_loop(w.lr.data(), w.lr.size())); }

void QuadPan(float bearing, float g[4]) { ws_mix_quad_pan(bearing, g); }

float Smooth(float a, float b, float x) { return ws_mix_smooth(a, b, x); }

int Mix(MixerState& m, const Wave* const waves[kSoundCount], const Listener& view, float game_db, int n,
        float add[6][kBlock]) {
  WsMixerState c{};
  for (int l = 0; l < kLoops; ++l) {
    const Loop& p = m.loops[l];
    WsLoop& q = c.loops[l];
    q.gain = p.gain, q.target = p.target, q.at = p.at, q.silent_since = p.silent_since;
    q.low[0] = p.low[0], q.low[1] = p.low[1];
  }
  c.volume = m.volume, c.volume_target = m.volume_target, c.shelter = m.shelter, c.shelter_target = m.shelter_target;
  c.duck_db = m.duck_db, c.usual_db = m.usual_db, c.game_power = m.game_power, c.duck_hold = m.duck_hold;
  c.bed_power = m.bed_power, c.bed_db = m.bed_db, c.master = m.master;
  c.last_duck = m.last_duck, c.last_duck_shot = m.last_duck_shot, c.duck_most = m.duck_most, c.duck_game = m.duck_game;
  WsWave wave[kSoundCount];
  const WsWave* wp[kSoundCount];
  for (int k = 0; k < kSoundCount; ++k) {
    wp[k] = nullptr;
    if (waves[k]) wave[k] = WsWave{waves[k]->lr.data(), waves[k]->lr.size()}, wp[k] = &wave[k];
  }
  const WsListener v = ToC(view);
  size_t kept = m.shots.size();
  n = ws_mix(&c, reinterpret_cast<WsShot*>(m.shots.data()), &kept, wp, &v, game_db, n, add);
  m.shots.resize(kept);  // (only ever smaller: the kept shots are at the front, in order)
  for (int l = 0; l < kLoops; ++l) {
    Loop& p = m.loops[l];
    const WsLoop& q = c.loops[l];
    p.gain = q.gain, p.target = q.target, p.at = q.at, p.silent_since = q.silent_since;
    p.low[0] = q.low[0], p.low[1] = q.low[1];
  }
  m.volume = c.volume, m.volume_target = c.volume_target, m.shelter = c.shelter, m.shelter_target = c.shelter_target;
  m.duck_db = c.duck_db, m.usual_db = c.usual_db, m.game_power = c.game_power, m.duck_hold = c.duck_hold;
  m.bed_power = c.bed_power, m.bed_db = c.bed_db, m.master = c.master;
  m.last_duck = c.last_duck, m.last_duck_shot = c.last_duck_shot, m.duck_most = c.duck_most, m.duck_game = c.duck_game;
  return n;
}

void FoldToStereo(const float add[6][kBlock], int n, std::vector<int16_t>& lr) {
  const size_t at = lr.size();
  lr.resize(at + size_t(std::clamp(n, 0, kBlock)) * 2);
  lr.resize(at + ws_mix_fold_to_stereo(add, n, lr.data() + at, lr.size() - at));
}

bool WriteWav(const std::string& path, const std::vector<int16_t>& lr) {
  return ws_mix_write_wav(path.c_str(), lr.data(), lr.size());
}

std::array<float, kLoops> LoopTargets(const LoopInputs& in) {
  WsLoopInputs c{};
  c.playing = in.playing, c.weather = in.weather, c.storm = in.storm, c.wind = in.wind;
  c.cloud_height = in.cloud_height, c.eye_height_known = in.eye_height_known, c.eye_height = in.eye_height;
  c.rain_here_known = in.rain_here_known, c.rain_here = in.rain_here;
  c.wind_here_known = in.wind_here_known, c.wind_here = in.wind_here;
  std::array<float, kLoops> want{};
  ws_mix_loop_targets(&c, want.data());
  return want;
}

StrikeSound StrikeShot(float x, float z, bool bolt, float strength, const Listener& view) {
  const WsListener v = ToC(view);
  const WsStrikeSound c = ws_mix_strike_shot(x, z, bolt, strength, &v);
  StrikeSound r;
  r.shot = FromC(c.shot), r.distance = c.distance, r.dx = c.dx, r.dz = c.dz;
  return r;
}

bool MapArea(const std::vector<std::array<double, 2>>& points, float& x, float& z, float& reach) {
  static_assert(sizeof(std::array<double, 2>) == 2 * sizeof(double), "x, z pairs");
  return ws_mix_map_area(points.empty() ? nullptr : points.front().data(), points.size(), &x, &z, &reach);
}

std::vector<std::array<float, 2>> PlayerGroups(const std::vector<std::array<float, 2>>& at) {
  static_assert(sizeof(std::array<float, 2>) == 2 * sizeof(float), "x, z pairs");
  std::vector<std::array<float, 2>> groups(at.size() / 2);
  const size_t n = ws_mix_player_groups(at.empty() ? nullptr : at.front().data(), at.size(),
                                        groups.empty() ? nullptr : groups.front().data(), groups.size());
  groups.resize(std::min(n, groups.size()));
  return groups;
}

}  // namespace weathersphere
