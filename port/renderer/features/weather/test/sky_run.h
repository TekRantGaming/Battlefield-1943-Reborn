// The frames of the sky's comparison (docs/r2d/sky.md), one source for both programs: ours (test_sky.cpp) and the
// reference's (reference.cpp). Before it is included, `g` names the GPU layer (Diligent's or ours), `s` the sky's
// namespace, `Room` the night's rooms. A case is a weather, an hour and a camera; a run draws some frames of it with
// the clock held and moved by hand, in the game's order: the sky over the opaque picture, the clouds over what they
// hide, the rain's cover, the ground fog's fluid, the fog, what falls, the lens, the sun's rays, then the steps of the
// storm's fluid and of the clouds' mass for the next frame (weather_parts.h).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "scene.h"
#include "weather_parts.h"

namespace weather_test {

// The first draw into the picture, compared after each; the others make fields, compared at the end.
enum Pass { kSky, kOver, kFog, kFalling, kLens, kRays, kNight, kPictures, kBlockers = kPictures, kGround, kStorm, kMass, kPasses };
inline const char* const kPassNames[kPasses] = {"sky", "over", "fog", "falling", "lens", "rays", "night", "blockers", "ground", "storm", "mass"};

struct Case {
  const char* name;
  double hour = 11.0;
  float cover = 0.35f, weather = 0.0f, fog = 0.0f, ground_fog = 0.0f, wind = 0.3f, cloud_height = 250.0f;
  int storm_type = 0;
  float temperature = 15.0f, snow_cover = -1.0f, rain_here = -1.0f, ground_wet = -1.0f;
  float haze = 0.0f, haze_blur = 0.0f;
  // What the climate of a match sets (Reborn's world_sync.cpp): the weather's own cloud layers (0 fair, 1 rain, 2
  // hurricane, 3 snow, 4 dust, -1 none said), the dust in the air, the lightning's step (0 none to 4, -1 by the weather).
  int layers = -1, thunder = -1;
  float dust = 0.0f;
  bool water = false;  // the level's water is known, as in the game (else the first frames take it to be 30 m below the
                       // eye, and the clouds' base with it)
  bool wakes = false;  // planes flew through the clouds
  bool circles = false;  // a plane went round in them, over the view
  float grass_white = 0.0f;  // how white the game's grass is drawn under lying snow (the terrain's hook gives it)
  bool in_world = true, speckle = true;  // the snow held by the world, the grass speckled with it (the player's settings)
  float aurora = 0.0f;       // its strength: the host's Calm is 0.2, Moderate 0.45, Strong 0.7, Extreme 1
  int date = 0;              // the day of 1943 the sky is for, 0 none
  float latitude = 19.3f;
  // The community's nights (Reborn's event_music.cpp): the beats of a song in the sky, the neon theme of a map, and the
  // lights of Wake Island's show (1 to 3, 4 the Christmas event's).
  bool beats = false, neon = false;
  int show = 0;
  int camera = 0;  // 0 on the beach, 1 high in the clouds, 2 under the slab, 3 along the beach, 4 down at the ground, 5 toward the low sun, 6 over the shallows,
                   // 7 a flight up through the clouds and down again, 8 the beach, the ground 110 m away, the beach,
                   // 9 in the middle of a cloud, 10 up at the sky, 11 the moon from near, 12 over the road, 13 among the
                   // houses, turning away from frame 24 to 48, 14 before the slab
  bool reflection = false, rooms = false, weapon = true;
  bool sea_ends = false;  // the sea's mesh ends 60 m off, and the sky's pass draws what is past it
  bool panes = false, cockpit = false;  // window glass before the lens; a seat in a vehicle
  bool checker = false;                 // half the clouds' texels a frame (the presets Potato and Low)
  int frames = 16, rate = 60;           // and how many of them are a second
  int small_until = 0;                  // until this frame the picture is smaller: a window or a resolution that changes
  int round_at = 0;                     // from this frame on it is another round: a clear morning, at once
  int roof_until = 0;                   // from this frame on the slab is gone from what stands over the ground
  bool in_view = false;                 // only what the camera sees is drawn from above, as the game does it
  bool still = false;                   // the first frame's camera and picture all along
  int looks[4] = {};                    // these frames' pictures are compared too
  // The parts of weather_parts.h it has.
  bool falling = false, blockers = false, rays = false, field = false, fluid = false, mass = false, strike = false;
  bool lamps = false, effects = false;  // of the night
  int flashes = 0;                      // the setting for flashing lights: 1 reduced, 2 minimal
  bool lightning = true;                // the player's setting
  bool models = false;                  // the wet copies of a gun's and a vehicle's textures, after the frames
  bool grass = false;                   // the grass white with snow, after the frames
  bool changing = false;                // ten minutes of weather that changes; drawn only when it is asked for by name
};

// Whether a list of names, with commas between them, has this one.
inline bool among(const std::string& names, const char* name) {
  return ("," + names + ",").find("," + std::string(name) + ",") != std::string::npos;
}

// Which cases a run draws. A test of the times leaves out those that change their picture on the way, and those whose
// passes another case has already.
inline bool wanted(const Case& c, const std::string& only, const std::string& without, bool times) {
  if (!only.empty()) return among(only, c.name);
  if (among(without, c.name) || c.changing) return false;
  const bool other = c.looks[0] || c.flashes || !c.lightning || c.layers >= 0 || c.beats || c.neon || c.in_view;
  return !(times && other);
}

// The weather of the case "minutes": each kind stays a minute and eases in as the game's world does it (game/world.cpp),
// and the five come twice, so that the second time shows what the first one left behind.
struct Kind {
  const char* name;
  float cover, weather, fog, ground_fog, wind;
  int storm_type;
  float temperature;
};
inline const Kind kKinds[] = {{"clear", 0.35f, 0.0f, 0.0f, 0.0f, 0.3f, 0, 15.0f},
                              {"storm", 0.85f, 0.95f, 0.3f, 0.0f, 0.8f, 0, 15.0f},
                              {"fog", 0.5f, 0.0f, 0.6f, 0.8f, 0.2f, 0, 12.0f},
                              {"snow", 0.9f, 0.7f, 0.2f, 0.0f, 0.4f, 0, -6.0f},
                              {"hurricane", 1.0f, 1.0f, 0.4f, 0.0f, 1.0f, 1, 20.0f}};
constexpr int kKindFrames = 60 * 20;  // twenty frames a second of its clock
constexpr int kMinutesFrames = kKindFrames * int(std::size(kKinds)) * 2;

inline void ease(Case& now, const Kind& to, float dt) {
  const float k = 1.0f - std::exp(-dt / 8.0f);
  const auto toward = [&](float& v, float target, float most) { v += std::clamp((target - v) * k, -most * dt, most * dt); };
  toward(now.weather, to.weather, 0.04f), toward(now.cover, to.cover, 0.04f), toward(now.fog, to.fog, 0.04f);
  toward(now.ground_fog, to.ground_fog, 0.04f), toward(now.wind, to.wind, 0.05f);
  now.storm_type = to.storm_type, now.temperature = to.temperature;
}

inline const std::vector<Case>& cases() {
  static const std::vector<Case> all = [] {
    std::vector<Case> out;
    auto add = [&](const char* name) -> Case& {
      out.push_back(Case{name});
      return out.back();
    };
    add("day");
    { Case& c = add("noon_broken"); c.hour = 12.5, c.cover = 0.6f, c.fog = 0.3f, c.camera = 3, c.rays = true; }
    { Case& c = add("dusk"); c.hour = 18.3, c.cover = 0.5f, c.fog = 0.25f, c.camera = 3; }
    { Case& c = add("night"); c.hour = 0.5, c.cover = 0.2f, c.fog = 0.2f, c.rooms = c.lamps = c.effects = true; }
    { Case& c = add("lamps"); c.hour = 1.0, c.cover = 0.2f, c.lamps = true, c.camera = 3, c.weapon = false; }
    { Case& c = add("fires"); c.hour = 2.0, c.cover = 0.2f, c.effects = true, c.camera = 5; }
    { Case& c = add("fog"); c.hour = 7.5, c.cover = 0.5f, c.fog = 0.8f, c.ground_fog = 0.8f, c.field = true; }
    { Case& c = add("in_clouds"); c.hour = 15.0, c.cover = 0.75f, c.fog = 0.2f, c.camera = 1, c.water = true; }
    { Case& c = add("storm"); c.hour = 14.0, c.cover = 0.6f, c.weather = 0.95f, c.fog = 0.3f, c.wind = 0.8f, c.falling = c.blockers = c.fluid = true; }
    { Case& c = add("hurricane"); c.hour = 16.0, c.cover = 0.6f, c.weather = 1.0f, c.wind = 1.0f, c.storm_type = 1, c.falling = c.fluid = true; }
    { Case& c = add("rain_cover"); c.hour = 13.0, c.cover = 0.7f, c.weather = 0.7f, c.rain_here = 0.8f, c.ground_wet = 0.9f, c.camera = 2, c.falling = c.blockers = true; }
    { Case& c = add("wet_ground"); c.hour = 10.0, c.cover = 0.6f, c.rain_here = 0.6f, c.ground_wet = 1.0f, c.camera = 4, c.falling = c.blockers = true; }
    { Case& c = add("snow"); c.hour = 11.0, c.cover = 0.7f, c.weather = 0.4f, c.temperature = -8.0f, c.snow_cover = 1.0f, c.rain_here = 0.7f, c.falling = c.blockers = true; }
    { Case& c = add("snow_ground"); c.hour = 14.0, c.cover = 0.5f, c.temperature = -5.0f, c.snow_cover = 0.6f, c.camera = 4, c.blockers = true; }
    { Case& c = add("sea"); c.hour = 9.5, c.cover = 0.4f, c.reflection = true, c.fog = 0.1f, c.camera = 6; }
    { Case& c = add("panes"); c.hour = 10.5, c.cover = 0.4f, c.reflection = c.panes = true, c.camera = 2; }
    { Case& c = add("cockpit"); c.hour = 13.0, c.cover = 0.7f, c.weather = 0.7f, c.rain_here = 0.8f, c.ground_wet = 0.9f, c.camera = 3, c.cockpit = true, c.frames = 40; }
    { Case& c = add("haze"); c.hour = 15.5, c.cover = 0.45f, c.haze = 0.8f, c.haze_blur = 0.7f; }
    { Case& c = add("rays"); c.hour = 17.2, c.cover = 0.3f, c.fog = 0.1f, c.camera = 5, c.rays = true; }
    { Case& c = add("mass"); c.hour = 13.5, c.cover = 0.55f, c.weather = 0.5f, c.mass = true; }
    { Case& c = add("grass"); c.hour = 13.0, c.cover = 0.7f, c.weather = 0.7f, c.temperature = -5.0f, c.snow_cover = 1.0f, c.grass = true, c.frames = 4; }
    { Case& c = add("models"); c.hour = 13.0, c.cover = 0.7f, c.weather = 0.7f, c.rain_here = 0.8f, c.ground_wet = 0.9f, c.models = true, c.frames = 4; }
    { Case& c = add("fast_clouds"); c.hour = 12.5, c.cover = 0.6f, c.camera = 1, c.checker = c.water = true; }
    { Case& c = add("fast_storm"); c.hour = 15.0, c.cover = 0.6f, c.weather = 0.9f, c.wind = 0.8f, c.camera = 3, c.checker = true; }
    { Case& c = add("dawn"); c.hour = 6.17, c.cover = 0.45f, c.fog = 0.15f, c.ground_fog = 0.3f, c.layers = 0, c.camera = 5, c.water = c.field = c.rays = true; }
    { Case& c = add("rain_day"); c.hour = 10.0, c.cover = 0.8f, c.weather = 0.8f, c.fog = 0.2f, c.rain_here = 0.7f, c.layers = 1, c.thunder = 0, c.camera = 3, c.water = c.falling = c.blockers = c.field = true; }
    { Case& c = add("blizzard"); c.hour = 12.0, c.cover = 0.9f, c.weather = 1.0f, c.wind = 1.0f, c.fog = 0.5f, c.temperature = -12.0f, c.rain_here = 1.0f, c.layers = 3, c.thunder = 0, c.water = c.falling = c.blockers = c.fluid = true; }
    // (As a match has them on the preset Low: pair.py's worlds of these names on Iwo Jima.)
    { Case& c = add("low_storm"); c.hour = 16.0, c.cover = 1.0f, c.weather = 0.95f, c.fog = 1.0f, c.wind = 1.0f, c.camera = 5, c.checker = c.water = c.falling = c.blockers = c.fluid = true; }
    { Case& c = add("low_night_storm"); c.hour = 18.5, c.cover = 0.9f, c.weather = 1.0f, c.fog = 0.5f, c.ground_fog = 0.5f, c.camera = 5, c.checker = c.water = c.falling = c.blockers = c.fluid = c.field = true; }
    // (As a match has them for its first minutes, where the weather at the eye is under the world's: Guadalcanal's village.)
    { Case& c = add("match_night"); c.hour = 18.5, c.cover = 0.15f, c.wind = 0.3f, c.camera = 5, c.water = c.rooms = c.lamps = true; }
    { Case& c = add("match_night_storm"); c.hour = 18.5, c.cover = 0.9f, c.weather = 0.91f, c.fog = 0.5f, c.ground_fog = 0.5f, c.wind = 0.3f, c.camera = 5, c.water = c.falling = c.blockers = c.fluid = c.field = true; }
    { Case& c = add("match_night_storm_up"); c.hour = 18.5, c.cover = 0.9f, c.weather = 0.88f, c.fog = 0.5f, c.ground_fog = 0.5f, c.wind = 0.3f, c.camera = 3, c.water = c.falling = c.blockers = c.fluid = c.field = true; }
    { Case& c = add("match_storm"); c.hour = 16.0, c.cover = 1.0f, c.weather = 0.91f, c.fog = 1.0f, c.wind = 1.0f, c.camera = 5, c.water = c.falling = c.blockers = c.fluid = true; }
    { Case& c = add("match_storm_up"); c.hour = 16.0, c.cover = 1.0f, c.weather = 0.88f, c.fog = 1.0f, c.wind = 1.0f, c.camera = 3, c.water = c.falling = c.blockers = c.fluid = true; }
    { Case& c = add("low_night"); c.hour = 18.5, c.cover = 0.15f, c.camera = 5, c.checker = c.water = true; }
    { Case& c = add("dust"); c.hour = 14.0, c.cover = 0.5f, c.weather = 0.5f, c.wind = 0.8f, c.fog = 0.3f, c.dust = 0.6f, c.layers = 4, c.thunder = 0, c.water = c.falling = c.field = true; }
    { Case& c = add("sandstorm"); c.hour = 16.5, c.cover = 0.6f, c.weather = 1.0f, c.wind = 1.0f, c.fog = 0.5f, c.dust = 1.0f, c.layers = 4, c.thunder = 0, c.camera = 3, c.water = c.falling = c.blockers = c.fluid = true; }
    { Case& c = add("hurricane_day"); c.hour = 11.0, c.cover = 0.9f, c.weather = 0.95f, c.wind = 1.0f, c.storm_type = 1, c.rain_here = 0.9f, c.layers = 2, c.thunder = 3, c.camera = 6, c.reflection = true, c.water = c.falling = c.blockers = c.fluid = true; }
    { Case& c = add("distant"); c.hour = 21.0, c.cover = 0.6f, c.weather = 0.7f, c.wind = 0.5f, c.rain_here = 0.3f, c.layers = 1, c.thunder = 1, c.water = c.falling = c.strike = true; }
    { Case& c = add("white_grass"); c.hour = 9.0, c.cover = 0.8f, c.weather = 0.6f, c.fog = 0.2f, c.temperature = -8.0f, c.snow_cover = 1.0f, c.rain_here = 0.6f, c.layers = 3, c.thunder = 0, c.grass_white = 1.0f, c.camera = 4, c.water = c.falling = c.blockers = true, c.in_world = c.speckle = false; }
    { Case& c = add("snow_road"); c.hour = 10.0, c.cover = 0.6f, c.temperature = -6.0f, c.snow_cover = 0.8f, c.camera = 12, c.blockers = true; }
    { Case& c = add("snow_road_view"); c.hour = 10.0, c.cover = 0.6f, c.temperature = -6.0f, c.snow_cover = 0.8f, c.camera = 12, c.blockers = true, c.in_world = c.speckle = false; }
    { Case& c = add("snow_turned"); c.hour = 13.0, c.cover = 0.6f, c.temperature = -6.0f, c.snow_cover = 1.0f, c.camera = 13, c.frames = 60, c.rate = 30, c.blockers = c.in_view = true, c.weapon = false, c.looks[0] = 23, c.looks[1] = 47, c.looks[2] = 48; }
    { Case& c = add("snow_roof"); c.hour = 12.0, c.cover = 0.9f, c.weather = 0.7f, c.temperature = -10.0f, c.rain_here = 1.0f, c.snow_cover = 1.0f, c.layers = 3, c.thunder = 0, c.camera = 14, c.frames = 1320, c.rate = 20, c.roof_until = 520, c.blockers = c.in_view = c.still = true, c.weapon = false, c.looks[0] = 519, c.looks[1] = 560, c.looks[2] = 920; }
    { Case& c = add("aurora_calm"); c.hour = 22.5, c.cover = 0.15f, c.aurora = 0.2f, c.camera = 10; }
    { Case& c = add("aurora"); c.hour = 0.5, c.cover = 0.3f, c.fog = 0.15f, c.aurora = 0.7f, c.camera = 10; }
    { Case& c = add("aurora_snow"); c.hour = 1.0, c.cover = 0.25f, c.temperature = -8.0f, c.snow_cover = 1.0f, c.aurora = 1.0f, c.blockers = true; }
    { Case& c = add("aurora_sea"); c.hour = 23.5, c.cover = 0.2f, c.aurora = 1.0f, c.date = 94, c.reflection = true, c.camera = 6; }
    { Case& c = add("stars"); c.hour = 22.0, c.cover = 0.1f, c.date = 94, c.camera = 10; }
    { Case& c = add("moon_half"); c.hour = 20.5, c.cover = 0.1f, c.date = 100, c.camera = 11, c.weapon = false; }
    { Case& c = add("moon_full"); c.hour = 23.0, c.cover = 0.35f, c.fog = 0.2f, c.date = 139, c.rooms = c.lamps = true; }
    { Case& c = add("june_dawn"); c.hour = 4.4, c.cover = 0.4f, c.fog = 0.2f, c.date = 172, c.latitude = 48.0f, c.camera = 5, c.rays = true; }
    { Case& c = add("december_noon"); c.hour = 12.0, c.cover = 0.4f, c.date = 355, c.latitude = 48.0f, c.camera = 3, c.rays = true; }
    { Case& c = add("song"); c.hour = 23.0, c.cover = 0.6f, c.weather = 0.9f, c.wind = 0.6f, c.fog = 0.3f, c.beats = c.neon = true, c.falling = c.fluid = c.lamps = true; }
    { Case& c = add("neon"); c.hour = 23.0, c.cover = 0.4f, c.fog = 0.3f, c.ground_fog = 0.4f, c.neon = c.field = true, c.camera = 3; }
    { Case& c = add("show_lights"); c.hour = 22.0, c.cover = 0.4f, c.fog = 0.2f, c.show = 1; }
    { Case& c = add("show_club"); c.hour = 22.0, c.cover = 0.4f, c.fog = 0.2f, c.show = 2, c.beats = c.field = true; }
    { Case& c = add("show_storm"); c.hour = 22.0, c.cover = 0.7f, c.weather = 0.95f, c.wind = 0.8f, c.show = 3, c.beats = c.falling = c.fluid = true, c.camera = 3; }
    { Case& c = add("show_christmas"); c.hour = 20.0, c.cover = 0.5f, c.weather = 0.3f, c.temperature = -6.0f, c.snow_cover = 0.8f, c.show = 4, c.falling = c.blockers = true; }
    { Case& c = add("wakes"); c.hour = 15.0, c.cover = 0.6f, c.fog = 0.2f, c.camera = 9, c.weapon = false, c.water = c.wakes = true; }
    { Case& c = add("wakes_over"); c.hour = 12.0, c.cover = 0.5f, c.camera = 3, c.wakes = c.circles = true; }
    { Case& c = add("wakes_clear"); c.hour = 16.0, c.cover = 0.0f, c.camera = 3, c.wakes = c.circles = true; }
    { Case& c = add("wakes_none"); c.hour = 12.0, c.cover = 0.5f, c.camera = 3; }
    { Case& c = add("flight"); c.hour = 15.0, c.cover = 0.6f, c.fog = 0.2f, c.camera = 7, c.weapon = false, c.frames = 300, c.rate = 20, c.looks[0] = 70, c.looks[1] = 150, c.looks[2] = 230; }
    { Case& c = add("flight_storm"); c.hour = 15.0, c.cover = 0.6f, c.weather = 0.9f, c.wind = 0.8f, c.camera = 7, c.weapon = false, c.frames = 300, c.rate = 20, c.falling = c.fluid = true, c.looks[0] = 70, c.looks[1] = 150, c.looks[2] = 230; }
    { Case& c = add("respawn"); c.hour = 10.0, c.cover = 0.5f, c.weather = 0.7f, c.fog = 0.3f, c.camera = 8, c.frames = 36, c.falling = c.blockers = c.field = c.rays = true, c.looks[0] = 12, c.looks[1] = 23, c.looks[2] = 24; }
    { Case& c = add("larger"); c.hour = 13.0, c.cover = 0.6f, c.weather = 0.8f, c.fog = 0.3f, c.frames = 32, c.small_until = 16, c.falling = c.blockers = c.fluid = true, c.looks[0] = 15, c.looks[1] = 16; }
    { Case& c = add("next_round"); c.hour = 22.0, c.cover = 0.7f, c.weather = 0.95f, c.fog = 0.4f, c.wind = 0.8f, c.frames = 80, c.rate = 20, c.round_at = 60, c.falling = c.blockers = c.fluid = true, c.looks[0] = 59, c.looks[1] = 60, c.looks[2] = 64; }
    { Case& c = add("after_snow"); c.hour = 14.0, c.cover = 0.7f, c.weather = 0.7f, c.temperature = -8.0f, c.camera = 4, c.frames = 80, c.rate = 20, c.round_at = 60, c.falling = c.blockers = true, c.looks[0] = 59, c.looks[1] = 60, c.looks[2] = 64; }
    { Case& c = add("minutes"); c.hour = 15.0, c.camera = 3, c.rate = 20, c.changing = c.falling = c.blockers = c.field = c.fluid = c.rays = c.lamps = true; }
    { Case& c = add("strike"); c.hour = 22.0, c.cover = 0.7f, c.weather = 0.95f, c.wind = 0.6f, c.falling = c.strike = true; }
    const Case strike = out.back();
    for (const char* name : {"strike_reduced", "strike_minimal", "strike_off"}) {
      Case c = strike;
      c.name = name, c.flashes = name[7] == 'r' ? 1 : name[7] == 'm' ? 2 : 0, c.lightning = name[7] != 'o';
      out.push_back(c);
    }
    return out;
  }();
  return all;
}

inline Camera camera_of(const Case& c, int frame) {
  Camera out;
  if (c.still) frame = 0;
  const float f = float(frame);
  switch (c.camera) {
    case 10: out.eye[0] = 6.0f, out.eye[2] = -262.0f + 0.05f * f, out.eye[1] = ground(6.0f, -262.0f) + 4.0f, out.yaw = 12.0f + 0.4f * f, out.pitch = 24.0f; break;
    case 11: {
      float to[3], power;
      s::SetSkyDate(c.date, c.latitude, c.hour);
      s::NightLightFrom(c.hour, to, power);
      out.eye[0] = 6.0f, out.eye[2] = -262.0f, out.eye[1] = ground(6.0f, -262.0f) + 4.0f, out.fov = 6.0f;
      out.yaw = std::atan2(to[0], to[2]) * 57.29578f + 0.05f * f, out.pitch = std::asin(std::clamp(to[1], -1.0f, 1.0f)) * 57.29578f;
      break;
    }
    case 12: out.eye[0] = 8.0f, out.eye[2] = -172.0f + 0.05f * f, out.eye[1] = ground(8.0f, -172.0f) + 5.0f, out.yaw = 12.0f + 0.3f * f, out.pitch = -16.0f; break;
    case 13: out.eye[0] = 0.11f * f, out.eye[2] = -150.0f, out.eye[1] = ground(0.0f, -150.0f) + 9.0f, out.yaw = frame >= 24 && frame < 48 ? 0.0f : 180.0f, out.pitch = -10.0f; break;
    case 14: out.eye[0] = 4.0f, out.eye[2] = -216.0f, out.eye[1] = ground(4.0f, -216.0f) + 2.2f, out.pitch = -4.0f; break;
    case 1: out.eye[0] = -80.0f + 1.4f * f, out.eye[1] = 420.0f, out.eye[2] = -500.0f + 1.1f * f, out.yaw = 25.0f, out.pitch = -8.0f; break;
    case 2: out.eye[0] = 4.0f, out.eye[2] = -206.0f + 0.02f * f, out.eye[1] = ground(4.0f, -206.0f) + 1.7f, out.yaw = 12.0f + 0.3f * f, out.pitch = 4.0f; break;
    case 3: out.eye[0] = 30.0f, out.eye[2] = -240.0f + 0.05f * f, out.eye[1] = ground(30.0f, -240.0f) + 1.7f, out.yaw = 128.0f + 0.4f * f, out.pitch = 14.0f; break;
    case 4: out.eye[0] = 20.0f, out.eye[2] = -150.0f + 0.05f * f, out.eye[1] = ground(20.0f, -150.0f) + 1.7f, out.yaw = 40.0f + 0.3f * f, out.pitch = -28.0f; break;
    case 5: out.eye[0] = 30.0f, out.eye[2] = -240.0f + 0.05f * f, out.eye[1] = ground(30.0f, -240.0f) + 1.7f, out.yaw = 54.0f + 0.4f * f, out.pitch = 10.0f; break;
    case 7: {
      const float up = 0.5f - 0.5f * std::cos(f * 6.2831853f / 300.0f);
      out.eye[0] = -80.0f + 2.8f * f, out.eye[1] = 180.0f + 900.0f * up, out.eye[2] = -500.0f + 2.8f * f;
      out.yaw = 25.0f + 0.5f * f, out.pitch = 18.0f * std::sin(f * 6.2831853f / 300.0f);
      break;
    }
    case 8: {
      Case there = c;
      there.camera = frame >= 12 && frame < 24 ? 4 : 0;
      return camera_of(there, frame);
    }
    case 9: out.eye[0] = 564.0f + 0.6f * f, out.eye[1] = 583.0f, out.eye[2] = 144.0f - 0.7f * f, out.yaw = 140.0f + 0.3f * f, out.pitch = -6.0f; break;
    case 6: out.eye[0] = 18.0f, out.eye[2] = -302.0f + 0.05f * f, out.eye[1] = kSea + 3.2f, out.yaw = -12.0f + 0.4f * f, out.pitch = -3.0f; break;
    default: out.eye[0] = 6.0f, out.eye[2] = -262.0f + 0.05f * f, out.eye[1] = ground(6.0f, -262.0f) + 4.0f, out.yaw = -8.0f + 0.4f * f, out.pitch = 3.0f; break;
  }
  return out;
}

// What stands over the ground and is drawn from above in this frame, a bit a box: in the game only what the view shows
// is drawn at all.
inline uint32_t boxes_of(const Case& c, const Camera& camera, int index) {
  const std::vector<float>& corners = blocker_corners();
  uint32_t out = 0;
  for (uint32_t box = 0; box < corners.size() / 144; ++box) {
    if (c.roof_until && index >= c.roof_until && box >= kSlab && box < kSlab + kSlabParts) continue;
    int outside[5] = {};
    for (uint32_t i = 0; i < 36; ++i) {
      float clip[3] = {};
      for (int row = 0; row < 3; ++row)
        for (int k = 0; k < 3; ++k) clip[row] += camera.forward[row][k] * (corners[box * 144 + i * 4 + k] - camera.eye[k]);
      const float side[5] = {clip[2], clip[2] - clip[0], clip[2] + clip[0], clip[2] - clip[1], clip[2] + clip[1]};
      for (int k = 0; k < 5; ++k) outside[k] += side[k] < 0.0f;
    }
    if (!c.in_view || std::none_of(outside, outside + 5, [](int n) { return n == 36; })) out |= 1u << box;
  }
  return out;
}

struct RunOptions {
  uint32_t width = 1280, height = 720;
  bool full = true;          // the whole passes, not their variants
  bool lean = true;          // the fog's variants leave out more (ours; the reference has no such programs)
  bool wait = false;         // each variant is waited for (ours), or the first frames are drawn by the whole passes
  bool reach = true;         // the clouds' march asks where the clouds can be (ours; the reference has no such map)
  bool still = false;        // the first frame's camera and picture all along (for the times)
  int frames = 0;            // 0: the case's
  int timed = 8;             // the last so many frames give the times
  double settle = 0.0;       // seconds of the PC's clock to go on for before the frames (the variants are made by threads)
  std::function<void(bool timed)> on_frame;  // false when a frame begins, true after one that gives the times
};
struct RunResult {
  bool ok = false;
  Field after[kPictures];  // the picture after each pass of the last frame
  std::vector<std::pair<std::string, Field>> fields;
  std::vector<double> gpu_ms[kPasses], cpu_ms[kPasses];
  double grown_mb = 0.0;  // the case "minutes": what the program holds more after the second round than after the first
  uint32_t reach_maps = 0;  // how often the map of where the clouds can be was made
};

// What the case "minutes" looks at on its way: the picture's mean colour each second of its clock, the picture itself at
// the end of each kind, the memory the program holds there, and the frames that kept the processor longest.
class Watch {
 public:
  void frame(Host& host, g::ITexture* picture, int index, double cpu_ms, RunResult& out) {
    const int kind = index / kKindFrames, in_kind = index % kKindFrames;
    longest_.push_back({cpu_ms, index});
    std::sort(longest_.rbegin(), longest_.rend());
    if (longest_.size() > 6) longest_.pop_back();
    if ((index + 1) % 20) return;
    Field now;
    if (!host.read(picture, now)) return;
    double mean[3] = {};
    for (size_t i = 0; i < now.texels.size(); ++i)
      if (i % 4 < 3) mean[i % 4] += now.texels[i];
    for (double& m : mean) m /= double(now.width) * now.height;
    light_.push_back((mean[0] + mean[1] + mean[2]) / 3.0);
    for (const double m : mean) series_.push_back(float(m));
    series_.push_back(float(light_.back()));
    if (in_kind + 1 < kKindFrames) return;
    const char* name = kKinds[size_t(kind) % std::size(kKinds)].name;
    double pictures = double(now.texels.capacity());  // what this test keeps of them does not count
    for (const Field& each : out.after) pictures += double(each.texels.capacity());
    for (const auto& each : out.fields) pictures += double(each.second.texels.capacity());
    held_.push_back(host.held_mb() - pictures * sizeof(float) / double(1 << 20));
    std::printf("  %3d s: a minute of %-9s  light %.4f, the program holds %.0f MB\n", (index + 1) / 20, name, light_.back(), held_.back());
    out.fields.push_back({"round" + std::to_string(kind / int(std::size(kKinds)) + 1) + "_" + name, std::move(now)});
  }
  void end(RunResult& out) {
    Field f;
    f.width = uint32_t(light_.size()), f.height = 1, f.texels = std::move(series_);
    out.fields.push_back({"light", std::move(f)});
    size_t most = 1;
    for (size_t i = 1; i < light_.size(); ++i)
      if (std::fabs(light_[i] - light_[i - 1]) > std::fabs(light_[most] - light_[most - 1])) most = i;
    std::printf("  the light's largest step from one second to the next: %.4f to %.4f at %zu s\n", light_[most - 1], light_[most], most + 1);
    std::printf("  the longest frames of the processor:");
    for (const auto& [ms, index] : longest_)
      std::printf(" %.1f ms at %.1f s (%s)", ms, double(index + 1) / 20.0, kKinds[size_t(index / kKindFrames) % std::size(kKinds)].name);
    std::printf("\n");
    out.grown_mb = held_.back() - held_[std::size(kKinds) - 1];
    std::printf("  the second five minutes hold %+.0f MB more than the first\n", out.grown_mb);
  }

 private:
  std::vector<std::pair<double, int>> longest_;
  std::vector<double> light_, held_;
  std::vector<float> series_;
};

// Textures of one size, made once (with the weather's textures of the scene).
class Pictures {
 public:
  Pictures(Host& host, uint32_t width, uint32_t height) : host_(host), width_(width), height_(height) {
    color = make(g::TEX_FORMAT_RGBA16_FLOAT, "scene color", nullptr, 0, g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET);
    const Terrain& t = terrain();
    g::TextureDesc d;
    d.Name = "terrain heights", d.Type = g::RESOURCE_DIM_TEX_2D_ARRAY, d.Width = d.Height = kTerrainSize, d.ArraySize = 1;
    d.Format = g::TEX_FORMAT_R32_FLOAT, d.BindFlags = g::BIND_SHADER_RESOURCE, d.Usage = g::USAGE_IMMUTABLE;
    g::TextureSubResData sub(t.heights.data(), kTerrainSize * 4);
    g::TextureData data(&sub, 1);
    host.device->CreateTexture(d, &data, &heights);
    std::vector<g::TextureSubResData> sizes;
    for (const auto& each : road_map()) sizes.push_back(g::TextureSubResData(each.data(), kRoadSize >> sizes.size()));
    g::TextureDesc r;
    r.Name = "the roads from above", r.Type = g::RESOURCE_DIM_TEX_2D, r.Width = r.Height = kRoadSize;
    r.MipLevels = uint32_t(sizes.size()), r.Format = g::TEX_FORMAT_R8_UNORM;
    r.BindFlags = g::BIND_SHADER_RESOURCE, r.Usage = g::USAGE_IMMUTABLE;
    g::TextureData levels(sizes.data(), uint32_t(sizes.size()));
    host.device->CreateTexture(r, &levels, &roads);
  }
  struct Frame {
    Camera camera;
    g::RefCntAutoPtr<g::ITexture> color, depth, world_depth, mask, sea, sea_floor, glass, finished;
  };
  static int key(const Case& c, int frame) {
    return c.camera * 20000 + frame * 16 + (c.weapon ? 1 : 0) + (c.reflection ? 2 : 0) + (c.panes ? 4 : 0) + (c.sea_ends ? 8 : 0);
  }
  void forget(const Case& c, int frame) { frames_.erase(key(c, frame)); }
  uint32_t width() const { return width_; }
  uint32_t height() const { return height_; }
  const Frame& of(const Case& c, int frame) {
    Frame& f = frames_[key(c, frame)];
    if (f.color) return f;
    f.camera = camera_of(c, frame);
    f.camera.look(width_, height_);
    View v = render(f.camera, width_, height_, c.weapon);
    const auto end_it = [&](View& of) {
      if (!c.sea_ends) return;
      for (size_t i = 0; i < of.depth.size(); ++i)
        if (0.1f / std::max(of.world_depth[i], 1e-9f) > 60.0f) of.depth[i] = of.world_depth[i] = 0.0f;
    };
    end_it(v);
    f.color = make(g::TEX_FORMAT_RGBA16_FLOAT, "opaque color", v.color.data(), 8, g::BIND_SHADER_RESOURCE);
    f.depth = make(g::TEX_FORMAT_R32_FLOAT, "depth", v.depth.data(), 4, g::BIND_SHADER_RESOURCE);
    f.world_depth = make(g::TEX_FORMAT_R32_FLOAT, "world depth", v.world_depth.data(), 4, g::BIND_SHADER_RESOURCE);
    f.mask = make(g::TEX_FORMAT_RGBA8_UNORM, "surface mask", v.mask.data(), 4, g::BIND_SHADER_RESOURCE);
    if (c.reflection) {
      // The sea's own depth: where the nearest thing lies at the sea's height. And the depth of what is under it.
      std::vector<float> sea(v.depth.size());
      for (size_t i = 0; i < sea.size(); ++i) {
        if (v.depth[i] <= 0.0f || v.depth[i] != v.world_depth[i]) continue;
        const float x = (float(i % width_) + 0.5f) / float(width_) * f.camera.to_ndc[0] + f.camera.to_ndc[2];
        const float y = (float(i / width_) + 0.5f) / float(height_) * f.camera.to_ndc[1] + f.camera.to_ndc[3];
        const float up = f.camera.inverse[1][0] * x + f.camera.inverse[1][1] * y + f.camera.inverse[1][2];
        if (std::fabs(f.camera.eye[1] + up * 0.1f / v.depth[i] - kSea) < 0.02f) sea[i] = v.depth[i];
      }
      // And how much of it shows through what is drawn over it: nothing under after_sea's smoke.
      std::vector<float> mask(sea.size() * 2);
      for (size_t i = 0; i < sea.size(); ++i) {
        const uint32_t x = uint32_t(i % width_), y = uint32_t(i / width_);
        const bool smoke = x >= width_ / 4 && x < width_ / 3 && y >= height_ * 5 / 8 && y < height_ * 7 / 8;
        mask[i * 2] = sea[i], mask[i * 2 + 1] = smoke ? 0.0f : 1.0f;
      }
      f.sea = make(g::TEX_FORMAT_RG32_FLOAT, "sea mask", mask.data(), 8, g::BIND_SHADER_RESOURCE);
      View dry = render(f.camera, width_, height_, false, false);
      end_it(dry);
      f.sea_floor = make(g::TEX_FORMAT_R32_FLOAT, "the depth under the sea", dry.world_depth.data(), 4, g::BIND_SHADER_RESOURCE);
    }
    if (c.panes) f.glass = make(g::TEX_FORMAT_R32_FLOAT, "glass mask", glass(f.camera, width_, height_).data(), 4, g::BIND_SHADER_RESOURCE);
    // The picture a night's frame ends with: the scene twelve times darker, eight bits a channel.
    f.finished = make(g::TEX_FORMAT_RGBA8_UNORM, "finished picture", v.finished.data(), 4, g::BIND_SHADER_RESOURCE);
    return f;
  }
  struct Shadows {
    g::RefCntAutoPtr<g::ITexture> texture;
    float cascades[3][3][4];
  };
  const Shadows& shadows(const Case& c) {
    Shadows& s = shadows_[c.camera];
    if (s.texture) return s;
    const float light[3] = {0.35f, 0.88f, -0.32f};
    const Shadow made = shadow(light, camera_of(c, 0).eye);
    std::memcpy(s.cascades, made.cascades, sizeof(s.cascades));
    g::TextureDesc d;
    d.Name = "shadow map", d.Type = g::RESOURCE_DIM_TEX_2D_ARRAY, d.Width = d.Height = kShadowSize, d.ArraySize = 3;
    d.Format = g::TEX_FORMAT_R32_FLOAT, d.BindFlags = g::BIND_SHADER_RESOURCE, d.Usage = g::USAGE_IMMUTABLE;
    g::TextureSubResData subs[3];
    for (int i = 0; i < 3; ++i) subs[i] = g::TextureSubResData(made.depth[i].data(), kShadowSize * 4);
    g::TextureData data(subs, 3);
    host_.device->CreateTexture(d, &data, &s.texture);
    return s;
  }
  // The picture as the sea left it, with what is drawn over a part of the water after it: a light patch of smoke.
  bool after_sea(g::IDeviceContext& x) {
    if (!after_) {
      after_ = make(g::TEX_FORMAT_RGBA16_FLOAT, "the picture after the sea", nullptr, 0, g::BIND_SHADER_RESOURCE);
      std::vector<uint16_t> texels(size_t(width_) * height_ * 4);
      for (size_t i = 0; i < texels.size(); ++i) texels[i] = to_half(i % 4 == 3 ? 1.0f : 0.8f);
      smoke_ = make(g::TEX_FORMAT_RGBA16_FLOAT, "smoke", texels.data(), 8, g::BIND_SHADER_RESOURCE);
      if (!after_ || !smoke_) return false;
    }
    x.SetRenderTargets(0, nullptr, nullptr, g::RESOURCE_STATE_TRANSITION_MODE_NONE);
    g::CopyTextureAttribs copy(color, kMove, after_, kMove);
    x.CopyTexture(copy);
    g::CopyTextureAttribs patch(smoke_, kMove, color, kMove);
    const g::Box part(width_ / 4, width_ / 3, height_ * 5 / 8, height_ * 7 / 8);
    patch.pSrcBox = &part;
    patch.DstX = part.MinX, patch.DstY = part.MinY;
    x.CopyTexture(patch);
    return true;
  }
  g::ITextureView* after() { return after_->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE); }
  g::RefCntAutoPtr<g::ITexture> color, heights, roads;

 private:
  g::RefCntAutoPtr<g::ITexture> make(g::TEXTURE_FORMAT format, const char* name, const void* texels, uint32_t size,
                                     g::BIND_FLAGS bind) {
    g::TextureDesc d;
    d.Name = name, d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = width_, d.Height = height_, d.Format = format, d.BindFlags = bind;
    d.Usage = texels ? g::USAGE_IMMUTABLE : g::USAGE_DEFAULT;
    g::TextureSubResData sub(texels, uint64_t(width_) * size);
    g::TextureData data(&sub, 1);
    g::RefCntAutoPtr<g::ITexture> out;
    host_.device->CreateTexture(d, texels ? &data : nullptr, &out);
    return out;
  }
  Host& host_;
  uint32_t width_, height_;
  g::RefCntAutoPtr<g::ITexture> after_, smoke_;
  std::map<int, Frame> frames_;
  std::map<int, Shadows> shadows_;
};

inline void settings(const Case& c, s::Sky& sky) {
  s::SetSkyLightning(c.lightning);
  s::SetParityLightning(true);
  s::SetSnowNoLightning(true);
  s::SetSkyLightningStep(c.thunder);
  s::SetWeatherFixes(true, true);
  s::SetCloudShadows(true);
  s::SetStormSway(true);
  s::SetWindShake(false);
  sky.SetStormEdgeSoft(true);
  sky.SetFrostSpec(true);
  sky.SetFrostMeasured(true, false);
  sky.SetLensLooks(false, true, true, true);
  sky.SetWeaponWetPlain(false);
  s::SetCloudBuffet(true);
  s::SetPhysicalSky(true);
  s::SetCloudSize(1900.0f, 1500.0f, -1.0f);
  s::SetCloudKinds(-1.0f, -1.0f, -1.0f, -1.0f);
  s::SetCloudLayers(c.layers, -1.0f, -1.0f);
  s::SetOvercastLight(-1.0f);
  s::SetRainMap(c.rain_here, c.ground_wet);
  s::SetWindLocal(-1.0f);
  s::SetFogGlow(-1.0f);
  s::SetSnow(c.temperature, c.snow_cover);
  s::SetAirHaze(-1.0f);
  s::SetHaze(c.haze, c.haze_blur);
  s::SetSeaReflection(c.reflection);
  s::SetHorizonHaze(true);
  s::SetAurora(c.aurora);
  s::SetSkyDate(c.date, c.latitude, c.hour);
}

// What the song of a community's night does with the sky in this frame.
inline Disco disco_of(const Case& c, int index) {
  Disco d;
  const float t = 40.0f + float(index) / float(c.rate), beats = t / 0.43f, since = beats - std::floor(beats);
  const float pink[3] = {1.0f, 0.2f, 0.7f}, cyan[3] = {0.1f, 0.8f, 1.0f};
  if (c.neon) d.theme = 1, d.theme_amount = 1.0f;
  if (c.show) d.show = uint32_t(c.show), d.show_amount = 1.0f;
  if (!c.beats && !c.show) return d;
  d.amount = c.beats ? 1.0f : 0.0f;
  std::copy(pink, pink + 3, d.color), std::copy(cyan, cyan + 3, d.color2);
  d.pulse = 1.0f - since, d.bass = 0.6f, d.high = 0.4f, d.bolt = 0.9f * (1.0f - since);
  d.beat = d.song_beat = uint32_t(beats), d.bar = d.beat / 4, d.song_time = t;
  return d;
}

inline s::Sky::Inputs inputs(const Case& c, const Camera& camera, double seconds, uint32_t width, uint32_t height) {
  s::Sky::Inputs in;
  in.width = width, in.height = height;
  std::memcpy(in.to_ndc, camera.to_ndc, sizeof(in.to_ndc));
  std::memcpy(in.inverse, camera.inverse, sizeof(in.inverse));
  std::memcpy(in.inverse_t, camera.inverse_t, sizeof(in.inverse_t));
  std::memcpy(in.eye, camera.eye, sizeof(in.eye));
  std::memcpy(in.forward, camera.forward, sizeof(in.forward));
  in.hour = c.hour, in.sun_azimuth = c.date ? 0.0f : 135.0f, in.coverage = c.cover, in.exposure = 3.0f;
  in.seconds = seconds, in.evolve = seconds * 0.33;
  // The storm over the level, and the weather where the eye is (StormInputs and World in its renderer.cpp).
  const float reach = 1200.0f;
  const s::storm::Storm storm = s::storm::Of(c.weather, seconds, 0.0f, 0.0f, reach, c.storm_type);
  in.match_weather = c.weather;
  in.weather = c.weather > 0.0f ? s::storm::WeatherAt(storm, in.eye[0], in.eye[2]) : 0.0f;
  in.weather_outside = storm.outside;
  in.storm_a[0] = storm.cx, in.storm_a[1] = storm.cz, in.storm_a[2] = storm.eye, in.storm_a[3] = storm.radius;
  in.storm_b[0] = storm.gain, in.storm_b[1] = storm.spin, in.storm_b[2] = storm.on ? 1.0f + float(storm.type) : 0.0f;
  in.storm_b[3] = s::storm::Smooth(0.33f, 0.5f, c.weather) * (1.0f - s::storm::Smooth(0.85f, 0.97f, c.weather));
  in.map_area[0] = in.map_area[1] = 0.0f, in.map_area[2] = reach;
  in.fog = c.fog, in.ground_fog = c.ground_fog, in.ground_fog_height = 0.5f, in.ground_fog_sparse = 0.7f;
  in.wind = c.wind, in.cloud_height = c.cloud_height, in.dust = c.dust;
  if (c.wakes) {
    // Three planes went through the cloud the eye is in: one ahead of it a moment ago, one across its way half a minute
    // ago, one that climbed.
    constexpr float kPaths[3][8] = {{570.0f, 584.0f, 137.0f, 7.0f, 830.0f, 560.0f, -175.0f, 1.0f},
                                    {480.0f, 600.0f, -60.0f, 32.0f, 900.0f, 610.0f, 60.0f, 27.0f},
                                    {640.0f, 480.0f, 0.0f, 14.0f, 760.0f, 760.0f, -90.0f, 9.0f}};
    in.wake_count = int(std::size(kPaths));
    std::memcpy(in.wake, kPaths, sizeof(kPaths));
    // Or one that circles over the eye, as many pieces as there can be.
    for (int i = 0; c.circles && i < s::Sky::Inputs::kWakeSegments; ++i) {
      in.wake_count = s::Sky::Inputs::kWakeSegments;
      for (int end = 0; end < 2; ++end) {
        const float turn = 6.2831853f * float(i + end) / float(s::Sky::Inputs::kWakeSegments);
        float* o = in.wake[i] + 4 * end;
        o[0] = in.eye[0] + 500.0f * std::cos(turn), o[2] = in.eye[2] + 500.0f * std::sin(turn);
        o[1] = c.cloud_height + 90.0f + 40.0f * std::sin(3.0f * turn), o[3] = 1.7f * float(s::Sky::Inputs::kWakeSegments - i - end);
      }
    }
  }
  in.grass_white = c.grass_white;
  // The settings as the player has them by default.
  in.snow_off_vehicles = in.snow_deck_light = in.snow_edges_soft = in.snow_open_above = in.snow_tops_soft = true;
  in.impact_rings = true;
  in.snow_in_world = c.in_world, in.grass_speckle = c.speckle;
  return in;
}

inline void add_world(s::Sky::Inputs& in, Pictures& pictures, const Pictures::Frame& frame, const Pictures::Shadows& shadows) {
  const auto kView = g::TEXTURE_VIEW_SHADER_RESOURCE;
  in.world_depth = const_cast<g::ITexture*>(frame.world_depth.RawPtr())->GetDefaultView(kView);
  in.surface_mask = const_cast<g::ITexture*>(frame.mask.RawPtr())->GetDefaultView(kView);
  in.cover = const_cast<g::ITexture*>(shadows.texture.RawPtr())->GetDefaultView(kView);
  std::memcpy(in.cover_m, shadows.cascades, sizeof(in.cover_m));
  const Terrain& t = terrain();
  in.terrain = pictures.heights->GetDefaultView(kView);
  std::memcpy(in.terrain_scale, t.scale, sizeof(t.scale));
  std::memcpy(in.terrain_offset, t.offset, sizeof(t.offset));
  std::memcpy(in.terrain_uv, t.uv, sizeof(t.uv));
  in.terrain_size = float(kTerrainSize), in.terrain_decode = 0.0f;
  if (in.snow_in_world) in.road_map = pictures.roads->GetDefaultView(kView);
}

// The time of each pass on the GPU, a query a pass a frame.
struct Timers {
  explicit Timers(Host& host) {
    for (auto& q : queries) {
      g::QueryDesc d;
      d.Name = "pass time", d.Type = g::QUERY_TYPE_DURATION;
      host.device->CreateQuery(d, &q);
    }
  }
  g::RefCntAutoPtr<g::IQuery> queries[kPasses];
};

// The clock's start: any second, or for a strike the moment before one starts.
inline double start_of(const Case& c) {
  if (!c.strike) return c.aurora > 0.0f ? 7320.0 : 7200.0;  // (the aurora is down in the first seconds of an hour)
  const float reach = 1200.0f;
  const Camera camera = camera_of(c, 0);
  for (double t = 7200.0; t < 9000.0; t += 0.05) {
    const s::storm::Storm storm = s::storm::Of(c.weather, t, 0.0f, 0.0f, reach, c.storm_type);
    const float here = std::max(c.weather, s::storm::WeatherAt(storm, camera.eye[0], camera.eye[2]));
    WsParityStrike strikes[2];
    if (ws_parity_strikes(t, s::ParityThunderFor(here), strikes) && strikes[0].start > 7201.0 &&
        (!c.flashes || s::LightningKept(strikes[0].start))) {  // (fewer strikes with fewer flashes)
      return strikes[0].start - 3.0 / 60.0;
    }
  }
  return 7200.0;
}

inline RunResult run(Host& host, Pictures& large, const Case& c, const RunOptions& options) {
  RunResult out;
  const uint32_t w = options.width, h = options.height;
  Timers timers(host);
  host.flashes(c.flashes);
  host.water(c.water ? double(kSea) : -100000.0);
  auto sky = std::make_unique<s::Sky>();
  settings(c, *sky);
  const double start = 5000.0, begin = start_of(c);
  host.clock(start);
  if (!sky->Load(host.device)) return out;
  Blockers blockers;
  GroundField field;
  StormField storm_field;
  auto mass = std::make_unique<MassField>();
  auto falling = std::make_unique<Falling>();
  Rays rays;
  NightLights night;
  const bool has_night = c.lamps || c.effects;
  if ((c.blockers && !blockers.create(host)) || (c.field && !field.create(host)) || (c.fluid && !storm_field.create(host)) ||
      (c.mass && !mass->create(host)) || (c.falling && !falling->create(host)) || (c.rays && !rays.create(host)) ||
      (has_night && !night.create(host, w, h)))
    return out;
  std::unique_ptr<Pictures> small;
  if (c.small_until && !options.still) small = std::make_unique<Pictures>(host, w * 3 / 4, h * 3 / 4);
  const Pictures::Shadows& shadows = large.shadows(c);
  const int frames = c.changing ? kMinutesFrames : options.frames ? options.frames : c.frames;
  const double rate = c.rate;
  uint32_t rounds = 0;  // a new one began so often
  Case now = c;  // with what has changed so far
  double cpu_of_frame = 0.0;
  Room room;
  room.centre[0] = -28.0f, room.centre[1] = ground(-28.0f, -190.0f) + 3.0f, room.centre[2] = -190.0f;
  for (int i = 0; i < 3; ++i) room.to_local[i][i] = 1.0f, room.to_local[i][3] = -room.centre[i];
  room.half[0] = 6.8f, room.half[1] = 2.8f, room.half[2] = 4.8f;
  uint64_t frame_number = 0;
  int drawn_before = 0;  // what fell in the last frame
  auto one = [&](int index, double seconds, bool keep, bool timed, bool probe) {
    Pictures& pictures = small && index < c.small_until ? *small : large;
    const uint32_t width = pictures.width(), height = pictures.height();
    const Pictures::Frame& frame = pictures.of(c, options.still || c.still || c.changing ? 0 : index);
    if (options.on_frame) options.on_frame(false);
    s::Sky::Inputs in = inputs(now, frame.camera, seconds, width, height);
    in.world_snaps = rounds;
    in.fog_full = in.cloud_full = options.full;
    [&](auto& i) { if constexpr (requires { i.cloud_reach; }) i.cloud_reach = i.cloud_tiles = options.reach, i.fog_lean = options.lean, i.variants_wait = options.wait; }(in);
    in.checker_clouds = c.checker;
    in.color = pictures.color;
    in.depth_srv = const_cast<g::ITexture*>(frame.depth.RawPtr())->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE);
    s::SetSkyDisco(disco_of(c, index));
    if (c.rooms) {
      in.rooms = &room, in.room_count = 1, in.room_amount = 1.0f;
      // (As a frame of the game has it: its farthest part of the world stores its depth this way, from 25 m on.)
      in.room_depth[0] = 0.1f, in.room_depth[1] = 0.0f, in.room_depth[2] = 0.004f;
    }
    if (c.fluid) storm_field.give(in);
    if (c.mass) mass->give(in);
    in.particles_drawn = drawn_before;
    if (c.falling) in.ring_cells = falling->rings();
    const auto read = [](const g::RefCntAutoPtr<g::ITexture>& t) {
      return t ? const_cast<g::ITexture*>(t.RawPtr())->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    };
    sky->sea_mask = read(frame.sea), sky->sea_floor = read(frame.sea_floor), sky->sea_after = nullptr;
    bool ready = true;
    double cpu[kPasses] = {};
    auto pass = [&](Pass which, const std::function<bool(g::IDeviceContext&)>& draw) {
      if (!ready) return;
      host.frame([&](g::IDeviceContext& x) {
        x.BeginQuery(timers.queries[which]);
        const double before = host.real_ms();
        const bool drawn = draw(x);
        cpu[which] = host.real_ms() - before, cpu_of_frame += cpu[which];
        x.EndQuery(timers.queries[which]);
        if (which == kSky) ready = drawn;
      });
      g::QueryDataDuration data;
      if (timers.queries[which]->GetData(&data, sizeof(data)) && data.Frequency && timed)
        out.gpu_ms[which].push_back(double(data.Duration) * 1000.0 / double(data.Frequency)), out.cpu_ms[which].push_back(cpu[which]);
      if (keep && which < kPictures) host.read(which == kNight ? night.picture() : pictures.color.RawPtr(), out.after[which]);
    };
    host.frame([&](g::IDeviceContext& x) {
      g::CopyTextureAttribs copy(const_cast<g::ITexture*>(frame.color.RawPtr()), kMove, pictures.color, kMove);
      x.CopyTexture(copy);
    });
    pass(kSky, [&](g::IDeviceContext& x) { return sky->Apply(&x, in); });
    if (!ready || probe) return ready;
    if (c.reflection) {
      host.frame([&](g::IDeviceContext& x) { ready = pictures.after_sea(x); });
      if (!ready) return false;
      sky->sea_after = pictures.after();
    }
    ++frame_number;
    add_world(in, pictures, frame, shadows);
    pass(kOver, [&](g::IDeviceContext& x) { return sky->CloudsOver(&x, in); });
    if (c.blockers) pass(kBlockers, [&](g::IDeviceContext& x) { return blockers.step(x, *sky, in, frame_number, boxes_of(c, frame.camera, index)), true; });
    if (c.field) {
      pass(kGround, [&](g::IDeviceContext& x) { return field.step(x, *sky, in, room, index), true; });
      field.give(in);
    }
    pass(kFog, [&](g::IDeviceContext& x) { return sky->Fog(&x, in); });
    if (c.falling) {
      const float dt = 1.0f / float(c.rate);
      pass(kFalling, [&](g::IDeviceContext& x) { return falling->draw(x, host, *sky, in, frame.camera, dt, c.strike && c.lightning && c.flashes < 2); });
      drawn_before = 3;
    }
    s::Sky::GlassInputs glass;
    glass.mask = read(frame.glass), glass.cockpit = c.cockpit;
    if (c.panes || c.cockpit) glass.world_depth = in.world_depth, glass.view_depth = in.depth_srv;
    pass(kLens, [&](g::IDeviceContext& x) { return sky->Lens(&x, pictures.color, width, height, true, &glass); });
    if (c.rays) pass(kRays, [&](g::IDeviceContext& x) { return rays.draw(x, *sky, in, frame.camera); });
    if (has_night) {
      host.frame([&](g::IDeviceContext& x) { night.begin(x, const_cast<g::ITexture*>(frame.finished.RawPtr())); });
      pass(kNight, [&](g::IDeviceContext& x) { return night.draw(x, host, in, frame.camera, c.lamps, c.effects), true; });
    }
    if (c.fluid) {
      const s::storm::Storm storm = s::storm::Of(now.weather, seconds, 0.0f, 0.0f, 1200.0f, now.storm_type);
      pass(kStorm, [&](g::IDeviceContext& x) { return storm_field.step(x, *sky, storm, now.weather), true; });
    }
    if (c.mass) pass(kMass, [&](g::IDeviceContext& x) { return mass->step(x, *sky, in), true; });
    return ready;
  };
  // The noise is made by a thread: the first picture waits for it, with the clock held.
  const double give_up = host.real_ms() + 120000.0;
  while (!one(0, begin, false, false, true)) {
    if (host.real_ms() > give_up) return out;
  }
  for (const double until = host.real_ms() + options.settle * 1000.0; host.real_ms() < until;) one(0, begin, false, false, false);
  Watch watch;
  for (int i = 0; i < frames; ++i) {
    const double t = double(i + 1) / rate;
    host.clock(start + t);
    if (c.changing) {
      ease(now, kKinds[size_t(i / kKindFrames) % std::size(kKinds)], 1.0f / 20.0f);
      s::SetSnow(now.temperature, now.snow_cover);
    }
    if (c.round_at && i == c.round_at) {
      now.hour = 9.0, now.cover = 0.3f, now.weather = 0.0f, now.fog = 0.05f, now.wind = 0.3f, now.temperature = 15.0f;
      s::SetSnow(now.temperature, now.snow_cover), ++rounds;
    }
    cpu_of_frame = 0.0;
    host.wait = !c.changing || i + 1 == frames;
    one(i, begin + t, i + 1 == frames, i + options.timed >= frames, false);
    if (options.on_frame && i + options.timed >= frames) options.on_frame(true);
    host.wait = true;
    Pictures& drawn = small && i < c.small_until ? *small : large;
    if (!options.still && i && std::count(std::begin(c.looks), std::end(c.looks), i)) {
      out.fields.push_back({"at_" + std::to_string(i), {}});
      host.read(drawn.color, out.fields.back().second);
    }
    if (c.frames > 100 && !c.still) drawn.forget(c, i);  // (a long way's pictures would fill the card)
    if (c.changing) {
      host.frame([](g::IDeviceContext&) {});  // one wait for all its passes
      watch.frame(host, large.color, i, cpu_of_frame, out);
    }
  }
  if (c.changing) watch.end(out);
  auto keep_field = [&](const char* name, g::ITextureView* view) {
    if (!view) return;
    out.fields.push_back({name, {}});
    host.read(view->GetTexture(), out.fields.back().second);
  };
  if (c.field) keep_field("ground_motion", field.view()), keep_field("ground_amount", field.amount());
  if (c.fluid) keep_field("storm_flow", storm_field.flow()), keep_field("storm_convection", storm_field.convection());
  if (c.mass) keep_field("cloud_mass", mass->view());
  const auto keep_texture = [&](const char* name, g::ITexture* t) {
    out.fields.push_back({name, {}});
    host.read(t, out.fields.back().second);
  };
  [&](const auto& s) { if constexpr (requires { s.cloud_reach(); }) out.reach_maps = s.cloud_reach().asked() ? s.cloud_reach().made() : 0; }(*sky);
  if (c.models && !WetCopies().draw(host, *sky, keep_texture)) return out;
  if (c.grass && !white_grass(host, keep_texture)) return out;
  host.frame([](g::IDeviceContext&) {});
  sky.reset(), mass.reset(), falling.reset();
  out.ok = true;
  return out;
}

// The pictures on disk, for the other program: the size, then four floats a texel.
inline std::string file_name(const Case& c, const std::string& what) { return std::string(c.name) + "_" + what + ".f32"; }
inline void write_fields(const std::string& folder, const Case& c, const RunResult& r) {
  auto write = [&](const std::string& what, const Field& field) {
    if (field.texels.empty()) return;
    if (std::FILE* f = std::fopen((folder + "/" + file_name(c, what)).c_str(), "wb")) {
      const uint32_t size[2] = {field.width, field.height};
      std::fwrite(size, 4, 2, f);
      std::fwrite(field.texels.data(), 4, field.texels.size(), f);
      std::fclose(f);
    }
  };
  for (int p = 0; p < kPictures; ++p) write(kPassNames[p], r.after[p]);
  for (const auto& [name, field] : r.fields) write(name, field);
}

}  // namespace weather_test
