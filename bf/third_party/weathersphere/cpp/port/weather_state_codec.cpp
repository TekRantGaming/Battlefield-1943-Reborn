// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// The weather state's wire encoding (weather_state_codec.h): a thin C++ face over the Rust core
// (crates/weathersphere-core/src/codec.rs, through weathersphere.h). The parts and when they came: the world (15 Nov
// 2026), the dynamic storm and the match's rules (19 Nov 2026), the storm's type (D224), the ground fog's depth and
// sparseness (21 Nov 2026), the weather system's switch (D254).
#include "weather_state_codec.h"

#include "weathersphere.h"
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)

namespace weathersphere {

namespace {
WsWeatherSettings ToC(const WeatherSettings& s) {
  WsWeatherSettings c{};
  c.day_night = s.day_night, c.hour = s.hour, c.day_minutes = s.day_minutes, c.cloud_cover = s.cloud_cover;
  c.cloud_rate = s.cloud_rate, c.weather = s.weather, c.fog = s.fog, c.ground_fog = s.ground_fog;
  c.ground_fog_height = s.ground_fog_height, c.ground_fog_sparse = s.ground_fog_sparse, c.wind = s.wind;
  c.cloud_height = s.cloud_height, c.dynamic_storm = s.dynamic_storm, c.storm_type = s.storm_type;
  return c;
}
WeatherSettings FromC(const WsWeatherSettings& c) {
  WeatherSettings s;
  s.day_night = c.day_night, s.hour = c.hour, s.day_minutes = c.day_minutes, s.cloud_cover = c.cloud_cover;
  s.cloud_rate = c.cloud_rate, s.weather = c.weather, s.fog = c.fog, s.ground_fog = c.ground_fog;
  s.ground_fog_height = c.ground_fog_height, s.ground_fog_sparse = c.ground_fog_sparse, s.wind = c.wind;
  s.cloud_height = c.cloud_height, s.dynamic_storm = c.dynamic_storm, s.storm_type = c.storm_type;
  return s;
}
}  // namespace

void PutF32(std::string& b, float v) {
  uint8_t p[4];
  ws_put_f32(v, p);
  b.append(reinterpret_cast<const char*>(p), 4);
}
void PutF64(std::string& b, double v) {
  uint8_t p[8];
  ws_put_f64(v, p);
  b.append(reinterpret_cast<const char*>(p), 8);
}
float GetF32(const uint8_t* p) { return ws_get_f32(p); }
double GetF64(const uint8_t* p) { return ws_get_f64(p); }

void EncodeChange(std::string& ask, const WeatherSettings& s) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("port weather_state_codec"));  // (see NOTICE)
  const WsWeatherSettings c = ToC(s);
  uint8_t out[WS_CHANGE_BYTES];
  const size_t n = ws_encode_change(&c, out);
  ask.append(reinterpret_cast<const char*>(out), n);
}

bool DecodeWorldAnswer(const uint8_t* buf, int n, WorldAnswer& a) {
  WsWorldAnswer c{};
  if (!ws_decode_world_answer(buf, n, &c)) return false;
  a = WorldAnswer{};
  a.flags = c.flags, a.now = FromC(c.now), a.weather_told = c.weather_told, a.weather_system = c.weather_system;
  a.cloud_seconds = c.cloud_seconds, a.cloud_evolve = c.cloud_evolve;
  a.tickets = c.tickets, a.time_limit = c.time_limit, a.time_left = c.time_left;
  return true;
}

size_t DecodeChange(const std::string& data, size_t at, HostChange& c) {
  WsHostChange w{};
  w.day_night = c.day_night, w.hour = c.hour, w.minutes = c.minutes, w.cover = c.cover, w.rate = c.rate;
  w.weather = c.weather, w.fog = c.fog, w.ground_fog = c.ground_fog, w.wind = c.wind;
  w.cloud_height = c.cloud_height, w.storm = c.storm, w.storm_type = c.storm_type;
  w.fog_height = c.fog_height, w.fog_sparse = c.fog_sparse;
  const size_t end = ws_decode_change(reinterpret_cast<const uint8_t*>(data.data()), data.size(), at, &w);
  c.day_night = w.day_night, c.hour = w.hour, c.minutes = w.minutes, c.cover = w.cover, c.rate = w.rate;
  c.weather = w.weather, c.fog = w.fog, c.ground_fog = w.ground_fog, c.wind = w.wind;
  c.cloud_height = w.cloud_height, c.storm = w.storm, c.storm_type = w.storm_type;
  c.fog_height = w.fog_height, c.fog_sparse = w.fog_sparse;
  static_assert(std::string::npos == SIZE_MAX, "ws_decode_change's end is std::string::npos");
  return end;
}

uint8_t AnswerFlags(bool day_night, bool weather_system) { return ws_answer_flags(day_night, weather_system); }

void EncodeAnswerBody(std::string& reply, const HostWorld& w) {
  WsHostWorld c{};
  c.hour = w.hour, c.day_minutes = w.day_minutes, c.cover = w.cover, c.rate = w.rate, c.weather = w.weather;
  c.fog = w.fog, c.ground_fog = w.ground_fog, c.wind = w.wind, c.seconds = w.seconds, c.evolve = w.evolve;
  c.cloud_height = w.cloud_height, c.ground_fog_height = w.ground_fog_height, c.ground_fog_sparse = w.ground_fog_sparse;
  c.storm = w.storm, c.storm_type = w.storm_type, c.tickets = w.tickets, c.time_limit = w.time_limit;
  c.seconds_left = w.seconds_left;
  uint8_t out[WS_ANSWER_BODY_BYTES];
  const size_t n = ws_encode_answer_body(&c, out);
  reply.append(reinterpret_cast<const char*>(out), n);
}

}  // namespace weathersphere
