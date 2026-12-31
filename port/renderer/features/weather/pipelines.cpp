// See pipelines.h.
#include "pipelines.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <utility>

#include "common.h"
#include "game/fog_settings.h"

namespace bf::render::weather {

using namespace effect;

namespace {

constexpr const char* kRecipes[] = {
#include "pipeline_recipes.inc"
};

// The programs of a level's first pictures by the beginning of their names, and the effect that a program belongs to when
// it can be off. The sky, the haze, the drops on the lens and the wet surfaces are switched on by the server that has
// them, whatever the player's own settings are.
// First what every sky draws with, the longest to make before the others, then what some hours and weathers need. The
// haze with the lying snow in it is the last: no picture waits for it.
struct First {
  const char* program;
  uint32_t effect = 0;
};
constexpr First kFirst[] = {
    {"sky_fog_lean_ps"},       {"sky_sea_ps"},           {"sky_clouds_ps"},             {"sky_ps"},
    {"cloud_reach_"},          {"cloud_tiles_cs"},       {"sky_froxel_lean_cs"},        {"sky_clouds_resolve_ps"},
    {"sky_cloud_light_cs"},    {"sky_rain_map_cs"},      {"sky_wind_map_cs"},           {"terrain_plain_cs"},
    {"sky_clouds_over_ps"},    {"sky_shadow_blur_ps"},
    {"sky_glow_ps"},           {"depth_copy_ps"},        {"sun_rays_", kSunRays},       {"night_", kNight},
    {"particles_", kFalling},  {"sky_lens_ps"},          {"fluid_", kStorm},            {"terrain_probe_cs"},
    {"sky_snow_shelter_cs"},   {"sky_blockers_kept_ps"}, {"snow_grass_ps"},             {"ground_fog_"},
    {"sky_wet_"},              {"cloud_mass_", kCloudMass}, {"sky_fog_ps", kLyingSnow},
};

// The words of a recipe (gfx/gfx_ahead.cpp, walk): a compute program is its second one, a pixel program its third.
std::string program_of(const char* recipe) {
  const char* at = std::strchr(recipe, ' ');
  if (at && *recipe == '0') at = std::strchr(at + 1, ' ');
  if (!at) return {};
  const char* const end = std::strchr(++at, ' ');
  return end ? std::string(at, end) : std::string(at);
}
// The haze that waits for a variant (Sky::Fog): the leaner program with all of its parts but the lying snow. The whole one,
// which holds the snow too, takes the driver twice as long: a first picture does not wait for it, so it comes after them.
bool first_haze(const char* recipe) {
  return std::strstr(recipe, " sky_fog_lean_ps ") && std::strstr(recipe, " 1 SC_FV_SNOW_LYING 0 ");
}
// With values of its own for the program's constants.
bool variant(const char* recipe) { return std::strstr(recipe, " SC_") && !first_haze(recipe); }
// Its place among the first ones, or their count.
size_t place_of(const std::string& program) {
  for (size_t i = 0; i < std::size(kFirst); ++i)
    if (!program.rfind(kFirst[i].program, 0)) return i;
  return std::size(kFirst);
}

// The fog's variants hold the pass's flags (D2212), and those of a player without the sea's reflection have no sea in them.
// The list has them as the tests' settings made them: what the frame turned on stays (the particles drawn, the mask, the
// Christmas event), the rest is what this player's settings say.
std::string with_settings(std::string recipe, const WeatherSettings& settings) {
  constexpr char kFlags[] = " SC_FOG_FLAGS ", kPart[] = " SC_FV_", kNoSea[] = " SC_FV_SEA ";
  const size_t at = recipe.find(kFlags);
  if (at == std::string::npos) return recipe;
  const size_t from = at + sizeof(kFlags) - 1;
  const uint32_t listed = uint32_t(std::strtoul(recipe.c_str() + from, nullptr, 10));
  Sky::Inputs in;
  fog_settings(settings, in);
  in.curtains_off = listed & 16, in.particles_drawn = int(listed >> 11 & 3);
  const uint32_t flags = Sky::FogFlags(in, listed >> 20 & 15, settings.horizon_haze);
  recipe.replace(from, recipe.find(' ', from) - from, std::to_string(flags));
  if (in.snow_half && recipe.find(" sky_fog_snow_") != std::string::npos) {
    // The lying snow in half of the pixels: both programs of the split have one constant more, the last before the flags.
    recipe.insert(at, " SC_FV_WHOLE_SNOW 0");
    const size_t parts = recipe.find(kPart), count = recipe.rfind(' ', parts - 1) + 1;
    recipe.replace(count, parts - count, std::to_string(std::atoi(recipe.c_str() + count) + 1));
  }
  if (effects_on(settings) & kSea || recipe.find(kNoSea) != std::string::npos) return recipe;
  // One part more is left out: its place is behind the wet look's (sky.cpp, kFvParts), and their count stands before them.
  size_t next = at;
  for (const char* after : {" SC_FV_BOLT ", " SC_FV_WIND_FOG ", " SC_FV_DEBUG "}) next = std::min(next, recipe.find(after));
  recipe.insert(next, std::string(kNoSea) + "0");
  const size_t parts = recipe.find(kPart), count = recipe.rfind(' ', parts - 1) + 1;
  return recipe.replace(count, parts - count, std::to_string(std::atoi(recipe.c_str() + count) + 1));
}

// The haze's programs as they are beside the scene: nothing blended, and one constant more, behind the parts'.
std::string beside_the_scene(std::string recipe) {
  constexpr char kBlended[] = " 1 97 1 15 1 4 0 0 1 0 ", kPlain[] = " 1 97 0 15 ";
  const size_t targets = recipe.find(kBlended);
  if (recipe.find(" sky_fog_") == std::string::npos || targets == std::string::npos) return recipe;
  recipe.replace(targets, sizeof(kBlended) - 1, kPlain);
  const size_t end = std::min(recipe.find(" SC_"), targets), count = recipe.rfind(' ', end - 1) + 1;
  recipe.insert(std::min(recipe.find(" SC_FOG_FLAGS "), targets), " SC_FV_BLENDED 0");
  return recipe.replace(count, end - count, std::to_string(std::atoi(recipe.c_str() + count) + 1));
}

constexpr const char* kEffects[] = {"the sea's reflection", "the sun's rays",   "the night's lights", "what falls",
                                    "the storm's air",      "the clouds' mass", "the lying snow"};  // a name for each bit

void leave_out(WeatherSettings& settings, uint32_t effects) {
  if (effects & kSea) settings.reflection_mode = 0, settings.reflections = false;
  if (effects & kSunRays) settings.sun_rays = 0, settings.sun_flare = false;
  if (effects & kNight) settings.night_lamps = settings.night_glow = 0.0;
  if (effects & kFalling) settings.weather_particles = false;
  if (effects & kStorm) settings.fluid_storm = false;
  if (effects & kCloudMass) settings.cloud_particles = false;
}

}  // namespace

uint32_t effects_on(const WeatherSettings& s) {
  const auto bit = [](bool on, uint32_t effect) { return on ? effect : 0; };
  return bit(s.reflection_mode >= 0 ? s.reflection_mode >= 1 : s.reflections, kSea) |
         bit(s.sun_rays > 0 || s.sun_flare, kSunRays) |  // (WeatherFrame::wants_sun_rays)
         bit(s.night_lamps > 0.0 || s.night_glow > 0.0, kNight) | bit(s.weather_particles, kFalling) |
         bit(s.fluid_storm, kStorm) | bit(s.cloud_particles, kCloudMass) |
         bit(s.temperature < 2.0 || s.snow_cover > 0.0, kLyingSnow);  // (Sky::PrepareSnow)
}

PipelineList pipeline_recipes(const WeatherSettings& settings, bool beside) {
  std::vector<std::pair<size_t, const char*>> all;
  const uint32_t on = effects_on(settings);
  for (const char* each : kRecipes) {
    if (!*each) continue;
    const size_t place = variant(each) ? std::size(kFirst) : place_of(program_of(each));
    const bool off = place < std::size(kFirst) && kFirst[place].effect & ~on;
    all.emplace_back(off ? std::size(kFirst) : place, each);
  }
  std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  PipelineList out;
  for (const auto& [place, recipe] : all) {
    std::string own = with_settings(recipe, settings);
    if (beside) own = beside_the_scene(std::move(own));
    if (std::find(out.recipes.begin(), out.recipes.end(), own) != out.recipes.end()) continue;  // (two lists' settings in one)
    out.recipes.push_back(std::move(own));
    out.first += place < std::size(kFirst);
  }
  return out;
}

void LateEffects::listed(const WeatherSettings& settings, bool beside) {
  asked_ = there_ = effects_on(settings);
  beside_ = beside;
}

void LateEffects::settle(WeatherSettings& settings, gfx::IRenderDevice& device, const gfx::IRenderDevice::ProgramByName& program) {
  const uint32_t on = effects_on(settings);
  if (const uint32_t more = on & ~asked_) {
    std::vector<std::string> theirs;
    for (const char* each : kRecipes) {
      if (!*each || variant(each)) continue;
      const size_t place = place_of(program_of(each));
      if (place < std::size(kFirst) && kFirst[place].effect & more)
        theirs.push_back(beside_ ? beside_the_scene(each) : each);
    }
    asked_ |= more;
    if (!theirs.empty()) {
      std::string names;
      for (size_t i = 0; i < std::size(kEffects); ++i)
        if (more >> i & 1) names += (names.empty() ? "" : ", ") + std::string(kEffects[i]);
      say("{} came on: the workers make {} pipelines for it next", names, theirs.size());
      device.make_more_ahead(std::move(theirs), program);
    }
  }
  if (there_ != asked_ && device.more_there()) there_ = asked_;
  leave_out(settings, on & ~there_);
}

}  // namespace bf::render::weather
