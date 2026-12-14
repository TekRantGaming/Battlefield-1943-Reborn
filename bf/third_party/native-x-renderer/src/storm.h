// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-WeatherSphere.md.
//
// D208: the weather as a tropical hurricane over the level (19 Nov 2026, the user: "the weather in general is should be
// based on a tropical hurricane, so the higher percentage, the more the storm is building up, and at 100% weather,
// the hurricane completely engulfs the map. The clouds and sky should replicate the tropical hurricane, in a
// localized manner. Weather should also feel localized too, so areas of the map that aren't directly covered by the
// storm, just experience the wind. Thunder and lighting only happen directly under the storm itself too.").
//
// The match's weather (WorldState::storm) is the hurricane's stage. Its size is the level's own (D213, the user:
// "3km and 10km might be too large for the scale of this game ... It should never be bigger than the map itself"),
// from the level's reach (its capture points' farthest from their middle, and 300 m, SetMapArea): from a quarter of
// the weather the storm is out at sea, 4 reaches from the middle, its rain shield 0.45 of a reach across; it comes in
// as the weather rises, and at 100% its centre is 0.3 of a reach off the middle and its rain shield 1.5 reaches (about
// the level's own size): the level covered, the calm eye (0.09 of the shield) passing over part of it. Full strength
// out to 0.6 of the shield, fading to its edge; between the bands at least 0.75 (run scaleb100: 0.55 left the US base at 55%; run scale100: the shield's falloff
// and 0.4 between the bands left the US base at 15% under a 100% storm). (D208's: 14 km out, a shield of 3.5 km to
// 9 km, its centre 1.8 km off.) Its bearing turns slowly with the world's clock (a full turn in
// about 87 hours: over a match, a few degrees), so every player sees it in the same place.
//
// The storm's strength at a place (0 to 1): calm in the eye (0.15), rising to full at the eyewall (1.8 eyes out),
// falling to nothing at the rain shield's edge, and over that, two rain bands spiralling in (a logarithmic spiral,
// turning anticlockwise as the northern hemisphere's do, slowly with the clock): in a band the strength stays, between
// two it drops to under half. Under a quarter of the weather there is no hurricane: the weather is the same everywhere,
// as before.
//
// The weather where the camera is (WorldState::weather, renderer.cpp's World) is the larger of the storm's strength
// there and the weather outside it (the match's weather, at most 0.15: fair to broken cloud). The rain, the mist, the
// light, the wetness and the rain's sound follow it; the wind is the match's own, everywhere.
#pragma once

#include <cstddef>
#include <cstring>

#include "weathersphere.h"       // the maths: WeatherSphere's Rust core through its C interface
#include "weathersphere_glsl.h"  // kGlsl, embedded from WeatherSphere's shaders/ at build time

namespace native_x_renderer {
namespace storm {

// D224: the storm's type (the user, 20 Nov 2026: "make the Hurricane and storm-type that can be selected, but by
// default we just run the regular storm in the same localized fashion. I want to add more storm types later too"). A
// match chooses one (gm_host.cpp bf_world_storm_type, sent with its world); each type is its own shape in At() and in
// the GLSL's storm_at, placed and sized by the same weather. A new type: a number here, its name, its case in both.
//   kStorm      a thunderstorm: one storm cell, strongest over its middle, with heavier cells in it that drift round;
//               no eye and no spiral bands. The default.
//   kHurricane  D208's tropical hurricane: a calm eye, the eyewall, two spiral rain bands.
enum StormType : int { kStorm = 0, kHurricane = 1, kStormTypes = 2 };
inline const char* StormTypeName(int type) { return type == kHurricane ? "hurricane" : "storm"; }

struct Storm {
  int type = kStorm;    // D224
  bool on = false;      // a storm (the match's weather a quarter or more)
  float cx = 0, cz = 0;  // its centre (world metres)
  float eye = 600.0f;    // the eye's radius
  float radius = 9000.0f;  // the rain shield's
  float gain = 0.0f;     // how strong it is (its stage)
  float spin = 0.0f;     // the bands' turn now (radians)
  float outside = 0.0f;  // the weather outside it
};

// The maths is WeatherSphere's Rust core's (storm.rs, through weathersphere.h; layout plan step 6), the same to the
// bit as the C++ that was here: a storm is handed over as the C interface's WsStorm, which is this struct's layout.
static_assert(sizeof(Storm) == sizeof(WsStorm) && offsetof(Storm, type) == offsetof(WsStorm, type) &&
                  offsetof(Storm, on) == offsetof(WsStorm, on) && offsetof(Storm, cx) == offsetof(WsStorm, cx) &&
                  offsetof(Storm, outside) == offsetof(WsStorm, outside),
              "storm::Storm is WsStorm's layout");
inline WsStorm ToWs(const Storm& s) {
  WsStorm w;
  std::memcpy(&w, &s, sizeof(w));
  return w;
}
inline Storm FromWs(const WsStorm& w) {
  Storm s;
  std::memcpy(&s, &w, sizeof(s));
  return s;
}

inline float Smooth(float a, float b, float x) { return ws_smooth(a, b, x); }

// The storm of a match's weather (0 to 1) on its world clock, over a level whose middle is (mx, mz) and whose reach
// (metres from the middle) is `reach`, of the match's type (D224; every type placed and sized the same): from a
// quarter of the weather, out at sea 4 reaches from the middle with a rain shield of 0.45 reaches, to 0.3 reaches off
// it with a shield of 1.5 at 100%; a hurricane's eye 0.18 of its shield (D226), a storm none; the bearing a full turn
// in 312,000 s of the clock.
inline Storm Of(float weather, double seconds, float mx, float mz, float reach, int type = kStorm) {
  return FromWs(ws_storm_of(weather, seconds, mx, mz, reach, type));
}

// D213: how fast the clouds form and change under the match's weather (the user, 19 Nov 2026: "The cloud change rate
// should also update with the % of the storm to match realistic movement"): the cloud change rate set times this, 1
// in fair weather to 3 at 100%. The host's clock runs it so too (gm_host.cpp, the same formula), so the players' games
// keep with it.
inline float RateFactor(float weather) { return ws_storm_rate_factor(weather); }

// The storm's strength at (x, z), 0 to 1 (before the weather outside it): a thunderstorm (D224) full out to 0.55 of
// its rain shield with three heavier lobes drifting round; a hurricane (D226) calm inside 0.85 of the eye, full by
// 1.25 of it, its dense overcast to 0.4 of the shield, then two spiral bands, at least 0.75 between them (D213).
inline float At(const Storm& s, float x, float z) {
  const WsStorm w = ToWs(s);
  return ws_storm_at(&w, x, z);
}

// The weather at (x, z): the storm's there, or the weather outside it.
inline float WeatherAt(const Storm& s, float x, float z) {
  const WsStorm w = ToWs(s);
  return ws_storm_weather_at(&w, x, z);
}

// The same in GLSL (the clouds), with the storm in two vectors: a = (cx, cz, eye, radius), b = (gain, spin, its type
// plus 1 while there is one (0: none; D224), the volutus).
constexpr const char* kGlsl = ::weathersphere::glsl::storm::kGlsl;

}  // namespace storm
}  // namespace native_x_renderer
