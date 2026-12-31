// What the fog's pass takes from the settings alone, as NativeXRenderer 0.4.8.14's renderer.cpp gives it (MIT, Copyright (c)
// 2026 Gustavo Garcia: ../LICENSE-NativeXRenderer). The frame's glue (sky_passes.cpp) adds what the frame knows. The list
// of the pipelines made ahead (../pipelines.cpp) needs the same: the pass's flags stand in its variants.
#pragma once

#include <algorithm>
#include <cstdlib>

#include "ops_lean.h"
#include "../../api/feature_switch.h"
#include "../../sky/sky.h"
#include "weather_settings.h"

namespace bf::render::weather {

// BF_FEATURES_HALF_SNOW: 0 the whole snow for everybody, 1 the half, else what the settings say.
inline bool half_snow(const WeatherSettings& s) {
  static const bool may = features::feature_on("BF_FEATURES_HALF_SNOW");
  static const char* const asked = std::getenv("BF_FEATURES_HALF_SNOW");
  static const bool all = asked && *asked == '1';
  return may && (all || s.half_snow);
}

// The haze in half of the pixels, the rain's streaks and the sea in all of them (docs/r2d/reborn-ops-speed.md).
// Off unless BF_FEATURES_HALF_HAZE=1: TekRantGaming has not seen its pictures yet. =turns, for a measurement: by
// feature_turn().
inline bool half_haze() {
  static const char* const asked = std::getenv("BF_FEATURES_HALF_HAZE");
  static const bool on = asked && *asked == '1', turns = asked && *asked == 't';
  return turns ? features::feature_turn().load(std::memory_order_relaxed) : on;
}

inline void fog_settings(const WeatherSettings& s, Sky::Inputs& in) {
  in.haze_half = half_haze();
  in.snow_half = half_snow(s);
  static const bool mirror_fog = features::feature_on("BF_FEATURES_SEA_MIRROR_FOG");  // (0: the original's way)
  in.sea_mirror_fog = mirror_fog;
  static const bool calm = features::feature_on("BF_FEATURES_SEA_CALM");  // (0: the original's sea)
  in.sea_calm = calm;
  static const bool far_sea = features::feature_on("BF_FEATURES_SEA_FAR");  // (0: it ends where the game's does)
  in.sea_far = far_sea;
  in.checker_clouds = s.cloud_checkerboard;
  in.wet_gloss = s.wet_gloss;
  in.wall_runoff = s.wall_runoff, in.snow_buildup = s.snow_buildup, in.rain_rings = s.rain_rings;
  in.smooth_ground = s.smooth_ground, in.soft_cover = s.soft_cover;
  in.impact_rings = s.splash_dense && s.particle_rain && s.particle_splashes;
  in.wall_beads = s.window_rain, in.opening_runoff = s.opening_runoff, in.runoff_keep_out = s.runoff_keep_out;
  in.kit_only = s.kit_only, in.puddle_ground_only = s.puddle_ground_only;
  in.darken_only_cloth = s.wet_darken_only_cloth;
  in.snow_kit_textures = s.snow_kit_textures, in.snow_shelter = s.snow_shelter;
  in.snow_shelter_soft = s.snow_shelter_soft, in.snow_brighter = s.snow_brighter, in.snow_even = s.snow_even;
  in.snow_off_vehicles = s.snow_off_vehicles, in.snow_deck_light = s.snow_deck_light;
  in.snow_edges_soft = s.snow_edges_soft, in.snow_open_above = s.snow_open_above;
  in.snow_tops_soft = s.snow_tops_soft, in.snow_march = s.snow_march, in.wind_fog = s.wind_fog;
  in.dust = float(std::max(s.dust, 0.0));
  in.grass_neutral = s.snow_grass_neutral, in.grass_match = s.snow_grass_match, in.foliage_dust = s.snow_foliage;
  in.snow_roads = s.snow_roads, in.roads_smooth = s.snow_roads_smooth, in.grass_blades = s.snow_grass_blades;
  in.ground_haze = s.snow_ground_haze, in.ground_haze_white = s.snow_ground_haze_white;
  in.snow_one_look = s.snow_one_look && s.snow_measured && s.snow_look_measured;
  in.grass_lift = s.snow_grass_lift;
  in.snow_in_world = s.snow_in_world;
  in.grass_speckle = s.snow_grass_speckle && s.snow_foliage;
}

}  // namespace bf::render::weather
