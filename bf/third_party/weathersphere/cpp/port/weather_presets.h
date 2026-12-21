// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// The weather's named presets, chosen by category, storm and intensity. The user, 13 Dec 2026: "separate our weather
// into categories ... Rain, Snow, Dust; and then their own storm selection, such as Thunderstorm or Hurricane for Rain,
// Blizzard for Snow, and Sandstorm for Dust". Then: "have 'Intensity' be 'Storm Type', and have Intensity as it's own
// presets below Storm Type, representing settings for Light, Medium, and Heavy. This automatically adjusts the slider
// settings below to their measured presets, and still allows users to customize them by change any one of them (which
// automatically sets the Intensity setting to 'Custom')".
//
// So there are three choices:
//   category   Fair, Rain, Snow, Dust;
//   line       the category's storm: None (plain rain, snow or dust), then its storms (Rain: Thunderstorm, Hurricane;
//              Snow: Blizzard; Dust: Sandstorm);
//   level      a storm's Storm - Light, Medium, Heavy or Full; a category's plain weather (no storm) is Fair (the user:
//              "just Storm - Light, Storm - Medium, Storm - Heavy, Storm - Full, since Fair is the default weather
//              without a storm type"); Custom once any of the quantities is moved on its own.
// The weather model (3 Dec 2026) holds: state quantities, named presets that set them, effects derived from them with
// overrides. A preset only sets the state.
//
// The quantities come from the original game's measured weather (AtmosphereKit's weather pack, as the AtmosphereKit notes
// read it on 13 Dec 2026; weather_presets.cpp says where each row comes from), mapped onto this state as:
//   cover        the clouds knob / 10;
//   weather      the share of full rain or snow falling (the renderer's rain ramp: none at 0.55, all at 0.95), set to
//                the precipitation knob / 10: weather = 0.55 + 0.4 * x, with smoothstep(x) = precipitation;
//   wind         the wind force 20 (W/10)^1.5 m/s over a 20 m/s gale (Beaufort 8): (W/10)^1.5;
//   fog          the fog knob / 10 (the original's knob maps to no one density; our own fog curve stays);
//   temperature  degrees C, the original's maps': -1.1 for its snow (all that falls is snow under -1, D302), 39 to
//                49 for its sand; the rain keeps 15;
//   dust         the dust knob / 10: a quantity of its own, kept and sent, drawn by nothing yet.
// Hurricane is the existing hurricane (storm type 1: the eye, the eyewall, the spiral bands, D208/D224). The user chose
// that over a new look on 13 Dec 2026.
//
// The wire is a part of its own, after everything else in both messages, so a peer from before reads none of it and a
// game from before is sent bytes it never reads. It holds the line (a byte; kLineCustom none), the level (a byte;
// kLevelCustom), then the temperature and the dust (floats, big endian). EncodeClimate appends it; DecodeClimate reads
// it where it stands.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "weather_state_codec.h"

namespace weathersphere {

// The categories, in the menus' order.
enum Category : int { kCategoryClear = 0, kCategoryRain = 1, kCategorySnow = 2, kCategoryDust = 3, kCategoryCount = 4 };

// The lines: a category's plain weather and its storms, in the menus' order. On the wire and in saved settings (by
// their ids): never renumber, only add.
enum Line : int {
  kLineClear = 0,
  kLineRain = 1,
  kLineThunderstorm = 2,
  kLineHurricane = 3,
  kLineSnow = 4,
  kLineBlizzard = 5,
  kLineDust = 6,
  kLineSandstorm = 7,
  kLineCount = 8,
  kLineCustom = 255,  // none named: the quantities as set one by one (a host or a game from before)
};

enum Level : int {
  kLevelFair = 0,  // the plain weather: a line with no storm (and a storm line's starting point)
  kLevelLight = 1,
  kLevelMedium = 2,
  kLevelHeavy = 3,
  kLevelFull = 4,  // the original's full storm
  kLevelCount = 5,
  kLevelCustom = 255,
};

// The quantities beyond WeatherSettings that a preset sets, and the match's world carries.
struct Climate {
  int line = kLineCustom;
  int level = kLevelCustom;   // kLevelCustom: the line's quantities moved on their own
  float temperature = 15.0f;  // degrees C; 15, the renderer's default, changes nothing
  float dust = 0.0f;          // 0 none to 1 a sandstorm
  int aurora = 0;             // the aurora in the night sky: 0 off, 1 calm, 2 moderate, 3 strong, 4 extreme. No preset sets it
  int date = 0;               // a day of 1943, 1 to 365, for the sun's path, the moon and the stars; 0 none
};
constexpr int kAuroraLevels = 5;
// An aurora level's strength for the sky, 0 none to 1 (chosen).
float AuroraStrength(int level);

struct LineInfo {
  const char* id;     // stable text name: settings files and server configs ("thunderstorm")
  const char* name;   // English, for menus; "Soft" (D523) for a category's plain weather (their translation tables hold the rest)
  int category;
  int storm_type;     // 0 a thunderstorm's cell, 1 a hurricane
};

struct PresetValues {
  float cloud_cover, weather, wind, fog, temperature, dust;
};

const LineInfo& LineTable(int line);  // kLineClear for an unknown one
bool IsStormLine(int line);           // thunderstorm, hurricane, blizzard, sandstorm
int DefaultLevel(int line);           // Full for a storm, Fair for the rest
const char* LevelId(int level);       // "fair" (Soft), "light", "medium", "heavy", "full", "custom"
const char* LevelName(int level);     // "Soft" (D523), "Storm - Light", ... "Storm - Full", "Custom"
// A line's values at a level (its DefaultLevel for kLevelCustom; Fair for a line with no storm).
const PresetValues& Values(int line, int level);
// A category's lines, None first; returns how many (at most 3) and fills `out`.
int CategoryLines(int category, int out[3]);
// The category a line belongs to (kCategoryClear for kLineCustom or an unknown one).
int CategoryOf(int line);

// A preset's text name: the line's id at Fair ("clear", "rain"), else "<line>_<level>" ("thunderstorm_heavy",
// "rain_custom"); "custom" with no line.
std::string PresetId(int line, int level);
// The other way; a storm's bare id is its Full. Also takes the names of 13 Dec's first table (rain_light,
// rain_moderate, rain_heavy, snow_light, snow_moderate, dust_light: their line's Fair). False (and the two
// untouched) for an unknown name.
bool PresetFromId(const std::string& id, int& line, int& level);

// Sets the line's quantities at the level on `s` and `c`. The clock, cloud rate and height, the ground fog and the
// dynamic storm are left as they are: they are not the weather's kind.
void ApplyPreset(int line, int level, WeatherSettings& s, Climate& c);

// An old setting's preset, from before categories (the weather 0 to 1 and the storm's type): clear under the rain's
// start, then the nearest by weather of the rain's Fair and the thunderstorm's steps (the hurricane's with its type).
void PresetFromOld(float weather, int storm_type, int& line, int& level);

// The climate part (10 bytes), then the aurora's level (a byte) and the date (two bytes, the high one first). A peer from
// before 16 Dec 2026 sends and reads neither: DecodeClimate then leaves them as they were.
constexpr size_t kClimateBytes = 10;
void EncodeClimate(std::string& out, const Climate& c);
// Reads it at `at` in `buf` (n bytes). Returns false, leaving `c` untouched, when there are not enough bytes.
bool DecodeClimate(const uint8_t* buf, size_t n, size_t at, Climate& c);

}  // namespace weathersphere
