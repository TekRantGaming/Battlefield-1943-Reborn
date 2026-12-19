// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// The weather's named presets by category, storm and intensity, and their part of the wire (weather_presets.h). Kept in
// step by hand with the server's copy (BF1943 Reborn's server/gmhost.py WEATHER_LINES and WEATHER_VALUES; its
// tools/test_weather_presets.py compares them).
#include "weather_presets.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace weathersphere {

namespace {
constexpr LineInfo kLines[kLineCount] = {
    {"clear", "Fair", kCategoryClear, 0},      {"rain", "Soft", kCategoryRain, 0},
    {"thunderstorm", "Thunderstorm", kCategoryRain, 0}, {"hurricane", "Hurricane", kCategoryRain, 1},
    {"snow", "Soft", kCategorySnow, 0},             {"blizzard", "Blizzard", kCategorySnow, 0},
    {"dust", "Soft", kCategoryDust, 0},             {"sandstorm", "Sandstorm", kCategoryDust, 0},
};

// The original game's measured weather (AtmosphereKit's weather pack: its 13 preset assets, each setting seven 0-10
// knobs; the AtmosphereKit intensity-curves.md, 13 Dec 2026). The values are mapped as weather_presets.h says:
// cover = clouds / 10, weather from the precipitation / 10, wind = (W / 10)^1.5 (the wind force 20 (W/10)^1.5 m/s over a
// 20 m/s gale), fog = the fog knob / 10 (the reference data: the original's fog knob maps to no one density, so it goes in as it is
// and our own fog curve stays), dust = the dust knob / 10.
//   Fair (the category's weather with no storm): the original's Rain, Snow and Sand/Dust presets; Clear sky its Clear
//     Skies.
//   Storm - Full: the original's Thunderstorm, Blizzard and Sand/Dust Storm. The original has only full storms, and no
//     hurricane: the hurricane is the thunderstorm's values with the existing hurricane (storm type 1).
//   Storm - Light, Medium, Heavy: a straight line in the knobs from Fair to Full, at 1/4, 2/4 and 3/4 (the way of
//     deriving them: not in the original).
//   Temperature: the original takes it from the map, not the weather: -1.1 C on its snow map (rain and snow alike; all
//     that falls is snow under -1, D302), 39 C calm to 49 C in the storm on its sand map. The rain's lines keep 15 C,
//     the renderer's default.
// Rows: Fair, then Storm - Light, Medium, Heavy, Full. A plain line has its Fair only.
constexpr PresetValues kValues[kLineCount][5] = {
    //  cover   weather wind    fog     temp    dust
    {{0.000f, 0.000f, 0.089f, 0.000f, 15.0f, 0.000f}},  // clear (Clear Skies)
    // D523: a category's Soft, its weather with no storm (the user, 14 Dec 2026: "such as rain, is the state where
    // it's wet and dripping, but no raining. For snow, this would be snow covering the ground, but vary rare amount of
    // snow particles falling down"). The ground's wetness and snow are held by the game (world_sync ApplyClimate).
    // The reference data has no Soft presets (the weather-spec-package.md, "UPDATE 2026-12-14: Soft states"):
    // what is measured is held on the ground by each player's game; the sky here is chosen.
    // Rain: clouds 75%, wind 16% (the reference data's Overcast clouds and wind) and fog 30% [chosen: its Overcast and
    // Foggy fogs are fog weathers]; no rain falling (weather 0.5, under the rain ramp's 0.55) [chosen].
    {{0.750f, 0.500f, 0.164f, 0.300f, 15.0f, 0.000f}},  // rain (Soft)
    {{0.750f, 0.500f, 0.164f, 0.300f, 15.0f, 0.000f},   // thunderstorm (Soft: the rain's, D522's calm)
     {0.850f, 0.827f, 0.327f, 0.775f, 15.0f, 0.000f},
     {0.900f, 0.852f, 0.524f, 0.850f, 15.0f, 0.000f},
     {0.950f, 0.883f, 0.749f, 0.925f, 15.0f, 0.000f},
     {1.000f, 0.950f, 1.000f, 1.000f, 15.0f, 0.000f}},  // (Thunderstorm)
    {{0.750f, 0.500f, 0.164f, 0.300f, 15.0f, 0.000f},   // hurricane: the thunderstorm's, storm type 1
     {0.850f, 0.827f, 0.327f, 0.775f, 15.0f, 0.000f},
     {0.900f, 0.852f, 0.524f, 0.850f, 15.0f, 0.000f},
     {0.950f, 0.883f, 0.749f, 0.925f, 15.0f, 0.000f},
     {1.000f, 0.950f, 1.000f, 1.000f, 15.0f, 0.000f}},
    // Snow: the reference data's Light Snow clouds, wind and fog (7, 2, 5); a very rare few flakes (weather 0.583, a
    // precipitation of 0.02) [chosen: the reference data's flake rate is unmeasured at low snowfall].
    {{0.700f, 0.583f, 0.089f, 0.500f, -1.1f, 0.000f}},  // snow (Soft)
    // D547 (the user: "I thought light storm was barely any snowflakes falling"): the blizzard's Light to Heavy on the
    // straight line in the knobs from its Soft (above), not from the Snow preset (which already falls at 0.65 of
    // the full snowfall, so Light snowed at 0.74). Light now falls at 0.26, Medium 0.51, Heavy 0.76.
    {{0.700f, 0.583f, 0.089f, 0.500f, -1.1f, 0.000f},   // blizzard (Soft: the snow's)
     {0.775f, 0.685f, 0.253f, 0.625f, -1.1f, 0.000f},
     {0.850f, 0.753f, 0.464f, 0.750f, -1.1f, 0.000f},
     {0.925f, 0.821f, 0.715f, 0.875f, -1.1f, 0.000f},
     {1.000f, 0.950f, 1.000f, 1.000f, -1.1f, 0.000f}},  // (Blizzard)
    // Dust (the user: "You're correct on Dust"): the reference data's Sand/Dust clouds, wind and fog (7, 1, 1); the
    // dust knob at 3, where its airborne dust is none (airborne = clamp((dust - 3) / 7)): settled dust.
    {{0.700f, 0.000f, 0.032f, 0.100f, 39.0f, 0.300f}},  // dust (Soft)
    {{0.700f, 0.000f, 0.032f, 0.100f, 39.0f, 0.300f},   // sandstorm (Soft: the dust's)
     {0.737f, 0.000f, 0.164f, 0.325f, 41.5f, 0.962f},
     {0.775f, 0.000f, 0.354f, 0.550f, 44.0f, 0.975f},
     {0.812f, 0.000f, 0.586f, 0.775f, 46.5f, 0.988f},
     {0.850f, 0.000f, 0.854f, 1.000f, 49.0f, 1.000f}},  // (Sand/Dust Storm)
};

bool IsStorm(int line) {
  return line == kLineThunderstorm || line == kLineHurricane || line == kLineBlizzard || line == kLineSandstorm;
}

void PutBE32(std::string& b, float v) {
  uint32_t u;
  std::memcpy(&u, &v, 4);
  const char p[4] = {char(u >> 24), char((u >> 16) & 0xFF), char((u >> 8) & 0xFF), char(u & 0xFF)};
  b.append(p, 4);
}
float GetBE32(const uint8_t* p) {
  const uint32_t u = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
  float v;
  std::memcpy(&v, &u, 4);
  return std::isfinite(v) ? v : 0.0f;
}
}  // namespace

const LineInfo& LineTable(int line) { return kLines[line >= 0 && line < kLineCount ? line : 0]; }

bool IsStormLine(int line) { return IsStorm(line); }

const char* LevelId(int level) {
  switch (level) {
    case kLevelFair: return "fair";
    case kLevelLight: return "light";
    case kLevelMedium: return "medium";
    case kLevelHeavy: return "heavy";
    case kLevelFull: return "full";
    default: return "custom";
  }
}

const char* LevelName(int level) {
  switch (level) {
    case kLevelFair: return "Soft";  // D523 (was "Fair")
    case kLevelLight: return "Storm - Light";
    case kLevelMedium: return "Storm - Medium";
    case kLevelHeavy: return "Storm - Heavy";
    case kLevelFull: return "Storm - Full";
    default: return "Custom";
  }
}

int DefaultLevel(int line) { return IsStorm(line) ? int(kLevelFull) : int(kLevelFair); }

const PresetValues& Values(int line, int level) {
  const int l = line >= 0 && line < kLineCount ? line : 0;
  int v = level >= kLevelFair && level < kLevelCount ? level : DefaultLevel(l);
  if (!IsStorm(l)) v = kLevelFair;
  return kValues[l][v];
}

int CategoryLines(int category, int out[3]) {
  int n = 0;
  for (int i = 0; i < kLineCount && n < 3; ++i)
    if (kLines[i].category == category) out[n++] = i;
  return n;
}

int CategoryOf(int line) { return line >= 0 && line < kLineCount ? kLines[line].category : kCategoryClear; }

std::string PresetId(int line, int level) {
  if (line < 0 || line >= kLineCount) return "custom";
  if (level != kLevelCustom && !IsStorm(line)) return kLines[line].id;  // (a storm's bare id is its Full)
  return std::string(kLines[line].id) + "_" + LevelId(level);
}

bool PresetFromId(const std::string& id, int& line, int& level) {
  // 13 Dec's first table (one list of presets per category), read as the nearest of this one.
  static const struct {
    const char* id;
    int line, level;
  } kOld[] = {{"rain_light", kLineRain, kLevelFair},         {"rain_moderate", kLineRain, kLevelFair},
              {"rain_heavy", kLineRain, kLevelFair},         {"thunderstorm", kLineThunderstorm, kLevelFull},
              {"hurricane", kLineHurricane, kLevelFull},     {"snow_light", kLineSnow, kLevelFair},
              {"snow_moderate", kLineSnow, kLevelFair},      {"blizzard", kLineBlizzard, kLevelFull},
              {"dust_light", kLineDust, kLevelFair},         {"sandstorm", kLineSandstorm, kLevelFull}};
  for (const auto& o : kOld)
    if (id == o.id) return line = o.line, level = o.level, true;
  for (int i = 0; i < kLineCount; ++i) {
    const std::string name = kLines[i].id;
    if (id == name) return line = i, level = DefaultLevel(i), true;
    if (id.size() > name.size() + 1 && id.compare(0, name.size(), name) == 0 && id[name.size()] == '_') {
      std::string lv = id.substr(name.size() + 1);
      if (lv == "soft") lv = "fair";  // D523: Soft is the plain weather's level
      for (int v : {int(kLevelFair), int(kLevelLight), int(kLevelMedium), int(kLevelHeavy), int(kLevelFull),
                    int(kLevelCustom)})
        if (lv == LevelId(v) && (IsStorm(i) || v == kLevelFair || v == kLevelCustom))
          return line = i, level = v, true;
    }
  }
  return false;
}

void ApplyPreset(int line, int level, WeatherSettings& s, Climate& c) {
  if (line < 0 || line >= kLineCount) return;
  if (level == kLevelCustom || level < 0 || level >= kLevelCount) level = DefaultLevel(line);
  if (!IsStorm(line)) level = kLevelFair;
  const PresetValues& p = kValues[line][level];
  s.cloud_cover = p.cloud_cover, s.weather = p.weather, s.wind = p.wind, s.fog = p.fog;
  s.storm_type = kLines[line].storm_type;
  c.line = line, c.level = level, c.temperature = p.temperature, c.dust = p.dust;
}

void PresetFromOld(float weather, int storm_type, int& line, int& level) {
  if (!(weather >= 0.55f)) {  // no rain falls under 0.55 (the rain ramp's start)
    line = kLineClear, level = kLevelFair;
    return;
  }
  // The nearest by weather of the reference data's Rain (0.805) and its storm's steps (the hurricane's with its type).
  // D523: the rain's Soft rains no more, so an old rain nearest the Rain is its storm's Light (rain still falls).
  const int storm = storm_type == 1 ? kLineHurricane : kLineThunderstorm;
  line = storm, level = kLevelLight;
  float best = std::fabs(weather - 0.805f);
  for (int v = kLevelLight; v <= kLevelFull; ++v) {
    const float d = std::fabs(weather - kValues[storm][v].weather);
    if (d < best) best = d, line = storm, level = v;
  }
  if (weather > kValues[storm][kLevelFull].weather) line = storm, level = kLevelFull;
}

void EncodeClimate(std::string& out, const Climate& c) {
  out += char(c.line >= 0 && c.line < kLineCount ? c.line : kLineCustom);
  out += char(c.level >= 0 && c.level < kLevelCount ? c.level : kLevelCustom);
  PutBE32(out, c.temperature);
  PutBE32(out, c.dust);
  out += char(std::clamp(c.aurora, 0, kAuroraLevels - 1));
  const int date = std::clamp(c.date, 0, 365);
  out += char(date >> 8), out += char(date & 0xFF);
}

float AuroraStrength(int level) {
  static constexpr float kStrength[kAuroraLevels] = {0.0f, 0.2f, 0.45f, 0.7f, 1.0f};
  return kStrength[std::clamp(level, 0, kAuroraLevels - 1)];
}

bool DecodeClimate(const uint8_t* buf, size_t n, size_t at, Climate& c) {
  if (!buf || at > n || n - at < kClimateBytes) return false;
  const int line = buf[at], level = buf[at + 1];
  c.line = line < kLineCount ? line : int(kLineCustom);
  c.level = level < kLevelCount ? level : int(kLevelCustom);
  c.temperature = std::clamp(GetBE32(buf + at + 2), -60.0f, 60.0f);
  c.dust = std::clamp(GetBE32(buf + at + 6), 0.0f, 1.0f);
  if (n - at > kClimateBytes) c.aurora = std::min(int(buf[at + kClimateBytes]), kAuroraLevels - 1);
  if (n - at >= kClimateBytes + 3) c.date = std::min(int(buf[at + kClimateBytes + 1]) << 8 | int(buf[at + kClimateBytes + 2]), 365);
  return true;
}

}  // namespace weathersphere
