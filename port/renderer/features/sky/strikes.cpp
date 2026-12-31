// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and its NOTICE.
//
// The measured strikes' places: see strikes.h.

#include "strikes.h"

#include <algorithm>
#include <cmath>
#include <mutex>

namespace bf::render::weather {
namespace {
struct Place {
  double start = -1.0;
  float xyz[3] = {};
};
struct View {
  bool known = false;
  float eye[3] = {}, forward[3] = {}, base = 0.0f;
};
std::mutex g_mutex;
Place g_places[4];
View g_view;
}  // namespace

void SetStrikeView(const float eye[3], const float forward[3], float cloud_base) {
  std::lock_guard lock(g_mutex);
  g_view.known = true, g_view.base = cloud_base;
  std::copy(eye, eye + 3, g_view.eye), std::copy(forward, forward + 3, g_view.forward);
}

void PlaceStrike(const WsParityStrike& strike, const float eye[3], const float forward[3], float cloud_base, float out[3]) {
  std::lock_guard lock(g_mutex);
  for (const Place& p : g_places)
    if (p.start == strike.start) {
      std::copy(p.xyz, p.xyz + 3, out);
      return;
    }
  const float heading = std::atan2(forward[0], forward[2]) + strike.bearing * 3.14159265f / 180.0f;
  out[0] = eye[0] + std::sin(heading) * strike.distance;
  out[1] = cloud_base;
  out[2] = eye[2] + std::cos(heading) * strike.distance;
  Place* oldest = &g_places[0];
  for (Place& p : g_places)
    if (p.start < oldest->start) oldest = &p;
  oldest->start = strike.start;
  std::copy(out, out + 3, oldest->xyz);
}

bool ParityStrikeAt(const WsParityStrike& strike, float place[3], float eye[3]) {
  View v;
  {
    std::lock_guard lock(g_mutex);
    v = g_view;
  }
  if (!v.known) return false;
  PlaceStrike(strike, v.eye, v.forward, v.base, place);
  std::copy(v.eye, v.eye + 3, eye);
  return true;
}

}  // namespace bf::render::weather
