// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™): the author's parts of this file are under
// the MIT License or Apache-2.0 (LICENSE-WeatherSphere.md); the parts by TekRantGaming and contributors stay under LICENSE (the Community Night show and the night rooms:
// community_show.cpp, night_rooms.cpp).
//
// NativeXRenderer - a sky of its own (sky.h).

#include "sky.h"
#include "storm.h"

#include <mutex>

#include <rex/logging.h>

#include <algorithm>
#include <memory>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>

#include "glsl.h"
#include "port/celestial.h"  // D662: where the sun, the moon and the stars are (WeatherSphere)
#include "weathersphere.h"  // the CPU maths: WeatherSphere's Rust core through its C interface
#include "weathersphere_glsl.h"  // the GLSL, embedded from WeatherSphere's shaders/ at build time
#include "weathersphere/extension.h"  // the extensions' hooks (ws::Extension): the Community Night show, the night rooms
#include "weathersphere_host.h"  // the engine's side of WeatherSphere's host (ws::Host)
#if NXR_COMMUNITY_EXTENSIONS
#include "community_show.h"
#include "night_rooms.h"
#include "screen_comfort.h"  // FlashLevel (D1201)
#endif
#include "xmas_boss.h"  // BossQuaking: the Christmas boss's roar shakes the view
#include <native_x_renderer/native_x_renderer.h>  // LightningStrike
#include <rex/cvar.h>

// The sky's constant block (WeatherSphere's WsSkyConstants, its extension slots the extensions' fields): sky_block.h.
#include "sky_block.h"

// D242: the level's water mesh height, set by the game when a level loads (shader_prep.cpp); below -10000: not known.
// D431: it was the grass prototype's (native_grass_water_level), which grew nothing below it.
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_rates_measured, true, "NativeXRenderer",
                    "D493: the snow cover's rates as measured in the game (1 Hz logs): it builds up linearly at "
                    "0.0075 a second in full snowfall (bare to full in about 133 s) and melts in rain at 0.011 a second "
                    "(about 91 s). Off: D302's (600 s to build; melting by the degrees and the sun alone)");
REXCVAR_DEFINE_BOOL(native_x_renderer_snow_lean_measured, true, "NativeXRenderer",
                    "D497: the snow's cover seen along its measured lean (AtmosphereKit's drift, 6.5 m/s sideways at full "
                    "wind over 3.6 m/s down: 1.8 m a metre at most, growing as (wind / 16.5 m/s)^1.5). Off: D304's "
                    "(the wind's speed over 6 m/s, at most 4 m a metre)");
REXCVAR_DEFINE_DOUBLE(native_x_renderer_water_level, -100000.0, "NativeXRenderer",
                      "The level's water height (its water mesh's, set by the game when a level loads): the sea's height "
                      "the sky takes (D242). Below -10000: not known");

namespace native_x_renderer {
namespace renderer {
void SkySectionBegin(int part);  // renderer.cpp: the sky's parts' GPU times
void SkySectionEnd(int part);
}  // namespace renderer
extern std::atomic<bool> g_frame_dump_now;  // device.cpp DumpFrame: NXR_FRAME_DUMP's "rain" start (TraceRain, tests)

using namespace Diligent;

namespace {

// ---------------------------------------------------------------------------------------------------------------
// The noise (Beachhead's crates/sim/src/cloudnoise.rs, in C++): tiling volumes from fixed seeds.
//   shape, 128^3 RGBA8: R a Perlin fractal remapped by Worley cells ("Perlin-Worley"), G, B, A Worley fractals of
//     rising frequency; detail, 32^3 RGB8: three Worley fractals; the weather map, 512^2 RG8: two value-noise fractals.

// (Layout plan step 6: the noise is WeatherSphere's Rust core's, noise.rs through weathersphere.h, byte for byte what
// the C++ that was here made, and on the same threads.) The weather map: r and g the clouds' cover and kind (D272: the
// cover in clumps, a little over half of it Worley cells of 5, 2.5 and 1.25 km, after three-geospatial's local weather,
// Takram, MIT; NXR_WEATHER_OLD=1, a developer's, the smooth map); b and a the clouds' turbulence (D268: the curl of a
// four octave Perlin potential, each octave's push a third of the one before's, scaled into 0 to 1).
float Lerp(float a, float b, float t) { return a + (b - a) * t; }
std::vector<uint8_t> ShapeVolume(uint32_t size, uint64_t seed) {
  std::vector<uint8_t> v(ws_noise_volume_len(size));
  if (!ws_noise_shape_volume(size, seed, v.data(), v.size())) v.clear();
  return v;
}
std::vector<uint8_t> DetailVolume(uint32_t size, uint64_t seed) {
  std::vector<uint8_t> v(ws_noise_volume_len(size));
  if (!ws_noise_detail_volume(size, seed, v.data(), v.size())) v.clear();
  return v;
}
std::vector<uint8_t> WeatherMap(uint32_t size, uint64_t seed) {
  static const bool smooth_map = [] {
    const char* v = std::getenv("NXR_WEATHER_OLD");
    return v && *v == '1';
  }();
  std::vector<uint8_t> v(ws_noise_map_len(size));
  if (!ws_noise_weather_map(size, seed, smooth_map, v.data(), v.size())) v.clear();
  return v;
}
// The next mip level of a volume of 4 byte texels: each texel the mean of 2x2x2.
std::vector<uint8_t> HalveVolume(const std::vector<uint8_t>& src, uint32_t size) {
  std::vector<uint8_t> dst(ws_noise_volume_len(size / 2));
  if (!ws_noise_halve_volume(src.data(), size, dst.data(), dst.size())) dst.clear();
  return dst;
}

constexpr uint32_t kShapeSize = 128, kDetailSize = 32, kWeatherSize = 512;
constexpr uint32_t kCloudShadowSize = 512;    // D275: the clouds' shadow map's texels across
constexpr float kCloudShadowAcross = 32000.0f;  // and the layer's metres it covers

// ---------------------------------------------------------------------------------------------------------------
// The shaders.

constexpr const char* kVS = ::weathersphere::glsl::sky::kVS;

// D193: the player is on foot (SetEyeOnFoot; true until told otherwise).
std::atomic<bool> g_eye_on_foot{true};
// The view is the player's own, alive in the world (SetEyeInWorld; true until told otherwise).
std::atomic<bool> g_eye_in_world{true};

// What both pixel shaders share: the constants, the ray of a view coordinate, and the sky's colour (Beachhead's
// sky_color.gdshaderinc: the gradient, the sun, at night the stars and the moon, the cirrus).
// (D290: in two parts, the constants alone first, for the air's volume's compute shader: the rest has what only a
// pixel shader may use, fwidth and texture's own level.)
constexpr const char* kCommonBlock = ::weathersphere::glsl::sky::kCommonBlock;
// (D292: the ray and the noises apart, for the clouds' light cache's compute shader: it takes the clouds' density.)
constexpr const char* kCommonNoise = ::weathersphere::glsl::sky::kCommonNoise;
constexpr const char* kCommonRest = ::weathersphere::glsl::sky::kCommonRest;
const std::string kCommon = std::string(kCommonBlock) + kCommonNoise + kCommonRest;

// The clouds (Beachhead's cloud_core.gdshaderinc, without its towers and its storms): a layer between two altitudes on
// a round planet, marched along the ray; premultiplied light in rgb and what shows through in a.
constexpr const char* kCloudBindings = ::weathersphere::glsl::sky::kCloudBindings;
// The clouds' density where they are (D214: shared with the fog's pass, for the clouds' shadows on the ground).
constexpr const char* kCloudShared = ::weathersphere::glsl::sky::kCloudShared;
constexpr const char* kCloudPS = ::weathersphere::glsl::sky::kCloudPS;

// D289: the clouds' shadow map made soft (Sky::SoftenCloudShadow): a Gaussian of one texel (sigma) across, then
// down, as two passes (shadow_map.w 2: across, from the map as drawn; 3: down, from the first pass). Out: r what the
// direct light lets through (exp of the map's optical depth as the ground's shade has it: 0.012 a unit, along the
// light), g the optical depth itself; both blurred. Light is what spreads in a penumbra, so it is the light that is
// blurred, not the depth (a blurred depth under a thick cloud is still black at the edge: the edge stays hard).
constexpr const char* kShadowBlurPS = ::weathersphere::glsl::sky::kShadowBlurPS;

// D301: the fog's glow, its pyramid (Sky::DrawGlow; the blurred-radiance approximation of the light that fog scatters
// forward again and again: Elek, Ritschel and Seidel 2013, "Real-time screen-space scattering in homogeneous
// environments"; Wronski 2014's volumetric fog with it; the filters of Jimenez 2014, "Next generation post processing
// in Call of Duty: Advanced Warfare"). glow_b.x 0 and 1: a level from the one above it (half its size), 13 reads (the
// middle 2 x 2 box at half the weight, four overlapping corner boxes at an eighth each, which keeps a plain box's
// aliasing out); on the first, from the scene before the fog, each box weighted by 1 / (1 + its brightness) (Karis's
// average: one very bright pixel does not make a flickering square) and every read held to GLOW_CLAMP times the
// view's scale (the sun's disc, tens of thousands of times the sky in the world, would light a halo over the whole
// view). glow_b.x 2: a level going up, the 3 x 3 tent of the level under it (already gone up) mixed with this level's
// own down at glow_b.y = 1 / (how many levels from here down): each level up is then the mean of all the levels
// under it, a spread of the light whose width grows with the level, normalised (the light it holds is the light that
// came in). Every read inside the source's view (its share of its texture, glow_b.zw); nothing not a number passes.
constexpr const char* kGlowPS = ::weathersphere::glsl::sky::kGlowPS;

// This frame's clouds blended with the last frames', taken where they are seen now.
constexpr const char* kResolvePS = ::weathersphere::glsl::sky::kResolvePS;

// The sky drawn where the view's depth holds nothing, the clouds over it.
constexpr const char* kSkyPS = ::weathersphere::glsl::sky::kSkyPS;

// The clouds over what the view's depth holds: as much of each ray's cloud as lies before it. Premultiplied, as the
// fog.
constexpr const char* kOverPS = ::weathersphere::glsl::sky::kOverPS;

// The fog over the view: what the haze, the low layer and the far rain put between the eye and what the depth holds.
// Premultiplied: rgb the fog's own light, a what still shows through.
constexpr const char* kFogShared = ::weathersphere::glsl::sky::kFogShared;
// D214: the clouds' textures in the fog's pass (the clouds' shadows on the ground).
constexpr const char* kFogClouds = ::weathersphere::glsl::sky::kFogClouds;
// D289: the clouds' shadow map as the fog pass reads it (D290: and the air's volume's compute shader).
constexpr const char* kCloudShadowRead = ::weathersphere::glsl::sky::kCloudShadowRead;
constexpr const char* kFogTerrain = ::weathersphere::glsl::sky::kFogTerrain;
// The terrain's height at a place of the world, from its heightmap (heightTex, the terr constants). D299: apart from
// MassAt, so the wind map's compute shader takes it too.
constexpr const char* kTerrainRead = ::weathersphere::glsl::sky::kTerrainRead;
// D299: the wind at a place, as the ground shapes it and in gusts (Sky::DrawWindMap's map, the gusts worked out here).
constexpr const char* kWindRead = ::weathersphere::glsl::sky::kWindRead;

constexpr const char* kFogPS = ::weathersphere::glsl::sky::kFogPS;
// D290: the air's volume (Sky::DrawFroxels), after the froxel volumetric fog of Wronski 2014 ("Volumetric fog and
// lighting", SIGGRAPH) and Hillaire 2015 ("Physically based and unified volumetric rendering in Frostbite"): the view
// cut into columns (90 down, as many across as the view's shape gives) and 64 slices along each, the slices' ends at
// the reach times (i / 64)^2 (a metre deep near the eye, 31 m at 1 km, 125 m at 4 km). One thread a column, from the
// eye outward: in each cell the sun the clouds let through (their soft shadow map, D289) at this frame's place in the
// cell (a sequence of places, frox_jit), blended with the cell as the last frame had it (its middle taken to the last
// frame's view: frox_m, frox_ndc, frox_eye), so the beams come out smooth from one look up a cell a frame; then how
// much of the light the haze scatters toward the eye on the way to the cell's far end comes from air in cloud shade,
// as two sums, one for each haze the fog pass draws: r the haze by height (fog_a), g the horizon's haze (D238, from
// 400 m). The sums are of 1 - the sun let through, so with no cloud they are 0 and the fog pass draws as before. b the
// sun let through in the cell (the blend's own), for the ground fog's light.
// D296 (the air in the world; air_a.x): the volume ADDS the air's own light, cell by cell at its real distance, front
// to back (Hillaire 2015's sum of each cell's light through its own thinning), into a second volume: rgb the light the
// air between the eye and the cell's far end sends toward the eye, a what shows through of what lies there (the
// colours' mean). The air: the molecules (their own blue scattering, the physical sky's numbers at the sea, 8 km scale
// height) and a haze (air_a.y at the sea, thinning by air_a.z), its light per unit of its thickness the air's own
// colour this way: the sky as the sky pass draws it at the horizon, this way round from the sun (the sky's table, or
// the painted horizon) - what a long enough way through the air ends in, so the far air meets the sky with no line -
// of which the sun's share (single scattering, after the air's two tables of D288 at the sea: the molecules' and the
// haze's phase toward the sun, the sun's light through the air, against the light scattered more than once) is there
// only as much as the clouds let the sun through to the cell (its shadow map, as above), and the rest the sky's light
// (under an overcast, air_b.x, D295's measure, the greyed palette's horizon). The first volume's g is then the share of
// that light lost to cloud shade (read only with AIR_SKY_SHADE); the view's 2D texture (airColOut) the air's colour by
// direction for the air past the volume's reach (rgb, the sun's part as much as the clouds round the eye let it
// through, air_b.y, D295's probe) and the sun's share of it (a).
constexpr const char* kFroxelCS = ::weathersphere::glsl::sky::kFroxelCS;
// D292: the clouds' light cache (Sky::DrawCloudLight): how much cloud lies over each place of the layer toward the
// light, kept in a volume and made again a few rows a frame, so the clouds' march reads in one look up what its far
// light steps took. The idea of the cloud renderers that cache their light in a volume instead of marching toward the
// sun from every sample (Schneider, "The real-time volumetric cloudscapes of Horizon Zero Dawn", SIGGRAPH 2015, and
// "Nubis, evolved", SIGGRAPH 2022: a voxel light field over the clouds), and of the deep shadow maps (Lokovic and
// Veach 2000; Kim and Neumann's opacity shadow maps, 2001): its columns are the light's ways down through the layer, not
// the world's verticals, so one march down each fills all its slices, each with all that lies over it along the light.
// Two volumes, near and far (Sky::PrepareCloudLight), each n by n columns round the eye, held by their place in the
// world, modulo n (toroidal: a moving eye leaves what is made where it was; read through a wrapping sampler), every
// `cloud_light_c.y`th row from `cloud_light_c.x` made this frame, both in one dispatch; down from the top, 64 samples a
// column, the density as the march's third step sees it (the shape and its heaps: CLOUD_LIGHT_FINE 1).
constexpr const char* kCloudLightBindings = ::weathersphere::glsl::sky::kCloudLightBindings;
constexpr const char* kCloudLightCS = ::weathersphere::glsl::sky::kCloudLightCS;
// D298: the rain map (Sky::DrawRainMap; the upgrade list's seventh step, "rain only under rain cloud, wetness from the
// same map"): a top-down map round the eye, a texel 200 m of the world, of how hard it rains on each place and how wet
// that place's ground is. The rain from the clouds' own density (kCloudShared's cloud_density, the march's): each
// texel asks nine places over a texel and a half (so a cell's edge thins over some 400 m with the map's own blend
// between texels) just over the cloud base whether their column rains (column_rain: D297's rain cells, D293's raining
// columns, the storm's cloud), the rain cell's rain as hard as the rain's state asks (rain_cloud.x: a drizzle's cells
// rain at 0.45, a downpour's at 1); and the storm's own rain there as the eye had it before (from 55% of the weather
// there; its eye dry, its bands as storm.h's), the larger of the two. The wetness: the brief's first order process
// (Lagarde 2012, "Water drop 2a"), solved exactly over each step so no rate of steps overshoots: dw/dt = a (1 - w) - b w,
// a the wetting (rain_map_c.y times the rain), b the drying (rain_map_c.z times what does not rain), carried over from
// the last map by the same place of the world (the map moves with the eye in whole texels). A place the map had not
// held starts as wet as its rain keeps it.
constexpr const char* kRainMapBindings = ::weathersphere::glsl::sky::kRainMapBindings;
constexpr const char* kRainMapCS = ::weathersphere::glsl::sky::kRainMapCS;
// D299: the wind map (Sky::DrawWindMap; the upgrade list's eighth step, "terrain-following wind", in its smallest
// form: what our renderer draws that a local wind visibly moves is the rain's lean at the eye, and the wind's sound,
// both at the ground, so no fluid is solved; see decisions.md D299). A top-down map round the eye, a texel 16 m of the world,
// of the wind the ground leaves at each place for the match's of 1 (its way and how fast) and how stirred the air is,
// made again only when the eye has gone a quarter of the map (the ground does not move; the gusts are WindLocal's).
//  - Shelter: the steepest rise of the ground upwind within half a kilometre, as a slope (Winstral, Marks and Gurney
//    2002, "Simulating wind fields and snow redistribution using terrain-based parameters", their Sx), over 1.7 degrees
//    the wind falls away, to 30% at 14; past 17 degrees the flow leaves the ground behind the rise and a weak eddy
//    turns back toward it; the air stirred in both.
//  - Rises: the flow speeds up over a place higher than the ground round it (150 m away) by 1.6 times its height over
//    that distance (Jackson and Hunt 1975, "Turbulent wind flow over a low hill"; Taylor and Lee 1984's guideline for
//    a three-dimensional hill), slows in a hollow.
//  - Slopes: the way turned along the ground (the wind laid on the ground's tangent plane; its horizontal part shorter
//    on a climb).
// The sea counts as ground at its height. Nothing that is not a number is kept.
constexpr const char* kWindMapBindings = ::weathersphere::glsl::sky::kWindMapBindings;
constexpr const char* kWindMapCS = ::weathersphere::glsl::sky::kWindMapCS;
// D495: the snow's shelter map (Sky::DrawSnowShelter).
constexpr const char* kSnowShelterBindings = ::weathersphere::glsl::sky::kSnowShelterBindings;
constexpr const char* kSnowShelterCS = ::weathersphere::glsl::sky::kSnowShelterCS;
constexpr const char* kSnowTrailCS = ::weathersphere::glsl::sky::kSnowTrailCS;  // D501
// The view's lowest heights, for the sea's (Sky::ReadSea): each pixel of the small target the lowest of 4 x 4 places of
// its part of the view, 6 m to 150 m away (not what is held in the hand; further away the heights found drift by
// metres: run fog5).
constexpr const char* kSeaPS = ::weathersphere::glsl::sky::kSeaPS;

// Rain on the lens (Sky::Lens). Two sizes of beads, each in a square of its own: it swells, sits for 7 to 20 seconds
// and goes; and drops that run down in columns, wavering, with a thin wet trail above them. Each bends the picture
// behind it as a small lens does (what shows in a drop is the picture around it, turned over).
constexpr const char* kLensPS = ::weathersphere::glsl::sky::kLensPS;

// A wet copy of a colour texture (Sky::WetCopy): the surface darker, as wet things are, and beads of water in two
// sizes, each in a square of the texture: a darker rim, a little of the surface's own colour brightened inside, and a
// small white glint toward one side. Which squares have a bead goes by `count` (rain.z); all of it shows by view.z.
constexpr const char* kWetPS = ::weathersphere::glsl::sky::kWetPS;

// Every texel read of the sky's shaders stays inside its texture (D230). A read at a place worked out in floats
// (the rain's kick-up eight pixels under a pixel, the reflection's march, a place that came out as not a number:
// the kick-up's loop left on `q.y < 0.0 || q.y >= view.y`, which a NaN passes) went outside it, which Vulkan
// leaves undefined without robust image access: the cause of the AMD driver's "GPU page fault", a read far
// from any bound memory, inside the fog pass, in storms. NXR_SKY_FETCH_RAW=1 (a developer's): as before.
std::string WithSafeFetch(const std::string& source) {
  static const bool raw_fetch = [] {
    const char* v = std::getenv("NXR_SKY_FETCH_RAW");
    return v && *v == '1';
  }();
  std::string text = source;
  if (!raw_fetch && text.rfind("#version", 0) == 0) {
    const size_t eol = text.find('\n');
    if (eol != std::string::npos)
      text.insert(eol + 1, "#define texelFetch(t, p, l) texelFetch(t, clamp(ivec2(p), ivec2(0), textureSize(t, l) - 1), l)\n");
  }
  return text;
}

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const std::string& source, const char* name) {
  RefCntAutoPtr<IShader> shader;
  // NXR_SKY_DEFINES=A,B (a developer's, for bisecting the shaders): #define A and B after the #version line.
  std::string text = source;
  static const std::string defines = [] {
    const char* v = std::getenv("NXR_SKY_DEFINES");
    std::string out;
    for (std::string rest = v ? v : ""; !rest.empty();) {
      const size_t comma = rest.find(',');
      const std::string one = rest.substr(0, comma);
      if (!one.empty()) out += "#define " + one + "\n";
      rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
    }
    return out;
  }();
  if (!defines.empty() && text.rfind("#version", 0) == 0) {
    const size_t eol = text.find('\n');
    if (eol != std::string::npos) text.insert(eol + 1, defines);
  }
  if (type == SHADER_TYPE_PIXEL) text = WithSafeFetch(text);
  const GlslStage stage = type == SHADER_TYPE_VERTEX    ? GlslStage::kVertex
                          : type == SHADER_TYPE_COMPUTE ? GlslStage::kCompute  // D290
                                                        : GlslStage::kPixel;
  std::vector<uint32_t> spirv = CompileGlsl(stage, text, name);
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}
// Whether NXR_SKY_DEFINES names `name` (alone or with a value after a space), for a switch the C++ follows too.
bool SkyDefined(const char* name) {
  const char* v = std::getenv("NXR_SKY_DEFINES");
  for (std::string rest = v ? v : ""; !rest.empty();) {
    const size_t comma = rest.find(',');
    const std::string one = rest.substr(0, comma);
    if (one.substr(0, one.find(' ')) == name) return true;
    rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
  }
  return false;
}
// D303 (tests): NXR_RAIN_CLOCK_AT=<s> starts the rain's own clock and the lens's at s seconds (both wrap at an hour),
// to see the rain as after a long session without playing one.
double RainClockStart() {
  static const double at = [] {
    const char* v = std::getenv("NXR_RAIN_CLOCK_AT");
    const double s = v ? std::atof(v) : 0.0;
    return std::isfinite(s) && s > 0.0 ? std::fmod(s, 3600.0) : 0.0;
  }();
  return at;
}

// ---------------------------------------------------------------------------------------------------------------
// The time of day (Beachhead's atmosphere_view.gd, _apply_time_weather): colours are sRGB there, linear here.

struct Rgb {
  float r, g, b;
};
Rgb Mix(const Rgb& a, const Rgb& b, float t) { return {Lerp(a.r, b.r, t), Lerp(a.g, b.g, t), Lerp(a.b, b.b, t)}; }
float ToLinear(float c) { return ws_to_linear(c); }
void StoreLinear(float* out, const Rgb& c, float w) { out[0] = ToLinear(c.r), out[1] = ToLinear(c.g), out[2] = ToLinear(c.b), out[3] = w; }
float Smooth(float lo, float hi, float v) {
  const float t = std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
// D294: kCloudShared's cover_amount, for the C++ (the fluid's storm reads the sky's cover): its defaults only.
float CoverAmount(float set) {
  static const bool old = SkyDefined("OLD_COVER_MAP");
  if (old) return set;
  return ws_cover_amount(set);
}
// D294: NXR_COVER_CYCLE=<start s>:<each s>:<cover %>,<cover %>,... (a developer's, for judging several covers in one
// run): from that many seconds after the sky's first frame, the cover set goes through the list (each held that long,
// then the last kept), in place of the match's; each change logged ("sky: cover cycle"), for the shots' times.
float CoverCycle(float set) {
  struct Cycle {
    double start = 0.0, each = 0.0;
    std::vector<float> covers;
  };
  static const Cycle cycle = [] {
    Cycle c;
    const char* v = std::getenv("NXR_COVER_CYCLE");
    if (!v || !*v) return c;
    const std::string s = v;
    const size_t a = s.find(':'), b = a == std::string::npos ? a : s.find(':', a + 1);
    if (b == std::string::npos) return c;
    c.start = std::atof(s.substr(0, a).c_str()), c.each = std::atof(s.substr(a + 1, b - a - 1).c_str());
    for (std::string rest = s.substr(b + 1); !rest.empty();) {
      const size_t comma = rest.find(',');
      const float f = float(std::atof(rest.substr(0, comma).c_str()));
      if (std::isfinite(f)) c.covers.push_back(std::clamp(f / 100.0f, 0.0f, 1.0f));
      rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
    }
    if (!(std::isfinite(c.start) && std::isfinite(c.each) && c.each > 0.0)) c.covers.clear();
    return c;
  }();
  if (cycle.covers.empty()) return set;
  static const auto first = std::chrono::steady_clock::now();
  static int said = -2;
  const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count() - cycle.start;
  if (t < 0.0) return set;
  const int i = int(std::min<double>(t / cycle.each, double(cycle.covers.size() - 1)));
  if (i != said) {
    said = i;
    REXLOG_INFO("[native_x_renderer] sky: cover cycle: {} now {:.0f}%", i, cycle.covers[size_t(i)] * 100.0f);
  }
  return cycle.covers[size_t(i)];
}

}  // namespace

// The block (sky_block.h): WeatherSphere's, the extensions' fields in its slots 2 and 3 (their files assert theirs).
static_assert(sizeof(SkyConstantBlock) == 7952 && std::is_standard_layout_v<SkyConstantBlock>, "the sky's block, std140");
static_assert(sizeof(SkyConstantBlock::wake_seg) == Sky::Inputs::kWakeSegments * 2 * 16, "wake_seg holds two vec4 a piece");
static_assert(offsetof(::WsSkyConstants, bolt) == 592, "the bolt (WeatherSphere's slot 1 default) at its place");

// D297: the level of the weather map's r (channel 0) or g (1) that this share of the map lies under (0 to 1): a cover c
// of the map over a level is WeatherLevel(ch, 1 - c). Before the map is made, the share itself.
float Sky::WeatherLevel(int channel, float share_under) const {
  return ws_noise_weather_level(weather_levels_ ? &weather_level_[0][0] : nullptr, channel, share_under);
}
bool Sky::SeaSkyColours(float zenith[3], float horizon[3]) const {
  if (last_fill_.size() != sizeof(SkyConstantBlock)) return false;
  SkyConstantBlock k;
  std::memcpy(&k, last_fill_.data(), sizeof(k));
  const float grey = std::clamp((std::max(k.cloud[0], k.cloud_deck[0]) - 0.2f) / 0.6f, 0.0f, 1.0f);  // (D297: the deck's)
  // (An extension's colours, Community Night 1's, not greyed under the storm's cover: community_show.cpp; 1 at none.)
  const float g = grey * grey * (3.0f - 2.0f * grey) * ws::Extensions().SeaGrey(&k, sizeof(k));
  for (float* out : {zenith, horizon}) {
    const float* in = out == zenith ? k.zenith : k.horizon;
    const float lum = (0.3f * in[0] + 0.55f * in[1] + 0.15f * in[2]) * 0.9f;
    // (Times 0.62: the palette with the exposure came to about 1.0 at the horizon where the sky drawn there is about
    // 0.64, and the sea's far band shone white, run shore_on4.)
    for (int c = 0; c < 3; ++c) out[c] = (in[c] + (lum - in[c]) * g) * k.view[2] * 0.62f;
  }
  // The aurora over the sea (chosen: half its glow on the land, most of it low in the mirrored sky).
  if (float glow[3]; AuroraGlow(k.sun_color[3] > 0.5f ? -90.0f : 0.0f, k.eye[3], glow))
    for (int c = 0; c < 3; ++c) zenith[c] += 0.2f * glow[c] * k.view[2], horizon[c] += 0.3f * glow[c] * k.view[2];
  return true;
}

bool Sky::WetCopy(IDeviceContext* context, ITextureView* from, ITexture* to, float count, float show, bool tint,
                  double seconds, bool skin, bool vehicle, bool relief_only, const WetSurface* surface,
                  const float* relief, int* timeless) {
  if (timeless) *timeless = 0;
  if (!from || !to || !Ready()) return false;
  const TextureDesc& desc = to->GetDesc();
  // A float copy: the wetness over the player's weapon skin (weapon_skin.h), whose arcs are brighter than white; its
  // own pipeline, so the skin keeps its glow under the drops.
  const bool hdr = desc.Format == TEX_FORMAT_RGBA16_FLOAT;
  RefCntAutoPtr<IPipelineState>& pso = hdr ? wet_hdr_pso_ : wet_pso_;
  RefCntAutoPtr<IShaderResourceBinding>& srb = hdr ? wet_hdr_srb_ : wet_srb_;
  if (!pso) {
    SamplerDesc linear;
    linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
    linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_CLAMP;
    // (D470: the mesh's frame read texel by texel; the drops' and drips' textures repeated.)
    SamplerDesc point, wrap;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    wrap.MinFilter = wrap.MagFilter = wrap.MipFilter = FILTER_TYPE_LINEAR;
    wrap.AddressU = wrap.AddressV = wrap.AddressW = TEXTURE_ADDRESS_WRAP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "srcTex", linear}, {SHADER_TYPE_PIXEL, "meshA", point},
                                       {SHADER_TYPE_PIXEL, "meshB", point},   {SHADER_TYPE_PIXEL, "beadTex", wrap},
                                       {SHADER_TYPE_PIXEL, "dripTex", wrap}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky wet copy";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = hdr ? TEX_FORMAT_RGBA16_FLOAT : TEX_FORMAT_RGBA8_UNORM;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = wet_ps_;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 5;
    device_->CreateGraphicsPipelineState(info, &pso);
    if (pso) pso->CreateShaderResourceBinding(&srb, true);
    if (!srb) return false;
  }
  if (!srb || (desc.Format != TEX_FORMAT_RGBA8_UNORM && !hdr)) return false;
  TextureViewDesc first;
  first.ViewType = TEXTURE_VIEW_RENDER_TARGET;
  first.TextureDim = desc.Type;  // (the game's textures are arrays of one layer: the copy is as they are)
  first.MostDetailedMip = 0, first.NumMipLevels = 1;
  first.FirstArraySlice = 0, first.NumArraySlices = 1;
  RefCntAutoPtr<ITextureView> target;
  to->CreateView(first, &target);
  if (!target) return false;
  SkyConstantBlock k{};
  k.view[0] = float(desc.Width), k.view[1] = float(desc.Height), k.view[2] = show, k.view[3] = tint ? (whole_colour_ ? 2.0f : 1.0f) : 0.0f;
  k.rain[2] = count;
  k.rain[3] = skin ? 1.0f
              : weapon_plain_ && (!surface || surface->mode == 3) && !vehicle && !relief_only ? 2.0f
                                                                                              : 0.0f;  // (D458: 2, no beads)
  // D470: the surface weather in the mesh's own space (wet.glsl's MeshPlaceAt and the layers): misc x on, y the frame
  // baked, z a weapon; wind_b the world's down in the mesh's frame and the texture's coordinates a metre; wind_c the
  // layers' amounts (wet, frost, dust, snow).
  if (surface) {
    k.misc[0] = float(surface->mode), k.misc[1] = surface->a && surface->b ? 1.0f : 0.0f, k.misc[2] = surface->weapon ? 1.0f : 0.0f;
    // (NXR_WET_BAKE_SHOW=1, a developer's check: the copy shows the mesh's facing, red where none; 2 its place's grid.)
    static const float show = [] {
      const char* v = std::getenv("NXR_WET_BAKE_SHOW");
      return v && *v ? float(std::atoi(v)) : 0.0f;
    }();
    k.misc[3] = show;
    std::copy(surface->down, surface->down + 3, k.wind_b);
    k.wind_b[3] = surface->uv_per_metre;
    std::copy(surface->layers, surface->layers + 4, k.wind_c);
    std::copy(surface->eye, surface->eye + 4, k.eye_world);  // D482
  }
  k.rain[0] = relief_only ? 2.0f : vehicle ? 1.0f : 0.0f;  // D217 (2: a vehicle's texture that is not its colour)
  // D2203: whether this copy reads the clock (wet_ps.glsl, branch by branch, with the same float tests). Only the beads
  // and runs do (Run/RunMetric read eye.w; the layers of D470's path are not trusted to be still). Not over the weapon
  // skin's float copy (its own arcs move), nor with a developer's check (view.w, misc.w).
  if (timeless) {
    const float rx = k.rain[0], rw = k.rain[3], mx = k.misc[0];
    const bool layered = mx > 0.5f && mx <= 2.5f;  // the shader's `misc.x > 0.5 && !metric_on` path
    int t = 0;
    if (hdr || k.view[3] > 0.5f || k.misc[3] > 0.5f) {
      t = 0;
    } else if (!layered && rw > 0.5f) {
      t = 1;  // the hands' (1) or the plain weapon's (2): passed through, or darkened by count and show only
    } else if (!relief) {
      t = -1;
    } else {
      const bool normal_map = std::abs(relief[0] - 0.5f) < 0.12f && std::abs(relief[1] - 0.5f) < 0.12f && relief[2] > 0.7f;
      const bool skin_w = rw > 0.5f && rw < 1.5f;
      bool through = !normal_map && ((k.view[0] < 1000.0f && rx < 0.5f) || rx > 1.5f);
      if (layered && normal_map && skin_w) through = true;
      if (layered && !normal_map && skin_w && relief[0] - relief[2] < 0.035f) through = true;
      t = through ? 1 : 0;
    }
    *timeless = t;
  }
  k.rain[1] = std::clamp(lens_rain_, 0.0f, 1.0f);  // D217: how hard it rains here (the runs' number)
  // D217: the runs' own clock (the user, 19 Nov 2026: "The droplet runs should be a lot more frequent and faster when
  // directly in the rain, but when under cover, the drying begins and the become less frequent and slower"): it runs at
  // 0.3 to 2.5 times the world's by how wet the surface is (its share of drops: building in the rain, drying under
  // cover), summed as the copies are made, so a change of pace never jumps a run along.
  {
    static double last = -1.0, clock = 0.0;
    // (And by how hard it rains where the eye is, lens_rain_: "Speed and frequency of all droplet runs (including the
    // player camera) should be tied to weather percentage too", 19 Nov 2026: 0.6 to 1.4 times.)
    if (last >= 0.0 && seconds > last && seconds - last < 1.0)
      clock += (seconds - last) * (0.3 + 2.2 * std::clamp(count, 0.0f, 1.0f)) * (0.6 + 0.8 * std::clamp(lens_rain_, 0.0f, 1.0f));
    if (seconds != last) last = seconds;
    k.eye[3] = float(std::fmod(clock, 3600.0));
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "SkyConstants")) v->Set(constants_);
  if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "srcTex")) v->Set(from);
  {  // D470 (a black texel where there is none: the shader reads them only with misc.x, and the frame only with misc.y)
    if (!wet_none_) {
      TextureDesc d;
      d.Name = "NativeXRenderer wet copy none";
      d.Type = RESOURCE_DIM_TEX_2D;
      d.Width = d.Height = 1;
      d.Format = TEX_FORMAT_RGBA8_UNORM;
      d.Usage = USAGE_IMMUTABLE;
      d.BindFlags = BIND_SHADER_RESOURCE;
      const uint32_t black = 0;
      TextureSubResData texel{&black, 4};
      TextureData data(&texel, 1);
      device_->CreateTexture(d, &data, &wet_none_);
    }
    ITextureView* none = wet_none_ ? wet_none_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    puddles_.Load(device_);
    ITextureView* views[4] = {surface && surface->a ? surface->a : none, surface && surface->b ? surface->b : none,
                              puddles_.Lens(0) ? puddles_.Lens(0) : none, puddles_.Drips() ? puddles_.Drips() : none};
    const char* names[4] = {"meshA", "meshB", "beadTex", "dripTex"};
    for (int i = 0; i < 4; ++i)
      if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, names[i]))
        if (views[i]) v->Set(views[i]);
  }
  ITextureView* rtv = target;
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(desc.Width);
  viewport.Height = float(desc.Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(pso);
  context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  context->GenerateMips(to->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  return true;
}

bool Sky::WetRelief(IDeviceContext* context, ITextureView* from, RefCntAutoPtr<ITexture>& staging) {
  if (!context || !from || !Ready()) return false;
  if (!wet_relief_pso_) {
    static bool failed = false;
    if (failed) return false;
    failed = true;
    RefCntAutoPtr<IShader> ps = MakeShader(device_, SHADER_TYPE_PIXEL, std::string(kCommon) +
        "layout(set = 0, binding = 2) uniform sampler2D srcTex;\n"
        "layout(location = 0) in vec2 v_uv;\n"
        "layout(location = 0) out vec4 out_color;\n"
        "void main() { out_color = vec4(textureLod(srcTex, vec2(0.5), 16.0).rgb, 1.0); }\n",
        "NativeXRenderer sky wet relief PS");
    if (!ps) return false;
    SamplerDesc linear;  // the wet copy's own srcTex sampler (WetCopy)
    linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
    linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "srcTex", linear}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky wet relief";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = TEX_FORMAT_RGBA32_FLOAT;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = ps;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    device_->CreateGraphicsPipelineState(info, &wet_relief_pso_);
    if (wet_relief_pso_) wet_relief_pso_->CreateShaderResourceBinding(&wet_relief_srb_, true);
    TextureDesc d;
    d.Name = "NativeXRenderer wet relief";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 1;
    d.Format = TEX_FORMAT_RGBA32_FLOAT;
    d.BindFlags = BIND_RENDER_TARGET;
    device_->CreateTexture(d, nullptr, &wet_relief_target_);
    if (!wet_relief_srb_ || !wet_relief_target_) {
      wet_relief_pso_.Release();
      return false;
    }
    failed = false;
  }
  if (!staging) {
    TextureDesc d;
    d.Name = "NativeXRenderer wet relief read back";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 1;
    d.Format = TEX_FORMAT_RGBA32_FLOAT;
    d.Usage = USAGE_STAGING;
    d.BindFlags = BIND_NONE;
    d.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(d, nullptr, &staging);
    if (!staging) return false;
  }
  if (auto* v = wet_relief_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "srcTex")) v->Set(from);
  ITextureView* rtv = wet_relief_target_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = viewport.Height = 1.0f;
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(wet_relief_pso_);
  context->CommitShaderResources(wet_relief_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  CopyTextureAttribs copy(wet_relief_target_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, staging,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyTexture(copy);
  return true;
}

static double WallSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
constexpr double kShoveLength = 1.6;  // D222: a shove's length, seconds

ITextureView* Sky::SceneCopyNow(IDeviceContext* context, ITexture* color) {
  if (!context || !color || !device_) return nullptr;
  const TextureDesc& desc = color->GetDesc();
  if (!lens_copy_ || lens_copy_->GetDesc().Width != desc.Width || lens_copy_->GetDesc().Height != desc.Height ||
      lens_copy_->GetDesc().Format != desc.Format) {
    lens_copy_.Release();
    TextureDesc copy;
    copy.Name = "NativeXRenderer sky lens, the view behind";
    copy.Type = RESOURCE_DIM_TEX_2D;
    copy.Width = desc.Width, copy.Height = desc.Height;
    copy.Format = desc.Format;
    copy.BindFlags = BIND_SHADER_RESOURCE;
    device_->CreateTexture(copy, nullptr, &lens_copy_);
    if (!lens_copy_) return nullptr;
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  CopyTextureAttribs copy(color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, lens_copy_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyTexture(copy);
  return lens_copy_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
}

bool Sky::Lens(IDeviceContext* context, ITexture* color, uint32_t width, uint32_t height, bool drops,
               const GlassInputs* glass) {
  if (!color || !width || !height || !Ready()) return false;
  const bool glassy = glass && glass->mask && glass->world_depth && glass->view_depth &&
                      last_fill_.size() == sizeof(SkyConstantBlock);
  if ((!drops || lens_wet() < 0.01f) && sway_ < 0.005f && edge_ < 0.005f && cloud_buffet_ < 0.005f && !glassy && !shoving() &&
      (!drops || frost_ < 0.005f))
    return false;
  const bool depthy = glass && glass->world_depth && glass->view_depth;  // D195
  const TextureDesc& desc = color->GetDesc();
  if (!lens_pso_ || lens_format_ != desc.Format) {
    lens_pso_.Release(), lens_srb_.Release();
    SamplerDesc point;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    SamplerDesc lin;
    lin.MinFilter = lin.MagFilter = lin.MipFilter = FILTER_TYPE_LINEAR;
    lin.AddressU = lin.AddressV = lin.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "sceneTex", point},
                                       {SHADER_TYPE_PIXEL, "glassTex", point},
                                       {SHADER_TYPE_PIXEL, "worldDepthTex", point},
                                       {SHADER_TYPE_PIXEL, "viewDepthTex", point},
                                       {SHADER_TYPE_PIXEL, "reflectTex", lin}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky lens";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = desc.Format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = lens_ps_;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 5;
    device_->CreateGraphicsPipelineState(info, &lens_pso_);
    if (lens_pso_) lens_pso_->CreateShaderResourceBinding(&lens_srb_, true);
    lens_format_ = desc.Format;
    if (!lens_srb_) return false;
  }
  if (!lens_copy_ || lens_copy_->GetDesc().Width != desc.Width || lens_copy_->GetDesc().Height != desc.Height ||
      lens_copy_->GetDesc().Format != desc.Format) {
    lens_copy_.Release();
    TextureDesc copy;
    copy.Name = "NativeXRenderer sky lens, the view behind";
    copy.Type = RESOURCE_DIM_TEX_2D;
    copy.Width = desc.Width, copy.Height = desc.Height;
    copy.Format = desc.Format;
    copy.BindFlags = BIND_SHADER_RESOURCE;
    device_->CreateTexture(copy, nullptr, &lens_copy_);
    if (!lens_copy_) return false;
  }
  ITextureView* target = color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  if (!target) return false;
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  CopyTextureAttribs copy(color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, lens_copy_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyTexture(copy);
  SkyConstantBlock k{};
  // D191: the view's own constants (its rays, the sea's height, the sky's palette) under the lens's.
  if (glassy) {
    std::memcpy(&k, last_fill_.data(), sizeof(k));
    k.ssr[0] = 1.0f;
    k.ssr[2] = k.view[2];  // the exposure, before the lens takes view.z
    static const float debug = [] {
      const char* v = std::getenv("NXR_GLASS_DEBUG");
      return v && *v >= '1' && *v <= '4' ? float(*v - '0') : 0.0f;
    }();
    k.ssr[3] = debug;
    k.cloud[0] = glass->world_uv[0], k.cloud[1] = glass->world_uv[1];
    k.cloud[2] = glass->view_uv[0], k.cloud[3] = glass->view_uv[1];
    k.drift[0] = k.drift[1] = 0.0f;
  } else {
    k.ssr[0] = 0.0f;
    if (depthy) {  // D195: the depths alone, for the drops on a vehicle's glass
      k.cloud[0] = glass->world_uv[0], k.cloud[1] = glass->world_uv[1];
      k.cloud[2] = glass->view_uv[0], k.cloud[3] = glass->view_uv[1];
    }
  }
  k.ssr[1] = depthy && glass->cockpit ? 1.0f : 0.0f;  // D195
  k.view[0] = float(width), k.view[1] = float(height);
  // D217: the lens's drops on a clock paced by how hard it rains here (0.4 to 2.4 times the world's), summed so a change
  // of pace never jumps them along.
  {
    static double last = -1.0, clock = RainClockStart();  // (D303: NXR_RAIN_CLOCK_AT, tests)
    if (last >= 0.0 && lens_seconds_ > last && lens_seconds_ - last < 1.0) {
      const double step = (lens_seconds_ - last) * (0.4 + 2.0 * std::clamp(lens_rain_, 0.0f, 1.0f));
      clock += step;
      // D305: the runs' own clock, each step times the splash's pace as it was then (kLensPS's Runners took the whole
      // clock times the pace now: a splash and its drying jumped every run).
      lens_runs_clock_ = std::fmod(lens_runs_clock_ + step * (1.0 + 2.5 * std::clamp(splash_peak_, 0.0f, 1.0f)), 3600.0);
    }
    if (lens_seconds_ != last) last = lens_seconds_;
    k.eye[3] = float(std::fmod(clock, 3600.0));
    k.precip_c[3] = float(lens_runs_clock_);
  }
  k.rain[2] = lens_peak_;
  k.rain[3] = splash_peak_;
  k.view[2] = lens_peak_ > 0.0f ? std::clamp(lens_wet_ / lens_peak_, 0.0f, 1.0f) : 0.0f;
  k.view[3] = splash_peak_ > 0.0f ? std::clamp(splash_wet_ / splash_peak_, 0.0f, 1.0f) : 0.0f;
  if (!drops) k.view[2] = k.view[3] = 0.0f;
  // D451, D452: the lens's textures' looks (none without the textures).
  const bool lens_tex = puddles_.Load(device_) && puddles_.Lens(0) && puddles_.Lens(1) && puddles_.Lens(2) && puddles_.Lens(3);
  k.precip_b[1] = (lens_textured_ && lens_tex ? 1.0f : 0.0f) + (frost_layer_ ? 2.0f : 0.0f) + (lens_sparse_ ? 4.0f : 0.0f) +
                   (edge_soft_ ? 8.0f : 0.0f) + (frost_spec_ ? 16.0f : 0.0f) + (frost_measured_ ? 32.0f : 0.0f) +
                   (frost_measured_ && frost_bend_ ? 64.0f : 0.0f);  // (D455: +2, D458: +4, D460: +8, D464: +16, D505: +32, +64)
  {
    const float f = drops && lens_tex ? frost_ : 0.0f;
    k.precip_b[2] = f * f * (3.0f - 2.0f * f);  // (eased in and out)
  }
  k.precip_b[3] = lens_exposure_;  // D451
  k.precip_c[1] = lens_drips_;     // D451
  // D515: the wind's camera shake as the reference data measured it (AtmosphereKit docs/runtime.md section 13): a slow
  // smooth-noise sway per unit amount (sway_: Sky::Fill's), pitch 0.3 degrees at 0.8 Hz, yaw 0.3 at 1.2 Hz, roll 0.09
  // at 1 Hz; nothing above 2 Hz. It moves the picture, not the game's camera (the aim and the crosshair stay): the
  // pitch and yaw as the picture's offset (drift.zw, of the view's height: tan(angle) / (2 tan(half the vertical field
  // of view))), the roll as its turn (drift.y, radians). Its 1 cm sway of position is left out (no parallax to draw at
  // a picture's scale). It replaces D193's quick jitter of 6 to 18 Hz (removed). On the wall clock.
  {
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    k.drift[0] = std::max(sway_, cloud_buffet_);
    k.misc[3] = edge_;  // D194
    k.drift[1] = k.drift[2] = k.drift[3] = 0.0f;
    if (sway_ > 0.0f) {
      // A smooth noise of `hz` knots a second (each knot -1 to 1, smoothstep between): its own seed per axis.
      auto noise = [t](double hz, uint32_t seed) {
        const double x = t * hz;
        const double i = std::floor(x);
        const float f = float(x - i);
        auto knot = [seed](int64_t n) {
          uint32_t h = uint32_t(n) * 0x9E3779B1u ^ seed * 0x85EBCA77u;
          h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u, h ^= h >> 15;
          return float(h >> 8) / 8388608.0f - 1.0f;
        };
        const float a = knot(int64_t(i)), b = knot(int64_t(i) + 1);
        return a + (b - a) * f * f * (3.0f - 2.0f * f);
      };
      const float* ry = last_forward_[1];
      const float* rw = last_forward_[2];
      const float ly = std::sqrt(ry[0] * ry[0] + ry[1] * ry[1] + ry[2] * ry[2]);
      const float lw = std::sqrt(rw[0] * rw[0] + rw[1] * rw[1] + rw[2] * rw[2]);
      const float tan_half = ly > 1e-6f && lw > 1e-6f ? std::clamp(lw / ly, 0.1f, 3.0f) : 0.7f;  // (71 degrees: 0.72)
      const float deg = 0.017453293f;
      const float pitch = sway_ * 0.3f * noise(0.8, 1u), yaw = sway_ * 0.3f * noise(1.2, 2u), roll = sway_ * 0.09f * noise(1.0, 3u);
      k.drift[1] = roll * deg;
      k.drift[2] = std::tan(yaw * deg) / (2.0f * tan_half);
      k.drift[3] = std::tan(pitch * deg) / (2.0f * tan_half);
    }
    // D269 (the user, 30 Nov 2026: "We can even add turbulence when flying directly through a cloud"): seated in a
    // vehicle inside a cloud (cloud_buffet_: the cloud's density at the eye, ProbeCloudAtEye), the air's bumps on the
    // view: slower and larger than the storm's shake on foot (2 to 9 Hz; to 0.45% of the view's height, 6 pixels at
    // 1440, and a roll to a fifth of a degree), in bumps that come and go within a second or two, as rough air does.
    if (cloud_buffet_ > 0.0f) {
      const float bump = float(0.55 + 0.45 * (0.6 * std::sin(t * 1.9 + 0.4) + 0.4 * std::sin(t * 3.3 + 2.1)));
      const float bx = float(0.5 * std::sin(t * 13.0 + 0.3) + 0.3 * std::sin(t * 29.0 + 1.7) + 0.2 * std::sin(t * 53.0));
      const float by = float(0.55 * std::sin(t * 11.0 + 1.2) + 0.3 * std::sin(t * 23.0 + 0.5) + 0.15 * std::sin(t * 57.0 + 2.2));
      const float br = float(0.6 * std::sin(t * 9.0 + 2.6) + 0.4 * std::sin(t * 19.0 + 0.9));
      const float c = cloud_buffet_ * bump;
      k.drift[1] += c * 0.0035f * br;
      k.drift[2] += c * 0.0030f * bx;
      k.drift[3] += c * 0.0045f * by;
    }
    // D222: a close strike's shove: a push of up to 1.1% of the view's height away from it (the picture moved the
    // other way), swinging back at 2 Hz and settling within about a second, a little down and a little turned with
    // it, and the thunder's rumble on it (11 Hz, gone in half a second).
    const double ts = t - shove_start_;
    if (shove_amp_ > 0.0f && ts >= 0.0 && ts < kShoveLength) {
      const float e = float(std::exp(-ts * 3.0)) * float(std::min(1.0, (kShoveLength - ts) / 0.2));
      const float tau = 6.2831853f;
      const float swing = float(std::sin(tau * 2.0 * ts)) * e;
      const float rumble = float(std::sin(tau * 11.0 * ts) * std::exp(-ts * 6.0)) * 0.18f;
      const float a = 0.011f * shove_amp_;
      k.drift[2] += -shove_side_ * a * (swing + rumble);
      k.drift[3] += a * 0.45f * (float(std::sin(tau * 2.0 * ts + 0.6)) * e + rumble);
      k.drift[1] += shove_side_ * 0.007f * shove_amp_ * float(std::sin(tau * 1.6 * ts + 0.3)) * e;
      k.drift[0] += e;
    }
    // The Christmas boss's quake (xmas_boss.h BossQuake: its roar, a wave's hit): a heavy rumble of 5 to 14 Hz, to 0.9%
    // of the view's height and a third of a degree of roll, rising in a tenth of a second and dying away over its length.
    float qs = 0.0f;
    double qt = 0.0, ql = 1.0;
    if (BossQuaking(&qs, &qt, &ql)) {
      const float e = float(std::min(1.0, qt / 0.1) * std::pow(std::max(0.0, 1.0 - qt / ql), 1.5));
      const float qx = float(0.5 * std::sin(t * 37.0) + 0.3 * std::sin(t * 61.0 + 1.3) + 0.2 * std::sin(t * 88.0 + 0.4));
      const float qy = float(0.5 * std::sin(t * 31.0 + 2.1) + 0.3 * std::sin(t * 57.0 + 0.6) + 0.2 * std::sin(t * 79.0));
      const float qr = float(0.6 * std::sin(t * 23.0 + 0.9) + 0.4 * std::sin(t * 43.0 + 2.4));
      const float a = qs * e;
      k.drift[1] += a * 0.006f * qr;
      k.drift[2] += a * 0.009f * qx;
      k.drift[3] += a * 0.009f * qy;
      k.drift[0] += a;
    }
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  if (auto* v = lens_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "SkyConstants")) v->Set(constants_);
  if (auto* v = lens_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "sceneTex"))
    v->Set(lens_copy_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (auto* v = lens_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "reflectTex"))
    v->Set(lens_copy_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  {
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    auto set = [&](const char* name, ITextureView* view) {
      if (auto* v = lens_srb_->GetVariableByName(SHADER_TYPE_PIXEL, name)) {
        if (view) v->Set(view);
      }
    };
    set("glassTex", glassy ? glass->mask : none);
    set("worldDepthTex", depthy ? glass->world_depth : none);
    set("viewDepthTex", depthy ? glass->view_depth : none);
    const char* lens_names[4] = {"lensDropTex", "lensDripTex", "frostNormalTex", "frostScatterTex"};  // D451, D452
    for (int i = 0; i < 4; ++i) set(lens_names[i], puddles_.Lens(i) ? puddles_.Lens(i) : none);
  }
  context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(width);
  viewport.Height = float(height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(lens_pso_);
  context->CommitShaderResources(lens_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return true;
}

// The lightning (sky.h): the world's clock in slots (16 s in a storm's first stage down to 5 s in its worst), most
// of them with one flash of one to four strokes, each a sharp light that dies away in a tenth of a second.
namespace {
std::atomic<bool> g_lightning{true};
}
void SetSkyLightning(bool on) { g_lightning.store(on, std::memory_order_relaxed); }
namespace {
// D521: the lightning by the match's storm intensity (native_x_renderer_lightning_step): -1 by the weather (as before),
// 0 none, 1 to 4 Light to Full (WeatherSphere lightning.rs step_stream). The player's own switch still turns it off.
std::atomic<int> g_lightning_step{-1};
}  // namespace
void SetWeatherFixes(bool strike_place, bool voice_shelter) {  // D649
  ws_set_fixes((strike_place ? WS_FIX_STRIKE_PLACE : 0u) | (voice_shelter ? WS_FIX_VOICE_SHELTER : 0u));
}
void SetSkyLightningStep(int step) { g_lightning_step.store(std::clamp(step, -1, 4), std::memory_order_relaxed); }
namespace {
std::atomic<bool> g_parity_lightning{true};  // D440
}
void SetParityLightning(bool on) { g_parity_lightning.store(on, std::memory_order_relaxed); }
// D521: a storm's intensity set, its steps light the sky (the slots' path, as D521 was made on); else D440.
bool ParityLightning() {
  return g_parity_lightning.load(std::memory_order_relaxed) && g_lightning_step.load(std::memory_order_relaxed) < 0;
}
namespace {
std::atomic<bool> g_snow_no_lightning{true};   // D457
std::atomic<float> g_lightning_snow_share{0.0f};
// D1201: Reduce flashing lights thins the strikes the same way, everyone's own way (the seeds are the world clock's), so
// what is seen and heard still agree: a share of them dropped, half at Reduced, three quarters at Minimal.
float LightningSnowShare() {
  const float snow =
      g_snow_no_lightning.load(std::memory_order_relaxed) ? g_lightning_snow_share.load(std::memory_order_relaxed) : 0.0f;
  const int level = FlashLevel();
  return level ? std::max(snow, level == 2 ? 0.75f : 0.5f) : snow;
}
}  // namespace
void SetSnowNoLightning(bool on) { g_snow_no_lightning.store(on, std::memory_order_relaxed); }
void SetLightningSnowShare(float share) {
  g_lightning_snow_share.store(std::isfinite(share) ? std::clamp(share, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
}
bool LightningKept(double at) { return ws_lightning_kept_in_snow(at, LightningSnowShare()); }
float ParityThunderFor(float weather) {
  const float x = std::clamp((weather - 0.6f) / 0.35f, 0.0f, 1.0f);
  return 10.0f * x * x * (3.0f - 2.0f * x);
}
namespace {
std::atomic<bool> g_cloud_shadows{true};  // D214
}  // namespace
void SetCloudShadows(bool on) { g_cloud_shadows.store(on, std::memory_order_relaxed); }
// Community Night 1 (native_x_renderer.h SetDisco): community_show.cpp. The player's lightning setting, for it.
bool SkyLightningOn() { return g_lightning.load(std::memory_order_relaxed); }
#if !NXR_COMMUNITY_EXTENSIONS
void SetSkyDisco(const Disco&) {}  // (built without the show: NXR_COMMUNITY_EXTENSIONS)
Disco DiscoNow() { return Disco{}; }
#endif
// The extensions (layout plan step 7, WeatherSphere's weathersphere/extension.h): this renderer's own features inside
// WeatherSphere's passes, registered once with the host (weathersphere_host.cpp). NXR_COMMUNITY_EXTENSIONS (CMake,
// ON by default): the Community Night show (community_show.cpp) and the night rooms (night_rooms.cpp).
static void SkyExtensions() {
  static std::once_flag once;
  std::call_once(once, [] {
    ws::SetHost(&TheWeatherSphereHost());
#if NXR_COMMUNITY_EXTENSIONS
    ws::Extensions().Add(CommunityShowExtension());
    ws::Extensions().Add(NightRoomsExtension());
#endif
  });
}
// What a fill point tells the extensions: this frame (Sky::Inputs), the sea and the ground fog as Fill has them.
static ws::FillContext ExtensionContext(const Sky::Inputs& in, float sea, float ground) {
  SkyExtensions();
  TheWeatherSphereHost().SetFrame(in, sea);
  ws::FillContext ctx;
  ctx.host = ws::GetHost(), ctx.frame = &in, ctx.sea = sea, ctx.ground_fog = ground;
  ctx.lightning = g_lightning.load(std::memory_order_relaxed);
  return ctx;
}
// An extension's bolt for the fog pass (FillBolt), asked before the storm's own lightning.
static bool ExtensionBolt(const Sky::Inputs& in, float* x, float* z, float* light, uint64_t* seed) {
  return ws::Extensions().Bolt(ExtensionContext(in, 0.0f, 0.0f), x, z, light, seed);
}
// The extensions' GLSL for a point the passes compose at run time ("sky.fog_ps.functions": the show's).
static std::string ExtensionGlsl(const char* point) {
  SkyExtensions();
  std::string s;
  for (const ws::Extension* e : ws::Extensions().All())
    if (const char* g = e->Glsl(point)) s += g;
  return s;
}
namespace {
std::atomic<bool> g_storm_sway{true};
}
void SetStormSway(bool on) { g_storm_sway.store(on, std::memory_order_relaxed); }
// D515: the wind's measured camera shake (native_x_renderer_wind_shake).
std::atomic<bool> g_wind_shake{false};
void SetWindShake(bool on) { g_wind_shake.store(on, std::memory_order_relaxed); }
// D269: a plane buffeted in cloud (native_x_renderer_cloud_buffet), and how strongly now (0 to 1).
std::atomic<bool> g_cloud_buffet_on{true};
std::atomic<float> g_cloud_buffet{0.0f};
void SetCloudBuffet(bool on) { g_cloud_buffet_on.store(on, std::memory_order_relaxed); }
// D277: the physical sky (native_x_renderer_physical_sky).
std::atomic<bool> g_physical_sky{true};
void SetPhysicalSky(bool on) { g_physical_sky.store(on, std::memory_order_relaxed); }
// D293: the clouds' size apart from their base's height, and the rain cloud's state (renderer.cpp's cvars).
namespace {
std::atomic<float> g_cloud_width{kCloudWidthDefault}, g_cloud_depth{kCloudDepthDefault}, g_cloud_rain{-1.0f};
}
void SetCloudSize(float width, float depth, float rain) {
  g_cloud_width.store(width, std::memory_order_relaxed), g_cloud_depth.store(depth, std::memory_order_relaxed);
  g_cloud_rain.store(rain, std::memory_order_relaxed);
}
// D297: the cloud types (renderer.cpp's cvars; SetCloudKinds in sky.h).
namespace {
std::atomic<float> g_cloud_deck{-1.0f}, g_cloud_deck_height{-1.0f}, g_cloud_deck_depth{-1.0f}, g_cloud_shear{-1.0f};
}
void SetCloudKinds(float deck, float deck_height, float deck_depth, float shear) {
  g_cloud_deck.store(deck, std::memory_order_relaxed), g_cloud_deck_height.store(deck_height, std::memory_order_relaxed);
  g_cloud_deck_depth.store(deck_depth, std::memory_order_relaxed), g_cloud_shear.store(shear, std::memory_order_relaxed);
}
// D654: the cloud layers by the weather (renderer.cpp's cvars; SetCloudLayers in sky.h).
namespace {
std::atomic<int> g_cloud_weather{-1};
std::atomic<float> g_cloud_mid{-1.0f}, g_cloud_high{-1.0f};
}
void SetCloudLayers(int weather, float mid, float high) {
  g_cloud_weather.store(weather, std::memory_order_relaxed), g_cloud_mid.store(mid, std::memory_order_relaxed);
  g_cloud_high.store(high, std::memory_order_relaxed);
}
// D662: the date, and the sun's and the moon's places for it (WeatherSphere's cpp/port/celestial.h; sky.h).
namespace {
std::atomic<int> g_date{0}, g_date_carry{0};
std::atomic<float> g_latitude{19.3f};
::weathersphere::SkyPlaces PlacesAt(double hour_in) {
  const double hour = std::fmod(std::fmod(hour_in, 24.0) + 24.0, 24.0);
  const int date = g_date.load(std::memory_order_relaxed);
  // (No date: the stars of 7 August, the day the landings on Guadalcanal began.)
  const double day = (date > 0 ? date - 1 + g_date_carry.load(std::memory_order_relaxed) : 218) + hour / 24.0;
  ::weathersphere::SkyDate at;
  at.latitude = g_latitude.load(std::memory_order_relaxed);
  at.day_of_year = day, at.hour = hour;
  at.moon_age = ::weathersphere::MoonAge1943(day);
  auto places = ::weathersphere::PlaceSky(at);
  // D663: PlaceSky uses east, up, north. On the map +X is west and +Z is north.
  // Keep the quaternion in its original frame. night_rotate converts the view ray.
  static const bool old_night = SkyDefined("OLD_NIGHT_SKY");
  if (!old_night) {
    places.sun[0] = -places.sun[0];
    places.moon[0] = -places.moon[0];
    places.moon_north[0] = -places.moon_north[0];
  }
  return places;
}
float Degrees(double up) { return float(std::asin(std::clamp(up, -1.0, 1.0)) * 180.0 / 3.14159265358979); }
// The hour at which the core's sun (70 degrees at noon) stands as high: its colours go by the height alone.
double HourAsHigh(float el) { return 6.0 + 12.0 / 3.14159265358979 * std::asin(std::clamp(el / 70.0f, -1.0f, 1.0f)); }
// The sun where it really is, and at night less light under a thin moon or none (the user: between today's and a real
// moonless night's, 16 Dec 2026).
SkyLight AtDate(SkyLight l, double hour, const ::weathersphere::SkyPlaces& p) {
  l.sun_elevation = Degrees(p.sun[1]);
  l.sun_turn = -float(std::atan2(p.sun[0], p.sun[2]) * 180.0 / 3.14159265358979);  // (SkyNoonAzimuth is then 0)
  float to[3], power = 1.0f;
  NightLightFrom(hour, to, power);
  const float n = Smooth(4.0f, 12.0f, -l.sun_elevation), key = Lerp(1.0f, power, n), rest = Lerp(1.0f, 0.5f + 0.5f * power, n);
  for (int i = 0; i < 3; ++i) l.key[i] *= key, l.sky[i] *= rest, l.ground[i] *= rest, l.painted[i] *= rest;
  return l;
}
}  // namespace
void SetSkyDate(int date, float latitude, double hour) {
  static double last = -1.0;
  if (g_date.exchange(std::clamp(date, 0, 365), std::memory_order_relaxed) != std::clamp(date, 0, 365))
    g_date_carry.store(0, std::memory_order_relaxed);
  else if (last > 23.0 && hour < 1.0)
    g_date_carry.store(1, std::memory_order_relaxed);
  last = hour;
  g_latitude.store(std::isfinite(latitude) ? std::clamp(latitude, -89.0f, 89.0f) : 19.3f, std::memory_order_relaxed);
}
bool SkyDated() { return g_date.load(std::memory_order_relaxed) > 0; }
void NightLightFrom(double hour, float to[3], float& power) {
  const auto p = PlacesAt(hour);
  // The moon while it is up; as it sets, over to the place opposite the sun, where the night's light always came from.
  const float up = Smooth(-0.02f, 0.18f, float(p.moon[1]));
  float n = 0.0f;
  for (int i = 0; i < 3; ++i) to[i] = Lerp(float(-p.sun[i]), float(p.moon[i]), up), n += to[i] * to[i];
  n = std::sqrt(std::max(n, 1e-6f));
  for (int i = 0; i < 3; ++i) to[i] /= n;
  power = 0.45f + 0.55f * float(p.moon_lit) * up;  // (chosen)
}
// D658: the aurora (SetAurora in sky.h).
namespace {
std::atomic<float> g_aurora{0.0f};
}
void SetAurora(float strength) {
  g_aurora.store(std::isfinite(strength) ? std::clamp(strength, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
}
// D298: the rain map's overrides (renderer.cpp's cvars; SetRainMap in sky.h).
namespace {
std::atomic<float> g_rain_set{-1.0f}, g_wet_set{-1.0f};
}
void SetRainMap(float rain, float wet) {
  g_rain_set.store(rain, std::memory_order_relaxed), g_wet_set.store(wet, std::memory_order_relaxed);
}
// D299: the wind field's override (renderer.cpp's cvar; SetWindLocal in sky.h).
namespace {
std::atomic<float> g_wind_local{-1.0f};
}
void SetWindLocal(float amount) { g_wind_local.store(amount, std::memory_order_relaxed); }
std::atomic<float> g_fog_glow{-1.0f};
void SetFogGlow(float amount) { g_fog_glow.store(amount, std::memory_order_relaxed); }
// D302: the snow's state (renderer.cpp's cvars; SetSnow in sky.h): the temperature and the cover set.
std::atomic<float> g_temperature{15.0f}, g_snow_cover_set{-1.0f};
std::atomic<bool> g_snow_ever{false};  // (Sky::snow_ever_, for FogWanted)
void SetSnow(float temperature, float cover) {
  g_temperature.store(temperature, std::memory_order_relaxed), g_snow_cover_set.store(cover, std::memory_order_relaxed);
}
WsCloudLayers Sky::LayersNow(const Inputs& in, float cover_set, float outside) {
  // The weather told, else worked out: snow under -1 degrees (D302, the Christmas event's too), rain from where it
  // begins to fall, fair under that. Snow lying in the air wins over a rain or a fair sky told.
  int kind = g_cloud_weather.load(std::memory_order_relaxed);
  const bool told = kind >= WS_CLOUDS_FAIR && kind <= WS_CLOUDS_DUST;
  if (!told) kind = in.storm_b[2] > 1.5f ? WS_CLOUDS_HURRICANE : outside >= 0.5f ? WS_CLOUDS_RAIN : WS_CLOUDS_FAIR;
  if (g_temperature.load(std::memory_order_relaxed) < -1.0f && (told ? kind != WS_CLOUDS_DUST : cover_set > 0.5f || outside >= 0.5f)) kind = WS_CLOUDS_SNOW;
  if (kind == WS_CLOUDS_FAIR && outside >= 0.55f) kind = WS_CLOUDS_RAIN;  // (a fair sky told, rain set on its own)
  // How far it has come: the share of the full fall (none at 0.55 of the weather, all at 0.95); the dust, whose weather
  // is none, by its cover (0.70 to 0.85).
  const float weather = std::max(in.match_weather, outside);
  const float amount = kind == WS_CLOUDS_DUST ? (cover_set - 0.70f) / 0.15f : (weather - 0.55f) / 0.40f;
  const WsCloudLayers want = ws_cloud_layers(kind, std::clamp(amount, 0.0f, 1.0f), cover_set);
  const auto now = std::chrono::steady_clock::now();
  const double dt = std::chrono::duration<double>(now - layers_at_).count();
  // (Whole at once the first time, after a while unseen and as the world jumps to a new round; else two thirds of the way
  // in 5 s, so a weather chosen in the match comes over the sky.)
  if (!layers_known_ || dt > 5.0 || layers_snaps_ != in.world_snaps) layers_now_ = want;
  else layers_now_ = ws_cloud_layers_toward(layers_now_, want, float(1.0 - std::exp(-std::max(dt, 0.0) / 5.0)));
  layers_known_ = true, layers_at_ = now, layers_snaps_ = in.world_snaps;
  static auto said = std::chrono::steady_clock::time_point{};
  if (now - said > std::chrono::seconds(10)) {
    said = now;
    static const char* const names[] = {"fair", "rain", "hurricane", "snow", "dust"};
    const WsCloudLayers& l = layers_now_;
    REXLOG_INFO("[native_x_renderer] sky: the cloud layers (D654) for {} ({}) at {:.2f}, the cover set {:.2f}: cumulus {:.2f}; "
                "the low sheet {:.2f}, {:.2f} of the way up, {:.0f} m deep; the middle {:.2f} (sheet {:.2f}); the high "
                "{:.2f} (veil {:.2f})",
                names[kind], told ? "told" : "worked out", std::clamp(amount, 0.0f, 1.0f), cover_set, l.cumulus, l.deck,
                l.deck_base, l.deck_depth, l.mid, l.mid_sheet, l.high, l.high_sheet);
  }
  return layers_now_;
}
// D295: the world's light under the clouds (the upgrade list, 3 Dec 2026: "the world's light follows the sky"; the
// user, of a 95% overcast seen from a height: "With this much coverage, the world should be quite darker, no?"). The
// sun's light on the world (the game's own key colour, SkyLightAt) fell only with the weather's number, and the clouds'
// ground shade takes at most 45% of it (D235, for patchy shade under broken cloud): under a grey overcast the island,
// the carrier's deck and the sea were lit as on a clear afternoon. Now derived from the sky as drawn (the weather
// model the user chose: derived, with an override; not one more multiple of the weather's number):
//  - how much of the direct light the clouds let through to the sea round the eye, along the light, and from straight
//    overhead (Sky::ProbeWorldLight: 64 places 500 m apart, weighed by a Gaussian of 1.2 km round the eye, so a big
//    cloud over the sun is felt and single small ones passing hardly);
//  - the sky's own light as the sky-light cube holds it (D291; Sky::ReadSkyCubeLight: its smallest level, the light
//    on a level surface from the sky above it) against what the palette's clear sky would give;
// both read back a few frames late and followed over about a second and a half. The game's sun is then as much
// weaker as the clouds leave it (whole down to 30% let through, as with broken cloud, where the patchy ground
// shade does the rest; to NXR_WORLD_LIGHT's `least`, 0.15, under a whole overcast), and its sky's light as the cube
// has it in the share of the sky that is cloud (greyer, and as bright as the cloud's foot is: dark under a storm).
// Under a storm, the weather's own dimming and this: the darker of the two, not both. None of it at night (as before).
namespace {
std::atomic<float> g_overcast_set{-1.0f};
std::atomic<float> g_world_sun{1.0f}, g_world_open{1.0f};
std::atomic<float> g_world_sky[3] = {1.0f, 1.0f, 1.0f};
std::atomic<double> g_world_at{-1e9}, g_world_sky_at{-1e9};  // when each was last read (steady clock, s)
double WorldNow() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// NXR_WORLD_LIGHT=<least>,<from>,<to> (a developer's, for tuning): the sun's light left under a whole overcast, and the
// share let through from which it begins to come back and at which it is whole again.
using WorldTune = WsWorldTune;  // least, from, to
const WorldTune& Tune() {
  static const WorldTune t = [] {
    WorldTune w{0.15f, 0.03f, 0.30f};
    if (const char* v = std::getenv("NXR_WORLD_LIGHT"); v && *v) {
      float f[3] = {w.least, w.from, w.to};
      for (int i = 0; i < 3 && *v; ++i) {
        char* e = nullptr;
        const float x = std::strtof(v, &e);
        if (e == v) break;
        f[i] = x;
        v = *e == ',' ? e + 1 : e;
      }
      if (std::isfinite(f[0]) && std::isfinite(f[1]) && std::isfinite(f[2]) && f[2] > f[1] + 0.01f)
        w.least = std::clamp(f[0], 0.0f, 1.0f), w.from = f[1], w.to = f[2];
    }
    return w;
  }();
  return t;
}
// As before: NXR_SKY_DEFINES=OLD_WORLD_LIGHT, or the "before" turn of NXR_WORLD_LIGHT_AB=<seconds> (a developer's: the
// two by turns that long each, a mark in the view's top left, 48 to 64 pixels in: magenta the clouds', cyan before).
bool WorldLightOff() { return SkyDefined("OLD_WORLD_LIGHT"); }
float WorldLightAb() {
  static const float ab = [] {
    const char* v = std::getenv("NXR_WORLD_LIGHT_AB");
    const float s = v ? float(std::atof(v)) : 0.0f;
    return std::isfinite(s) && s > 0.0f ? s : 0.0f;
  }();
  return ab;
}
bool WorldLightOld() {
  static const bool off = WorldLightOff();
  if (off) return true;
  if (WorldLightAb() <= 0.0f) return false;
  static const auto start = std::chrono::steady_clock::now();
  return int64_t(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / WorldLightAb()) % 2 == 1;
}
// on; key, the sun's light the clouds leave the world (1 clear); cloudy, the share of the sky's light that is the
// clouds' (0 clear); sky, the sky's light against a clear sky's.
using WorldLight = WsWorldLight;
WorldLight WorldLightFor(float sun_elevation) {
  WorldLight w{false, 1.0f, 0.0f, {1.0f, 1.0f, 1.0f}};
  if (WorldLightOld()) return w;
  const float set = g_overcast_set.load(std::memory_order_relaxed);
  const bool forced = std::isfinite(set) && set >= 0.0f;
  const double now = WorldNow();
  if (!forced && now - g_world_at.load(std::memory_order_relaxed) > 2.0) return w;  // (none read lately: the sky off)
  const float sun = forced ? 1.0f - std::min(set, 1.0f) : g_world_sun.load(std::memory_order_relaxed);
  const float open = forced ? 1.0f - std::min(set, 1.0f) : g_world_open.load(std::memory_order_relaxed);
  // (None of it at night: SkyLightAt's `direct`. The sky's own light only if it was read lately.)
  const float sky[3] = {g_world_sky[0].load(std::memory_order_relaxed), g_world_sky[1].load(std::memory_order_relaxed),
                        g_world_sky[2].load(std::memory_order_relaxed)};
  const bool sky_read = now - g_world_sky_at.load(std::memory_order_relaxed) < 2.0;
  return ws_world_light(sun, open, sun_elevation, &Tune(), sky_read ? sky : nullptr);
}
// Follows `to` over about a second and a half; the first read taken whole.
float Follow(float was, float to, double dt, bool first) { return ws_follow(was, to, dt, first); }
}  // namespace
bool AuroraGlow(float sun_elevation, double seconds, float out[3]) {
  static const bool off = SkyDefined("NO_AURORA_GLOW") || SkyDefined("NO_AURORA");
  const float s = g_aurora.load(std::memory_order_relaxed), night = Smooth(4.0f, 12.0f, -sun_elevation);
  if (off || s <= 0.0f || night <= 0.0f) return false;
  // The clouds between it and the ground take most of it; as the shader's, it is down as its clock starts again.
  const float open = std::clamp(g_world_open.load(std::memory_order_relaxed), 0.0f, 1.0f);
  const float t = float(std::fmod(std::max(seconds, 0.0), 3600.0));
  const float lull = Smooth(0.0f, 15.0f, t) * (1.0f - Smooth(3585.0f, 3600.0f, t));
  // Over the whole sky its surges and pulses even out to a slow swell (chosen, 15% at the most).
  const float swell = 1.0f + 0.15f * s * (0.6f * std::sin(t * 0.21f) + 0.4f * std::sin(t * 0.083f));
  // Chosen: the strength squared, at 1 two to three times this night's moonlit sky (a real great storm's light passes
  // the full moon's), at 0.45 half as much again, at 0.2 hardly seen.
  const float much = 0.25f * s * s * night * lull * swell * Lerp(0.2f, 1.0f, open);
  static constexpr float kGreen[3] = {0.36f, 1.0f, 0.50f};
  for (int i = 0; i < 3; ++i) out[i] = kGreen[i] * much;
  return true;
}
void SetOvercastLight(float amount) { g_overcast_set.store(amount, std::memory_order_relaxed); }
namespace {
std::atomic<float> g_air_haze_set{-1.0f};  // D296
}  // namespace
void SetAirHaze(float amount) { g_air_haze_set.store(amount, std::memory_order_relaxed); }
namespace {
std::atomic<float> g_haze_set{0.0f}, g_haze_blur{0.0f};  // D444
}  // namespace
void SetHaze(float amount, float blur) {
  g_haze_set.store(std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
  g_haze_blur.store(std::isfinite(blur) ? std::clamp(blur, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
}
// SkyLight is WsSkyLight's layout (the time of day's light is the Rust core's, sky.rs).
static_assert(sizeof(SkyLight) == sizeof(WsSkyLight) && offsetof(SkyLight, painted) == offsetof(WsSkyLight, painted) &&
                  offsetof(SkyLight, sea) == offsetof(WsSkyLight, sea),
              "SkyLight is WsSkyLight's layout");
static SkyLight FromWs(const WsSkyLight& w) {
  SkyLight l;
  std::memcpy(&l, &w, sizeof(l));
  return l;
}
SkyLight SkyLightUnderClouds(double hour, float weather) {
  if (SkyDated()) {  // D662
    const auto p = PlacesAt(hour);
    const double high = HourAsHigh(Degrees(p.sun[1]));
    const WsSkyLight out = ws_sky_light_at(high, weather);
    const WorldLight w = WorldLightFor(out.sun_elevation);
    return AtDate(FromWs(w.on ? ws_sky_light_under_clouds(&out, high, weather, &w) : out), hour, p);
  }
  const WsSkyLight out = ws_sky_light_at(hour, weather);
  const WorldLight w = WorldLightFor(out.sun_elevation);
  if (!w.on) return FromWs(out);
  // The weather's own dimming or the clouds' as drawn, the darker of the two (blended in over 0.08 of the sun's
  // light): a clear sky, the night and the weather without cloud overhead are exactly as before.
  return FromWs(ws_sky_light_under_clouds(&out, hour, weather, &w));
}

// D277: kCommon's phys_sky and ps_to_sun again, on the CPU, for the palette: the Rust core's (sky.rs), with the same
// constants and steps as the GLSL (change one and change the other).
float ToSrgb(float c) { return ws_to_srgb(c); }
float CloudBuffet() { return g_cloud_buffet.load(std::memory_order_relaxed); }
void SetEyeOnFoot(bool on_foot) { g_eye_on_foot.store(on_foot, std::memory_order_relaxed); }
void SetEyeInWorld(bool in_world) { g_eye_in_world.store(in_world, std::memory_order_relaxed); }
// When a first person weapon was last drawn (DrawPath: a draw with the weapon's own projection): the steady clock's
// count. A soldier on foot who is alive holds something; the camera of his death does not.
std::atomic<int64_t> g_first_person_weapon_at{0};
void NoteFirstPersonWeaponDrawn() {
  g_first_person_weapon_at.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
}
namespace {
std::atomic<bool> g_sea_reflection{true};
}
void SetSeaReflection(bool on) { g_sea_reflection.store(on, std::memory_order_relaxed); }
bool SeaReflection() { return g_sea_reflection.load(std::memory_order_relaxed); }
float Sky::SunDiscLight() const {
  if (last_fill_.size() != sizeof(SkyConstantBlock)) return 0.0f;
  SkyConstantBlock k;
  std::memcpy(&k, last_fill_.data(), sizeof(k));
  if (k.sun_color[3] > 0.5f) return 0.0f;  // the night
  return (0.299f * k.sun_color[0] + 0.587f * k.sun_color[1] + 0.114f * k.sun_color[2]) * 6.0f * k.sun_dir[3] * k.view[2];
}
namespace {
std::atomic<bool> g_horizon_haze{true};
}
void SetHorizonHaze(bool on) { g_horizon_haze.store(on, std::memory_order_relaxed); }
bool HorizonHaze() { return g_horizon_haze.load(std::memory_order_relaxed); }

namespace {
// The lightning is the Rust core's (lightning.rs; D192, D208, D211, D212, D213, D225, D232): every slot's flash, the
// strikes and the bolts' shapes from the world's clock and fixed seeds, so every player sees the same.
// One slot's flash, if it has one: when it starts on the world's clock, its strokes' strengths, where it is, a bolt to
// the ground or not, its shape's seed.
using SlotFlash = WsSlotFlash;
// D208: where the strikes may fall: the storm, the middle of the eye's 4 km square (the strikes' offsets are from
// there), and where the players are gathered (the game's, SetPlayerGroups). Set each frame (renderer.cpp).
std::mutex g_strike_mutex;
WsStrikeWorld g_strike{storm::ToWs(storm::Storm{}), {}, {}, 0};
WsStrikeWorld StrikeContext() {
  std::lock_guard lock(g_strike_mutex);
  return g_strike;
}

// D232: the strikes by the clouds' mass (renderer.cpp tells): where a storm's gathered cloud is, not its drawn look.
std::atomic<bool> g_strike_by_mass{false};
bool FlashInSlot(int64_t s, double period, float storm, SlotFlash& f) {
  const WsStrikeWorld w = StrikeContext();
  return ws_flash_in_slot(s, period, storm, &w, g_strike_by_mass.load(std::memory_order_relaxed), &f) &&
         LightningKept(f.at);  // D457
}

// D192: a bolt's channel (Beachhead's _build_bolt, _jag), and D211's in the clouds: each piece its two ends (world),
// its half width (metres), how bright it is.
using BoltPiece = WsBoltPiece;
constexpr int kBoltPieces = WS_BOLT_PIECES;
std::vector<BoltPiece> BoltShape(uint64_t seed, const float foot[3], float base, float dist) {
  std::vector<BoltPiece> pieces(kBoltPieces);
  pieces.resize(ws_bolt_shape(seed, foot, base, dist, pieces.data(), uint32_t(pieces.size())));
  return pieces;
}
std::vector<BoltPiece> CrawlerShape(uint64_t seed, const float start[3], float dist) {
  std::vector<BoltPiece> pieces(kBoltPieces);
  pieces.resize(ws_crawler_shape(seed, start, dist, pieces.data(), uint32_t(pieces.size())));
  return pieces;
}
// How bright the bolt is dt seconds into its flash (0: no bolt now).
float BoltLight(const SlotFlash& f, double dt) { return ws_bolt_light(&f, dt); }

// The flashes that may be lit at `seconds` (this slot's and the one before), newest first: by the weather's slots, or
// D521's step's streams (a distant flash is only heard: never drawn or felt). At most four.
int RecentFlashes(double seconds, float weather, SlotFlash out[4]) {
  if (seconds < 0.0) return 0;
  int n = 0;
  if (const int step = g_lightning_step.load(std::memory_order_relaxed); step >= 0) {
    const WsStrikeWorld w = StrikeContext();
    const bool by_mass = g_strike_by_mass.load(std::memory_order_relaxed);
    for (int i = 0; i < 2; ++i) {
      double period = 0.0;
      const int kind = ws_step_stream(step, i, &period);
      if (kind == WS_STREAM_OFF || kind == WS_STREAM_DISTANT) continue;
      const int64_t slot = int64_t(seconds / period);
      for (int64_t s = slot; s >= slot - 1 && s >= 0; --s)
        if (ws_flash_in_step_slot(step, i, s, &w, by_mass, &out[n])) ++n;
    }
    return n;
  }
  const float storm = Smooth(0.6f, 0.95f, weather);
  if (storm <= 0.0f) return 0;
  const double period = Lerp(16.0f, 5.0f, storm);
  const int64_t slot = int64_t(seconds / period);
  for (int64_t s = slot; s >= slot - 1 && s >= 0; --s)
    if (FlashInSlot(s, period, storm, out[n])) ++n;
  return n;
}
}  // namespace

void SetStrikeWorld(const storm::Storm& storm, float square_x, float square_z) {
  std::lock_guard lock(g_strike_mutex);
  g_strike.storm = storm::ToWs(storm), g_strike.square[0] = square_x, g_strike.square[1] = square_z;
}
void SetStrikeByMass(bool on) { g_strike_by_mass.store(on, std::memory_order_relaxed); }
void SetStrikeGroups(const float* xz, uint32_t count) {
  std::lock_guard lock(g_strike_mutex);
  g_strike.count = int(std::min<uint32_t>(xz ? count : 0, 8));
  for (int i = 0; i < g_strike.count * 2; ++i) g_strike.groups[i] = xz[i];
}

namespace {
// D441: the measured strikes given to the thunder lately (their start and thunder volume), for ParityThunderOf.
std::mutex g_parity_thunder_mutex;
std::pair<double, float> g_parity_thunder[8] = {};
int g_parity_thunder_next = 0;
}  // namespace
bool ParityThunderOf(double at, float* volume) {
  std::lock_guard lock(g_parity_thunder_mutex);
  for (const auto& t : g_parity_thunder)
    if (t.first == at && at != 0.0) {
      if (volume) *volume = t.second;
      return true;
    }
  return false;
}

// D512 (native_x_renderer.h): the weather's sounds' thunder driver, the measured thunder value over 10, none with the
// player's lightning off, thinned with D457 as the strikes are (a share of them kept: the rate's square root).
float ThunderDriver(float weather) {
  if (!g_lightning.load(std::memory_order_relaxed)) return 0.0f;
  if (g_lightning_step.load(std::memory_order_relaxed) == 0) return 0.0f;  // D521: no lightning step, no rumble
  const float share = std::clamp(LightningSnowShare(), 0.0f, 1.0f);
  return std::clamp(ParityThunderFor(weather) / 10.0f, 0.0f, 1.0f) * std::sqrt(1.0f - share);
}
uint32_t LightningStrikes(double from, double to, float weather, LightningStrike* out, uint32_t max) {
  if (!g_lightning.load(std::memory_order_relaxed) || !out || max == 0) return 0;
  // D440: the measured strikes that start after `from` and by `to` (each lives some two seconds, so those alive at
  // `to` hold every one since a look a frame or so before), where their bolts are drawn; bolts to the ground.
  if (ParityLightning()) {
    WsParityStrike st[2];
    const uint32_t n = ws_parity_strikes(to, ParityThunderFor(weather), st);
    uint32_t written = 0;
    for (uint32_t i = n; i-- > 0 && written < max;) {
      if (!(st[i].start > from && st[i].start <= to) || !LightningKept(st[i].start)) continue;  // (D457)
      float place[3], eye[3];
      if (!renderer::ParityStrikeAt(st[i], place, eye)) continue;
      LightningStrike& o = out[written++];
      o.at = st[i].start, o.strokes = 1, o.strength = 1.0f, o.bolt = true;
      o.x = place[0] - std::round(eye[0] / 4000.0f) * 4000.0f, o.z = place[2] - std::round(eye[2] / 4000.0f) * 4000.0f;
      std::lock_guard lock(g_parity_thunder_mutex);
      g_parity_thunder[g_parity_thunder_next] = {st[i].start, st[i].thunder_volume};
      g_parity_thunder_next = (g_parity_thunder_next + 1) % 8;
    }
    return written;
  }
  static_assert(sizeof(LightningStrike) == sizeof(WsLightningStrike) &&
                    offsetof(LightningStrike, strokes) == offsetof(WsLightningStrike, strokes) &&
                    offsetof(LightningStrike, bolt) == offsetof(WsLightningStrike, bolt),
                "LightningStrike is WsLightningStrike's layout");
  const WsStrikeWorld w = StrikeContext();
  const int step = g_lightning_step.load(std::memory_order_relaxed);  // D521
  const uint32_t n = step >= 0 ? ws_step_strikes(step, from, to, &w, g_strike_by_mass.load(std::memory_order_relaxed),
                                                 reinterpret_cast<WsLightningStrike*>(out), max)
                               : ws_lightning_strikes(from, to, weather, &w, g_strike_by_mass.load(std::memory_order_relaxed),
                                                      reinterpret_cast<WsLightningStrike*>(out), max);
  uint32_t kept = 0;  // (D457: those kept in the snow)
  for (uint32_t i = 0; i < n; ++i)
    if (LightningKept(out[i].at)) out[kept++] = out[i];
  return kept;
}

namespace {
SkyFlash SkyFlashRaw(double seconds, float weather);
}

// D1201: with Reduce flashing lights, the flash as the mean of the last 0.4 s of it (its strokes and their 10 Hz flicker
// become one swell that rises over a few tenths of a second), at 40% (Reduced) or 20% (Minimal) of its light; where it
// lights stays the strike's. Every caller (the scene's light, the clouds and fog) takes the same.
SkyFlash SkyFlashAt(double seconds, float weather) {
  const int level = FlashLevel();
  if (!level) return SkyFlashRaw(seconds, weather);
  SkyFlash out = SkyFlashRaw(seconds, weather);
  constexpr int kTaps = 8;
  float sum = out.light;
  for (int i = 1; i < kTaps; ++i) {
    const SkyFlash at = SkyFlashRaw(seconds - 0.4 * double(i) / double(kTaps - 1), weather);
    sum += at.light;
    if (out.light <= 0.0f && at.light > 0.0f) out.x = at.x, out.z = at.z;
  }
  out.light = sum / float(kTaps) * (level == 2 ? 0.2f : 0.4f);
  return out;
}

namespace {
SkyFlash SkyFlashRaw(double seconds, float weather) {
  SkyFlash out;
  if (!g_lightning.load(std::memory_order_relaxed)) return out;
  // NXR_FLASH=1 (a developer's check): one flash held on, 5 km off.
  static const bool held = [] {
    const char* v = std::getenv("NXR_FLASH");
    return v && *v == '1';
  }();
  if (held) return {1.0f, 3500.0f, 3500.0f};
  // D440: the measured strikes' flash (strikes.rs flash_light), where their bolts are drawn; the brighter of the two.
  if (ParityLightning()) {
    WsParityStrike st[2];
    const uint32_t n = ws_parity_strikes(seconds, ParityThunderFor(weather), st);
    for (uint32_t i = 0; i < n; ++i) {
      if (!LightningKept(st[i].start)) continue;  // (D457)
      const float light = ws_parity_flash_light(&st[i], seconds);
      float place[3], eye[3];
      if (light <= out.light || !renderer::ParityStrikeAt(st[i], place, eye)) continue;
      out.light = light;
      out.x = place[0] - std::round(eye[0] / 4000.0f) * 4000.0f, out.z = place[2] - std::round(eye[2] / 4000.0f) * 4000.0f;
    }
    return out;
  }
  const WsStrikeWorld w = StrikeContext();
  const int step = g_lightning_step.load(std::memory_order_relaxed);  // D521
  const WsSkyFlash f =
      step >= 0 ? ws_step_sky_flash_at(step, seconds, &w, g_strike_by_mass.load(std::memory_order_relaxed))
                : ws_sky_flash_at_snow(seconds, weather, &w, g_strike_by_mass.load(std::memory_order_relaxed),
                                       LightningSnowShare());  // (D457)
  out.light = f.light, out.x = f.x, out.z = f.z;
  return out;
}
}  // namespace

// The same time of day as Apply's (the sun's elevation and what follows from it), for the game's own light.
SkyLight SkyLightAt(double hour_in, float weather) {
  if (SkyDated()) {  // D662
    const auto p = PlacesAt(hour_in);
    return AtDate(FromWs(ws_sky_light_at(HourAsHigh(Degrees(p.sun[1])), weather)), hour_in, p);
  }
  return FromWs(ws_sky_light_at(hour_in, weather));
}

// D292: the clouds' light cache's compute shader: the constants, the noises, the storm's look and the clouds' density.
static std::string CloudLightSource() {
  return std::string(kCommonBlock) + kCommonNoise + storm::kGlsl + kCloudLightBindings + kCloudShared + kCloudLightCS;
}
// D298: the rain map's compute shader: the same, with its own bindings.
static std::string RainMapSource() {
  return std::string(kCommonBlock) + kCommonNoise + storm::kGlsl + kRainMapBindings + kCloudShared + kRainMapCS;
}
// D299: the wind map's compute shader: the constants, the terrain's height and its own bindings.
static std::string WindMapSource() {
  return std::string(kCommonBlock) + kWindMapBindings + kTerrainRead + kWindMapCS;
}
static std::string SnowShelterSource() {  // D495
  return std::string(kCommonBlock) + kSnowShelterBindings + kTerrainRead + kSnowShelterCS;
}

// D622 (tests): a file's whole text ("" without one).
static std::string ReadTextFile(const char* path) {
  std::string out;
  if (FILE* f = path && *path ? std::fopen(path, "rb") : nullptr) {
    char buf[65536];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) out.append(buf, n);
    std::fclose(f);
  }
  return out;
}
static void WriteTextFile(const char* path, const std::string& text) {
  if (FILE* f = path && *path ? std::fopen(path, "wb") : nullptr) {
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
  }
}
// D622 (tests): each of `from`'s pixel shader resources set on `to` by name (a reference shader's binding).
static void CopyBindings(IShaderResourceBinding* from, IShaderResourceBinding* to) {
  const Uint32 nv = from->GetVariableCount(SHADER_TYPE_PIXEL);
  for (Uint32 i = 0; i < nv; ++i) {
    IShaderResourceVariable* v = from->GetVariableByIndex(SHADER_TYPE_PIXEL, i);
    if (!v) continue;
    ShaderResourceDesc rd;
    v->GetResourceDesc(rd);
    IShaderResourceVariable* r = to->GetVariableByName(SHADER_TYPE_PIXEL, rd.Name);
    if (!r) continue;
    for (Uint32 e = 0; e < rd.ArraySize; ++e)
      if (IDeviceObject* o = v->Get(e)) r->SetArray(&o, e, 1);
  }
}

// D623: the fog pass's variants. Which of kFogPS's parts this frame's constants leave out for every pixel (its FV_
// switches, fog_ps.glsl), worked out from the same constants as the pass reads them, the same way; only where it is
// certain (a NaN or an edge case: the part is kept). 0: none, the whole pass.
enum : uint32_t {
  kFvSurf = 1u << 0, kFvShafts = 1u << 1, kFvRain = 1u << 2, kFvFlakes = 1u << 3, kFvSnowLying = 1u << 4,
  kFvWet = 1u << 5, kFvSea = 1u << 6, kFvBolt = 1u << 7, kFvWindFog = 1u << 8, kFvDebug = 1u << 9, kFvCount = 10
};
// D637: the snow split's two programs (not of the frame's constants: Sky::Fog asks for them): the lying snow's own pass
// (the other parts all out) and the pass that reads it (the lying snow out).
constexpr uint32_t kFvSnowOut = 1u << 10, kFvSnowRead = 1u << 11;
constexpr uint32_t kFvAllButSnow = kFvSurf | kFvShafts | kFvRain | kFvFlakes | kFvWet | kFvSea | kFvBolt | kFvWindFog | kFvDebug;
static const char* const kFvNames[kFvCount] = {"FV_SURF", "FV_SHAFTS", "FV_RAIN", "FV_FLAKES", "FV_SNOW_LYING",
                                               "FV_WET", "FV_SEA", "FV_BOLT", "FV_WIND_FOG", "FV_DEBUG"};
constexpr TEXTURE_FORMAT kSnowOutFormat = TEX_FORMAT_RGBA16_FLOAT;  // D637: the snow pass's two targets
static uint32_t FogVariantKey(const SkyConstantBlock& k) {
  auto glsl_mod = [](float x, float y) { return x - y * std::floor(x / y); };
  const int fog_off = int(k.bolt[3] + 0.5f);  // (fog_ps.glsl's fog_off)
  const bool mass = k.mass_w[3] > 0.5f;
  const bool rain_map_on = glsl_mod(k.rain_map[3], 2.0f) > 0.5f && k.mass_w[3] < 0.5f;
  // rain_now before the snow's share is taken from it: none for certain (0, or not over 0) where
  const bool no_rain = mass ? k.mass_b[0] == 0.0f : rain_map_on ? k.rain_map_b[3] == 0.0f : k.fog_b[3] <= 0.0f;
  const bool share_known = !std::isnan(k.snow[0]);
  const float snow_share = k.snow[2] > 0.5f ? std::clamp(k.snow[0], 0.0f, 1.0f) : 0.0f;
  const float shafts_now = mass ? k.mass_b[0] : rain_map_on ? k.rain_map_d[3] : k.fog_b[1];
  const bool flakes_none = (fog_off & 4096) != 0 && glsl_mod(std::floor(k.precip_c[0] / 65536.0f), 2.0f) > 0.5f;
  uint32_t key = 0;
  if (!(k.surf[3] > 0.5f && k.terr[2] > 0.5f)) key |= kFvSurf;
  if ((fog_off & 16) != 0 || shafts_now <= 0.0f) key |= kFvShafts;
  // (All of it snow: rain_now - rain_now x 1 is 0.)
  if ((fog_off & 32) != 0 || no_rain || (share_known && snow_share == 1.0f)) key |= kFvRain;
  if ((fog_off & 32) != 0 || no_rain || (share_known && snow_share == 0.0f) || flakes_none) key |= kFvFlakes;
  if (!(k.snow[2] > 0.5f && k.snow_b[2] > 0.5f && rain_map_on)) key |= kFvSnowLying;
  if (!rain_map_on) key |= kFvWet;
  if (!(k.ssr[0] > 0.0f && k.fog_b[2] > 0.5f) || (fog_off & 64) != 0) key |= kFvSea;
  if (!(k.bolt[0] > 0.5f)) key |= kFvBolt;
  if (!(k.wind_fog[0] > 0.0f && k.ground_w[3] > 0.5f)) key |= kFvWindFog;
  const float debug_at = k.view[3] + 0.5f;  // (int() of it 0)
  if (debug_at > -1.0f && debug_at < 1.0f && !(k.ground_f2[2] > 0.5f)) key |= kFvDebug;
  return key;
}
// D2212 (perf-ally-1219): a variant's key holds the pass's flags too (bolt.w, the program's: what the settings and the
// tests turn on and off, fog_ps.glsl's FOG_FLAGS), plus one, over bit 32 (0 there: the flags read from the constants,
// NXR_FOG_FLAGS=0, a developer's). They are the same for every frame until a setting changes: given as a constant,
// the parts they turn off are compiled out and those they leave on need no test, the same result.
static uint64_t FogVariantFlagsKey(const SkyConstantBlock& k) {
  static const bool flags_const = [] {
    const char* v = std::getenv("NXR_FOG_FLAGS");
    return !(v && *v == '0');
  }();
  const float f = k.bolt[3] + 0.5f;
  if (!flags_const || !(f >= 0.0f && f < 2147483648.0f)) return 0;
  return (uint64_t(uint32_t(int(f))) + 1) << 32;
}
static std::string FogVariantDefines(uint64_t key) {
  std::string out;
  if (const uint64_t flags = key >> 32) out += "#define FOG_FLAGS " + std::to_string(int64_t(flags) - 1) + "\n";
  for (uint32_t i = 0; i < kFvCount; ++i)
    if (key & (1u << i)) out += std::string("#define ") + kFvNames[i] + " false\n";
  if (key & kFvSnowOut) out += "#define FV_SNOW_OUT true\n#define FV_SNOW_OUT_DECL 1\n";  // D637
  if (key & kFvSnowRead) out += "#define FV_SNOW_READ true\n#define FV_SNOW_READ_DECL 1\n";
  return out;
}
static std::string FogVariantNames(uint64_t key) {
  std::string out;
  for (uint32_t i = 0; i < kFvCount; ++i)
    if (key & (1u << i)) out += (out.empty() ? "" : " ") + std::string(kFvNames[i] + 3);
  if (key & kFvSnowOut) out += " | the lying snow's own pass";  // D637
  if (key & kFvSnowRead) out += " | the lying snow read from its pass";
  if (const uint64_t flags = key >> 32) out += " | flags " + std::to_string(int64_t(flags) - 1);  // D2212
  return out;
}

// D624: the clouds' march's variants. Which of its parts (its CV_ switches: cloud_shared.glsl's cloud_density and
// cloud_ps.glsl) the constants of the view's march leave out for every texel, worked out as the shader reads them
// (a NaN: the comparison false there and here, so the part is off in both). 0: none, the whole march. The view's
// march only: the shadow map's, the probes' and the sky cube's draws keep the whole program (their modes are among
// the parts a variant leaves out).
// (Not the storm field (storm_c.x): its block compiled out moves the march's rounding, some hundreds of texels a frame
// on NVIDIA, though it runs for none of them; with it kept every variant checked bit-identical.)
enum : uint32_t {
  kCvMass = 1u << 0, kCvHurricane = 1u << 1, kCvRainCell = 1u << 2, kCvWakes = 1u << 3,
  kCvFlash = 1u << 4, kCvMaps = 1u << 5, kCvCube = 1u << 6, kCvCount = 7
};
static const char* const kCvNames[kCvCount] = {"CV_MASS", "CV_HURRICANE", "CV_RAIN_CELL",
                                               "CV_WAKES", "CV_FLASH", "CV_MAPS", "CV_CUBE"};
static uint32_t CloudVariantKey(const SkyConstantBlock& k) {
  const int modes = int(k.bolt[3] + 0.5f);
  uint32_t key = 0;
  if (!(k.mass_w[3] > 0.5f)) key |= kCvMass;
  if (!(k.storm_b[2] > 1.5f && k.storm_b[2] < 2.5f)) key |= kCvHurricane;
  if (!(k.cloud_kinds[1] < 1.5f)) key |= kCvRainCell;
  if (!(k.wake_n[0] > 0.5f)) key |= kCvWakes;
  if (!(k.flash[3] > 0.0f)) key |= kCvFlash;
  if (!(k.world_light[3] > 0.5f) && (modes & (8 | 16)) == 0) key |= kCvMaps;
  if (!(k.sky_cube[0] > 0.5f)) key |= kCvCube;
  return key;
}
static std::string CloudVariantDefines(uint32_t key) {
  std::string out;
  for (uint32_t i = 0; i < kCvCount; ++i)
    if (key & (1u << i)) out += std::string("#define ") + kCvNames[i] + " false\n";
  return out;
}
static std::string CloudVariantNames(uint32_t key) {
  std::string out;
  for (uint32_t i = 0; i < kCvCount; ++i)
    if (key & (1u << i)) out += (out.empty() ? "" : " ") + std::string(kCvNames[i] + 3);
  return out;
}

int TestSkyShaders() {
  return int(CompileGlsl(GlslStage::kVertex, kVS, "sky VS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + storm::kGlsl + kCloudBindings + kCloudShared + kCloudPS), "sky clouds PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kResolvePS), "sky clouds resolve PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kSkyPS), "sky PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kOverPS), "sky clouds over PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kFogShared + kFogClouds + kCloudShadowRead + kFogTerrain + kTerrainRead + kWindRead + storm::kGlsl + kCloudShared + ExtensionGlsl("sky.fog_ps.functions") + kFogPS), "sky fog PS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, std::string(kCommonBlock) + kCloudShadowRead + kFroxelCS, "sky froxel CS").empty()) +  // D290
         int(CompileGlsl(GlslStage::kCompute, CloudLightSource(), "sky clouds' light CS").empty()) +  // D292
         int(CompileGlsl(GlslStage::kCompute, RainMapSource(), "sky rain map CS").empty()) +  // D298
         int(CompileGlsl(GlslStage::kCompute, WindMapSource(), "sky wind map CS").empty()) +  // D299
         int(CompileGlsl(GlslStage::kCompute, SnowShelterSource(), "sky snow shelter CS").empty()) +  // D495
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kFogShared + kSeaPS), "sky sea PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kLensPS), "sky lens PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kWetPS), "sky wet PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kShadowBlurPS), "sky shadow blur PS").empty()) +  // D289
         int(CompileGlsl(GlslStage::kPixel, WithSafeFetch(std::string(kCommon) + kGlowPS), "sky fog glow PS").empty());  // D301
}

Sky::~Sky() {
  if (noise_thread_.joinable()) noise_thread_.join();
}

bool Sky::Load(IRenderDevice* device) {
  device_ = device;
  vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer sky VS");
  {
    const std::string cloud_src = std::string(kCommon) + storm::kGlsl + kCloudBindings + kCloudShared + kCloudPS;
    cloud_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, cloud_src, "NativeXRenderer sky clouds PS");
    cloud_variants_.clear();  // D624 (each waited for while it is made)
    cloud_src_ = cloud_src;
    // D622 (tests): BF_CLOUD_DUMP_SRC=<file> writes the march's whole source; BF_CLOUD_CHECK_REF=<file> compiles one.
    WriteTextFile(std::getenv("BF_CLOUD_DUMP_SRC"), cloud_src);
    if (const char* v = std::getenv("BF_CLOUD_CHECK_REF"); v && *v) {
      const std::string ref = ReadTextFile(v);
      if (!ref.empty()) cloud_ref_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, ref, "NativeXRenderer sky clouds PS (reference)");
      REXLOG_INFO("[native_x_renderer] sky: clouds check's reference {} ({} bytes): {}", v, ref.size(), cloud_ref_ps_ ? "made" : "NOT made");
    }
  }
  resolve_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kResolvePS, "NativeXRenderer sky clouds resolve PS");
  sky_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kSkyPS, "NativeXRenderer sky PS");
  over_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kOverPS, "NativeXRenderer sky clouds over PS");
  {
    const std::string fog_src = std::string(kCommon) + kFogShared + kFogClouds + kCloudShadowRead + kFogTerrain + kTerrainRead + kWindRead +
                                storm::kGlsl + kCloudShared + ExtensionGlsl("sky.fog_ps.functions") + kFogPS;
    fog_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, fog_src, "NativeXRenderer sky fog PS");
    fog_variants_.clear();  // D623 (each waited for while it is made)
    fog_src_ = fog_src;
    // D622 (tests): BF_FOG_DUMP_SRC=<file> writes the fog pass's whole source; BF_FOG_CHECK_REF=<file> (with
    // BF_FOG_CHECK=2) compiles such a file as the reference the check draws after this one.
    WriteTextFile(std::getenv("BF_FOG_DUMP_SRC"), fog_src);
    if (const char* v = std::getenv("BF_FOG_CHECK_REF"); v && *v) {
      const std::string ref = ReadTextFile(v);
      if (!ref.empty()) fog_ref_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, ref, "NativeXRenderer sky fog PS (reference)");
      REXLOG_INFO("[native_x_renderer] sky: fog check's reference {} ({} bytes): {}", v, ref.size(), fog_ref_ps_ ? "made" : "NOT made");
    }
  }
  // D290 (without it the fog pass draws the haze as before: DrawFroxels)
  froxel_cs_ = MakeShader(device, SHADER_TYPE_COMPUTE, std::string(kCommonBlock) + kCloudShadowRead + kFroxelCS, "NativeXRenderer sky froxel CS");
  // D292 (without it the march takes its own light steps as before: PrepareCloudLight)
  cloud_light_cs_ = MakeShader(device, SHADER_TYPE_COMPUTE, CloudLightSource(), "NativeXRenderer sky clouds' light CS");
  // D298 (without it the rain and the wetness follow the weather at the eye as before: PrepareRainMap)
  rain_map_cs_ = MakeShader(device, SHADER_TYPE_COMPUTE, RainMapSource(), "NativeXRenderer sky rain map CS");
  // D299 (without it the wind is the match's alike everywhere, with its gusts: PrepareWindMap)
  wind_map_cs_ = MakeShader(device, SHADER_TYPE_COMPUTE, WindMapSource(), "NativeXRenderer sky wind map CS");
  shelter_cs_ = MakeShader(device, SHADER_TYPE_COMPUTE, SnowShelterSource(), "NativeXRenderer sky snow shelter CS");  // D495
  trail_cs_ = MakeShader(device, SHADER_TYPE_COMPUTE, kSnowTrailCS, "NativeXRenderer sky snow trail CS");  // D501
  sea_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kFogShared + kSeaPS, "NativeXRenderer sky sea PS");
  lens_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kLensPS, "NativeXRenderer sky lens PS");
  wet_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kWetPS, "NativeXRenderer sky wet PS");
  // D289 (without it the fog pass reads the shadow map as drawn, as with OLD_SHADOW_EDGE: SoftenCloudShadow)
  shadow_blur_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kShadowBlurPS, "NativeXRenderer sky shadow blur PS");
  // D301 (without it the fog pass has no glow, as with OLD_FOG_GLOW: DrawGlow)
  glow_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, std::string(kCommon) + kGlowPS, "NativeXRenderer sky fog glow PS");
  BufferDesc constants;
  constants.Name = "NativeXRenderer sky constants";
  constants.Size = sizeof(SkyConstantBlock);
  constants.Usage = USAGE_DYNAMIC;
  constants.BindFlags = BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(constants, nullptr, &constants_);
  if (!vs_ || !cloud_ps_ || !resolve_ps_ || !sky_ps_ || !over_ps_ || !fog_ps_ || !sea_ps_ || !lens_ps_ || !wet_ps_ || !constants_) {
    REXLOG_ERROR("[native_x_renderer] sky: its passes could not be set up");
    failed_ = true;
    return false;
  }
  noise_thread_ = std::thread([this] {
    const auto t0 = std::chrono::steady_clock::now();
    shape_mips_.push_back(ShapeVolume(kShapeSize, 1942));
    for (uint32_t size = kShapeSize; size > 4; size /= 2) shape_mips_.push_back(HalveVolume(shape_mips_.back(), size));
    detail_mips_.push_back(DetailVolume(kDetailSize, 1943));
    for (uint32_t size = kDetailSize; size > 4; size /= 2) detail_mips_.push_back(HalveVolume(detail_mips_.back(), size));
    weather_data_ = WeatherMap(kWeatherSize, 1944);
    uint64_t sum[4] = {};
    uint8_t lo[4] = {255, 255, 255, 255}, hi[4] = {};
    const auto& s0 = shape_mips_[0];
    for (size_t i = 0; i < s0.size(); ++i) sum[i & 3] += s0[i], lo[i & 3] = std::min(lo[i & 3], s0[i]), hi[i & 3] = std::max(hi[i & 3], s0[i]);
    const double n = double(s0.size() / 4);
    REXLOG_INFO("[native_x_renderer] sky: the cloud noise made in {:.1f} s; the shape's channels mean {:.0f} {:.0f} {:.0f} "
                "{:.0f}, from {} {} {} {} to {} {} {} {}",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), sum[0] / n, sum[1] / n,
                sum[2] / n, sum[3] / n, lo[0], lo[1], lo[2], lo[3], hi[0], hi[1], hi[2], hi[3]);
    noise_ready_.store(true, std::memory_order_release);
  });
  return true;
}

bool Sky::MakeTextures() {
  if (noise_thread_.joinable()) noise_thread_.join();
  auto volume = [&](const char* name, uint32_t size, const std::vector<std::vector<uint8_t>>& mips,
                    RefCntAutoPtr<ITexture>& out) {
    TextureDesc desc;
    desc.Name = name;
    desc.Type = RESOURCE_DIM_TEX_3D;
    desc.Width = desc.Height = desc.Depth = size;
    desc.Format = TEX_FORMAT_RGBA8_UNORM;
    desc.MipLevels = uint32_t(mips.size());
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    std::vector<TextureSubResData> levels(mips.size());
    for (size_t i = 0; i < mips.size(); ++i) {
      const uint32_t n = size >> i;
      levels[i].pData = mips[i].data();
      levels[i].Stride = uint64_t(n) * 4;
      levels[i].DepthStride = uint64_t(n) * n * 4;
    }
    TextureData data(levels.data(), uint32_t(levels.size()));
    device_->CreateTexture(desc, &data, &out);
  };
  volume("NativeXRenderer sky shape noise", kShapeSize, shape_mips_, shape_);
  volume("NativeXRenderer sky detail noise", kDetailSize, detail_mips_, detail_);
  {
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky weather map";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = desc.Height = kWeatherSize;
    desc.Format = TEX_FORMAT_RGBA8_UNORM;  // (D268: b and a the turbulence)
    desc.MipLevels = 1;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    TextureSubResData level;
    level.pData = weather_data_.data();
    level.Stride = uint64_t(kWeatherSize) * 4;
    TextureData data(&level, 1);
    device_->CreateTexture(desc, &data, &weather_);
  }
  {  // D297: the weather map's r and g levels by the share of the map under them (WeatherLevel)
    ws_noise_weather_levels(weather_data_.data(), weather_data_.size(), &weather_level_[0][0]);
    weather_levels_ = !weather_data_.empty();
    REXLOG_INFO("[native_x_renderer] sky: the weather map's levels (D297): r {:.3f} {:.3f} {:.3f} {:.3f} {:.3f}, g {:.3f} "
                "{:.3f} {:.3f} {:.3f} {:.3f} (0, a quarter, a half, three quarters, all of it under)",
                weather_level_[0][0], weather_level_[0][16], weather_level_[0][32], weather_level_[0][48],
                weather_level_[0][64], weather_level_[1][0], weather_level_[1][16], weather_level_[1][32],
                weather_level_[1][48], weather_level_[1][64]);
  }
  shape_mips_.clear(), detail_mips_.clear(), weather_data_.clear();
  return shape_ && detail_ && weather_;
}

bool Sky::Ready() {
  if (failed_ || !device_) return false;
  if (!noise_ready_.load(std::memory_order_acquire)) return false;
  if (!textures_made_) {
    textures_made_ = true;
    if (!MakeTextures()) {
      REXLOG_ERROR("[native_x_renderer] sky: the noise textures could not be made");
      failed_ = true;
      return false;
    }
  }
  return true;
}

// The constants every pass shares: the camera, the time of day's sun, moon and colours, the clouds, the fog.
static_assert(kBoltPieces * 2 == 144, "the fog shader's bolt_seg");

// D192: the bolt in its flash now, if a strike has one, laid out in the view's pixels for the fog's pass. NXR_BOLT=<m>
// (a developer's check): a bolt held on that far straight ahead of the camera.
void Sky::FillBolt(const Inputs& in, SkyConstantBlock& k, float weather, float sea, float scale) {
  k.bolt[0] = 0.0f;
  // D440: with the measured lightning its bolt is the particles' (renderer.cpp ApplyWeatherParticles); this one is not
  // drawn. (bolt.w, the fog pass's switches, is left as it is.)
  if (ParityLightning()) return;
  static const float held = [] {
    const char* v = std::getenv("NXR_BOLT");
    return v ? float(std::atof(v)) : 0.0f;
  }();
  float light = 0.0f, x = 0.0f, z = 0.0f;
  uint64_t seed = 0;
  bool crawler = false;  // D211: an in-cloud strike's channel
  // NXR_CRAWLER=<m> (a developer's check, D211): an in-cloud strike's channel held on that far straight ahead.
  static const float held_crawler = [] {
    const char* v = std::getenv("NXR_CRAWLER");
    return v ? float(std::atof(v)) : 0.0f;
  }();
  if (held > 0.0f) {
    const float ax = in.inverse[0][2], az = in.inverse[2][2];  // the view's middle, flat
    const float al = std::max(std::sqrt(ax * ax + az * az), 1e-4f);
    x = in.eye[0] + ax / al * held, z = in.eye[2] + az / al * held;
    light = 1.0f, seed = 0x1943b0170ull;
  } else if (held_crawler > 0.0f) {
    const float ax = in.inverse[0][2], az = in.inverse[2][2];
    const float al = std::max(std::sqrt(ax * ax + az * az), 1e-4f);
    x = in.eye[0] + ax / al * held_crawler, z = in.eye[2] + az / al * held_crawler;
    light = 0.7f, seed = 0x1943c4a7ull, crawler = true;
  } else if (ExtensionBolt(in, &x, &z, &light, &seed)) {
    // An extension's bolt (Community Night 1's bar's bolt, in its colour: community_show.cpp)
  } else if (g_lightning.load(std::memory_order_relaxed)) {
    SlotFlash flashes[4];
    const int count = RecentFlashes(in.seconds, weather, flashes);  // (D521: or the step's streams)
    for (int j = 0; j < count; ++j) {
      const SlotFlash& f = flashes[j];
      // D211: a flash inside the clouds within 9 km shows its channel crawling along the cloud base.
      if (!f.bolt && f.far > 9000.0f) continue;
      light = BoltLight(f, in.seconds - f.at) * (f.bolt ? 1.0f : 0.9f);  // (D212: 0.9, 0.7 before)
      if (light <= 0.0f) continue;
      crawler = !f.bolt;
      // Where the sky lights it (Fill's flash, LightningStrikes): the strike's offset from the middle of the eye's
      // 4 km square.
      x = std::round(in.eye[0] / 4000.0f) * 4000.0f + std::sin(f.angle) * f.far;
      z = std::round(in.eye[2] / 4000.0f) * 4000.0f + std::cos(f.angle) * f.far;
      seed = f.shape;
      break;
    }
  }
  if (light <= 0.0f) return;
  // None seen from in or over the clouds (the layer would hide it).
  const float base = k.cloud[2] * scale;
  light *= 1.0f - Smooth(base * 0.85f, base, in.eye[1] - sea);
  if (light <= 0.0f) return;
  const float dist = std::sqrt((x - in.eye[0]) * (x - in.eye[0]) + (z - in.eye[2]) * (z - in.eye[2]));
  const float foot[3] = {x, sea, z};
  const float start[3] = {x, sea + base - 40.0f, z};
  const std::vector<BoltPiece> pieces = crawler ? CrawlerShape(seed, start, dist) : BoltShape(seed, foot, sea + base, dist);
  const float w = float(in.width), h = float(in.height);
  if (w < 1.0f || h < 1.0f || std::abs(in.to_ndc[0]) < 1e-6f || std::abs(in.to_ndc[1]) < 1e-6f) return;
  // The view's pixels a metre across makes 1 m along the view.
  const float* fy = in.forward[1];
  const float per_m = std::sqrt(fy[0] * fy[0] + fy[1] * fy[1] + fy[2] * fy[2]) / std::abs(in.to_ndc[1]) * h;
  auto clip = [&](const float p[3], float c[3]) {
    const float d[3] = {p[0] - in.eye[0], p[1] - in.eye[1], p[2] - in.eye[2]};
    for (int r = 0; r < 3; ++r) c[r] = in.forward[r][0] * d[0] + in.forward[r][1] * d[1] + in.forward[r][2] * d[2];
  };
  float box[4] = {1e9f, 1e9f, -1e9f, -1e9f};
  int n = 0;
  for (const BoltPiece& p : pieces) {
    float ca[3], cb[3];
    clip(p.a, ca), clip(p.b, cb);
    constexpr float kNear = 1.0f;
    if (ca[2] < kNear && cb[2] < kNear) continue;
    if (ca[2] < kNear || cb[2] < kNear) {  // cut at 1 m in front of the eye
      float* behind = ca[2] < kNear ? ca : cb;
      const float* front = ca[2] < kNear ? cb : ca;
      const float t = (kNear - behind[2]) / (front[2] - behind[2]);
      for (int c = 0; c < 3; ++c) behind[c] += (front[c] - behind[c]) * t;
    }
    const float pa[2] = {(ca[0] / ca[2] - in.to_ndc[2]) / in.to_ndc[0] * w, (ca[1] / ca[2] - in.to_ndc[3]) / in.to_ndc[1] * h};
    const float pb[2] = {(cb[0] / cb[2] - in.to_ndc[2]) / in.to_ndc[0] * w, (cb[1] / cb[2] - in.to_ndc[3]) / in.to_ndc[1] * h};
    const float reach = std::max(p.half * 2.6f * per_m / std::min(ca[2], cb[2]), 2.0f) * 3.0f + 2.0f;
    const float lo[2] = {std::min(pa[0], pb[0]) - reach, std::min(pa[1], pb[1]) - reach};
    const float hi[2] = {std::max(pa[0], pb[0]) + reach, std::max(pa[1], pb[1]) + reach};
    if (hi[0] < 0.0f || hi[1] < 0.0f || lo[0] > w || lo[1] > h) continue;  // off the view
    float* seg = k.bolt_seg[2 * n];
    seg[0] = pa[0], seg[1] = pa[1], seg[2] = pb[0], seg[3] = pb[1];
    float* more = k.bolt_seg[2 * n + 1];
    more[0] = ca[2], more[1] = cb[2], more[2] = p.half, more[3] = p.bright;
    box[0] = std::min(box[0], lo[0]), box[1] = std::min(box[1], lo[1]);
    box[2] = std::max(box[2], hi[0]), box[3] = std::max(box[3], hi[1]);
    ++n;
  }
  if (n == 0) return;
  // D1201: the old lightning's bolt in the fog, a third at Reduce flashing lights' Reduced, none at Minimal.
  const int flash_level = FlashLevel();
  k.bolt[0] = float(flash_level == 2 ? 0 : n), k.bolt[1] = light * (flash_level == 1 ? 0.33f : 1.0f), k.bolt[2] = per_m;
  k.bolt_box[0] = std::max(box[0], 0.0f), k.bolt_box[1] = std::max(box[1], 0.0f);
  k.bolt_box[2] = std::min(box[2], w), k.bolt_box[3] = std::min(box[3], h);
  if (seed != said_bolt_) {
    said_bolt_ = seed;
    // (Its place in the world too: to see where the strikes land against the storm's centre and its cloud.)
    REXLOG_INFO("[native_x_renderer] sky: a lightning bolt {:.0f} m off, {} of its {} pieces in view, at {:.0f} {:.0f}", dist, n,
                pieces.size(), x, z);
  }
}

// D222: a close strike shoves the view (the user, 19 Nov 2026: "When lightning strikes close to the player camera, it
// should harshly shake the camera, but not too fast. It should feel like a slight shove against the player model"):
// a bolt within 600 m (full within 120 m), when its thunder gets here (343 m/s). The shove itself is the lens pass's
// (Lens): one strong push away from the strike that swings back and settles in about a second, with the thunder's
// rumble on it. Only with the storm's shake on (native_x_renderer_storm_sway).
bool Sky::shoving() const {
  const double t = WallSeconds() - shove_start_;
  if (BossQuaking(nullptr, nullptr, nullptr)) return true;  // the Christmas boss's roar (xmas_boss.h)
  return t > -3.0 && t < kShoveLength && shove_amp_ > 0.0f;
}
void Sky::WatchShove(const Inputs& in) {
  if (!g_lightning.load(std::memory_order_relaxed) || !g_storm_sway.load(std::memory_order_relaxed) || in.seconds < 0.0)
    return;
  if (ParityLightning()) return;  // (D440: the measured strikes fall 1.55 km off or more, never within the shove's 600 m)
  const float weather = std::max(in.match_weather, std::clamp(in.weather, 0.0f, 1.0f));  // (as Fill's strikes)
  SlotFlash flashes[4];
  const int count = RecentFlashes(in.seconds, weather, flashes);  // (D521: or the step's streams)
  for (int j = 0; j < count; ++j) {
    const SlotFlash& f = flashes[j];
    if (!f.bolt) continue;
    const double since = in.seconds - f.at;
    if (since < 0.0 || since > 2.5 || f.at == shove_strike_) continue;
    const float x = std::round(in.eye[0] / 4000.0f) * 4000.0f + std::sin(f.angle) * f.far;
    const float z = std::round(in.eye[2] / 4000.0f) * 4000.0f + std::cos(f.angle) * f.far;
    const float dx = in.eye[0] - x, dz = in.eye[2] - z;
    const float up = sea_known_ ? std::max(0.0f, in.eye[1] - sea_) : 0.0f;
    const float d = std::sqrt(dx * dx + dz * dz + up * up);
    if (d >= 600.0f) continue;
    shove_strike_ = f.at;
    shove_amp_ = 1.0f - Smooth(120.0f, 600.0f, d);
    shove_start_ = WallSeconds() + std::max(0.0, double(d) / 343.0 - since);
    // Away from the strike, across the view (the view's right: the first row of its world-to-clip transform).
    const float rx = in.forward[0][0], rz = in.forward[0][2];
    shove_side_ = dx * rx + dz * rz >= 0.0f ? 1.0f : -1.0f;
    REXLOG_INFO("[native_x_renderer] sky: a strike {:.0f} m off shoves the view ({:.2f}, to the {}) in {:.2f} s", d,
                shove_amp_, shove_side_ > 0.0f ? "right" : "left", shove_start_ - WallSeconds());
    return;
  }
}

// D444 (tests): NXR_DIST_FOG_SWEEP or NXR_HAZE_SWEEP=<start>,<step>: from `start` seconds after the first frame, the
// distance fog's setting or the haze's stepped once through 0.2, 0.5, 0.8 and 1, each held 2 x `step`
// seconds, as before D444 for its first `step` and as now for its second (each step logged), so one run shows both
// from one place. Otherwise `set`, and `old` as the switch says.
static float SweepSet(const char* env, const char* what, float set, bool& old) {
  float a = -1.0f, b = 0.0f;
  const char* v = std::getenv(env);
  if (!(v && std::sscanf(v, "%f,%f", &a, &b) == 2 && std::isfinite(a) && std::isfinite(b) && a >= 0.0f && b > 0.0f))
    return set;
  static const auto start = std::chrono::steady_clock::now();
  const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() - a;
  if (t < 0.0 || t >= 8.0 * b) return set;  // (once through)
  const int at = int(t / b);
  static const float kLevels[4] = {0.2f, 0.5f, 0.8f, 1.0f};
  old = at % 2 == 0;
  static std::atomic<int> said_fog{-1}, said_haze{-1};
  if ((what[0] == 'h' ? said_haze : said_fog).exchange(at) != at)
    REXLOG_INFO("[native_x_renderer] sky: the {} sweep (D444): {:.1f} {}", what, kLevels[at / 2], old ? "as before" : "as now");
  return kLevels[at / 2];
}
// D444: the distance fog's setting as Fill takes it, and whether its haze is as before D444 (NXR_SKY_DEFINES=OLD_DIST_FOG:
// the setting squared times 0.0035/m; now WeatherSphere's ws_distance_fog, AtmosphereKit's measured response).
static float DistFogSet(float set, bool& old) {
  static const bool old_set = SkyDefined("OLD_DIST_FOG");
  old = old_set;
  return SweepSet("NXR_DIST_FOG_SWEEP", "distance fog", set, old);
}

void Sky::Fill(const Inputs& in, SkyConstantBlock& k) {
  bool old_dist_fog = false;
  const float fog_set = DistFogSet(in.fog, old_dist_fog);
  const float hour = float(std::fmod(std::fmod(in.hour, 24.0) + 24.0, 24.0));
  const float kPi = 3.14159265f;
  const bool dated = SkyDated();  // D662: the sun's real path
  const ::weathersphere::SkyPlaces places = PlacesAt(in.hour);
  const float el = dated ? Degrees(places.sun[1]) : 70.0f * std::sin(kPi * (hour - 6.0f) / 12.0f);  // the sun's elevation, degrees
  const float az = dated ? float(std::atan2(places.sun[0], places.sun[2])) : (in.sun_azimuth - 15.0f * (hour - 12.0f)) * kPi / 180.0f;
  const float ce = std::cos(el * kPi / 180.0f);
  const float to_sun[3] = {ce * std::sin(az), std::sin(el * kPi / 180.0f), ce * std::cos(az)};
  const float day = Smooth(-14.0f, 6.0f, el), direct = Smooth(-3.0f, 6.0f, el);
  const float ext = Lerp(0.5f, 1.0f, Smooth(0.0f, 15.0f, el));
  const float warm = (1.0f - Smooth(4.0f, 28.0f, el)) * Smooth(-9.0f, 0.0f, el);
  const float night = 1.0f - day;
  const Rgb kDuskSun{1.0f, 0.42f, 0.14f}, kDuskHaze{0.88f, 0.52f, 0.32f}, kDuskMid{0.55f, 0.40f, 0.55f},
      kDuskZenith{0.12f, 0.16f, 0.35f};
  const Rgb kNightFog{0.04f, 0.06f, 0.125f}, kNightHorizon{0.065f, 0.095f, 0.18f}, kNightMid{0.03f, 0.05f, 0.12f},
      kNightZenith{0.01f, 0.022f, 0.08f};
  // D242: a clear day's horizon a pale sky blue (it was 0.6 0.66 0.76, a grey lavender, its red as its green, darker
  // than the blue over it, and the lowest part of the sky up to 17 degrees grey behind the clouds: "the grey band on
  // the sky box at the horizon", "this greyness behind the clouds", the user, 24 Nov 2026), so the sky goes from pale
  // to deep blue and the sea's far band fades into the sky's own colour rather than a grey wall.
  const Rgb kFog{0.71f, 0.74f, 0.79f}, kHorizon{0.6f, 0.75f, 0.96f}, kMid{0.4f, 0.54f, 0.8f}, kZenith{0.24f, 0.45f, 0.82f};
  const Rgb kMoon{0.62f, 0.75f, 1.0f};
  Rgb sun_color = Mix({1.0f, 0.96f, 0.9f}, kDuskSun, warm * 0.9f);
  // D277: the palette from the physical sky (kCommon's phys_sky, here as phys::Sky): the sun's colour is its light
  // through the air to the eye (brightest part 1: its energy is sun_dir.w, as before); the sky's four colours are the
  // sky a quarter turn round from the sun at 70, 22, 6 and 1.5 degrees up. So the clouds' shade, the fog, the haze and
  // the sea take the colours of the sky that is drawn. The painted dusk's mixes are not used then; the night's are.
  const bool physical = g_physical_sky.load(std::memory_order_relaxed);
  const float haze = 1.0f + 5.0f * std::clamp(fog_set, 0.0f, 1.0f) + 2.0f * Smooth(0.3f, 1.0f, std::clamp(in.weather, 0.0f, 1.0f));
  // The air's depth toward a low sun, more than it is (to 2.6 times under 3 degrees, none from 26): at its true
  // depth the sun at 15 degrees, an hour before it sets on this clock, is a pale straw and its light on the world
  // nearly white, and the gold lasts some twenty minutes (run cl_q_new17: 17:12 looked like early afternoon; the
  // painted sky was pink from 28 degrees down). A longer golden hour, by the same sums.
  const float deep = 1.0f + 1.6f * (1.0f - Smooth(3.0f, 26.0f, el));
  Rgb day_fog = kFog, day_horizon = kHorizon, day_mid = kMid, day_zenith = kZenith;
  if (physical) {
    // D288: the same four from the sky's table itself, read back (DrawSkyTable: its column a quarter turn from the
    // sun, every fourth frame, four frames late): one sky for the drawn sky and the palette. Until a read arrives,
    // after a second without one, and with NXR_SKY_DEFINES=OLD_AIR: the sky marched here, as before (and the sun's
    // colour through the old march's six steps, not 64). The sun no lower than a degree under the horizon for its
    // colour (below, the planet hides it).
    static const bool old_air = SkyDefined("OLD_AIR");
    const bool side_fresh = !old_air && sky_side_at_.time_since_epoch().count() &&
                            std::chrono::steady_clock::now() - sky_side_at_ < std::chrono::seconds(1);
    const WsPhysPalette p = ws_phys_palette(to_sun, haze, deep, side_fresh ? &sky_side_[0][0] : nullptr, old_air ? 6 : 64);
    auto rgb = [](const float* c) { return Rgb{c[0], c[1], c[2]}; };
    day_zenith = rgb(p.zenith), day_mid = rgb(p.mid), day_horizon = rgb(p.horizon), day_fog = rgb(p.fog);
    sun_color = rgb(p.sun);
    // D655: the low clouds' last light: a salmon red (the user's photographs of 15 Dec 2026), not the pure red three
    // colours through so deep an air leave, which came out magenta over the sky's blue. Chosen, not measured.
    static const bool old_sunset = SkyDefined("OLD_SUNSET");
    if (!old_sunset) sun_color = Mix(sun_color, Mix({1.0f, 0.68f, 0.63f}, {1.0f, 0.82f, 0.64f}, Smooth(0.0f, 4.0f, el)),
                                     0.8f * (1.0f - Smooth(3.0f, 10.0f, el)));
  }
  k.phys[0] = physical ? 1.0f : 0.0f, k.phys[1] = haze, k.phys[3] = deep;
  float to_moon[3] = {-to_sun[0], -to_sun[1], -to_sun[2]}, moon_power = 1.0f;
  if (dated) NightLightFrom(in.hour, to_moon, moon_power);  // D662
  const float moon_up = Smooth(0.0f, 0.2f, to_moon[1]);
  const float moon_energy = 0.25f * night * moon_up * moon_power;

  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) k.inv[r][c] = in.inverse[r][c];
  // The eye above the sea: the sea's height as the fog's pass found it (ReadSea), and until then taken as 30 m under
  // the lowest eye seen (a soldier's on a beach).
  if (in.eye[1] != 0.0f) lowest_eye_ = std::min(lowest_eye_, in.eye[1]);
  const float sea = sea_known_ ? sea_ : lowest_eye_ < 1e8f ? lowest_eye_ - 30.0f : in.eye[1] - 30.0f;
  k.eye[0] = in.eye[0], k.eye[2] = in.eye[2];
  k.eye[1] = std::max(in.eye[1] - sea, 2.0f) + in.cloud_lift;
  k.eye[3] = float(std::fmod(in.seconds, 3600.0));
  std::memcpy(k.to_ndc, in.to_ndc, sizeof(k.to_ndc));
  k.view[0] = float(in.width), k.view[1] = float(in.height), k.view[2] = in.exposure, k.view[3] = float(in.debug);
  for (int i = 0; i < 3; ++i) k.sun_dir[i] = to_sun[i], k.moon_dir[i] = to_moon[i];
  {  // D662: the stars' turn, the moon's disc and its north (with no date, opposite the sun and upright toward the pole)
    static const bool old_night = SkyDefined("OLD_NIGHT_SKY");
    const float lat = g_latitude.load(std::memory_order_relaxed) * kPi / 180.0f;
    const float pole[3] = {0.0f, std::sin(lat), std::cos(lat)};
    for (int i = 0; i < 4; ++i) k.night_sky[i] = float(places.to_stars[i]);
    for (int i = 0; i < 3; ++i) {
      k.night_face[i] = dated ? float(places.moon[i]) : to_moon[i];
      k.night_moon[i] = dated ? float(places.moon_north[i]) : pole[i];
    }
    k.night_moon[3] = old_night ? 0.0f : 1.0f, k.night_face[3] = dated ? float(places.moon_lit) : 1.0f;
  }
  const float weather = std::clamp(in.weather, 0.0f, 1.0f);
  k.sun_dir[3] = direct * ext * (1.0f - 0.75f * weather);
  StoreLinear(k.sun_color, sun_color, night);
  k.moon_dir[3] = 0.12f;  // the cirrus's cover (Beachhead's 0.25 streaked the whole sky: run sky10)
  // D211: the hurricane's outflow: the cirrus thickens as it comes (to 0.4 of the sky); altocumulus in patches,
  // more under a greyer sky, dimmer as the weather closes in.
  k.moon_dir[3] += 0.28f * Smooth(0.25f, 0.7f, in.match_weather);
  k.layers[0] = 0.22f + 0.3f * Smooth(0.1f, 0.6f, in.weather_outside), k.layers[1] = 1.0f - 0.35f * weather;
  k.layers[2] = g_cloud_shadows.load(std::memory_order_relaxed) ? 1.0f : 0.0f;  // D214: the clouds' shadows
  {  // D295: the world's light under the clouds (SkyLightUnderClouds): the direct sun they leave, for the ground shade
    const WorldLight w = WorldLightFor(el);
    k.world_light[0] = w.key, k.world_light[1] = w.on ? 1.0f : 0.0f;
    k.world_light[2] = WorldLightAb() > 0.0f ? (WorldLightOld() ? 1.0f : 2.0f) : 0.0f, k.world_light[3] = 0.0f;
    static auto said = std::chrono::steady_clock::time_point{};  // (every 10 s, what it found)
    if (std::chrono::steady_clock::now() - said > std::chrono::seconds(10)) {
      said = std::chrono::steady_clock::now();
      REXLOG_INFO("[native_x_renderer] sky: the world's light (D295): {}; the sun let through {:.3f}, the sky open "
                  "overhead {:.3f}, the sky's light against a clear one's {:.2f} {:.2f} {:.2f}; the sun's light left "
                  "{:.3f}, the clouds' share of the sky's {:.2f}, the sun {:.1f} degrees up",
                  w.on ? "on" : "as before", g_world_sun.load(std::memory_order_relaxed),
                  g_world_open.load(std::memory_order_relaxed), g_world_sky[0].load(std::memory_order_relaxed),
                  g_world_sky[1].load(std::memory_order_relaxed), g_world_sky[2].load(std::memory_order_relaxed), w.key,
                  w.cloudy, el);
    }
  }
  k.layers[3] = weather;  // D217: the weather here, for the clouds' shadows under an overcast
  for (int i = 0; i < 4; ++i) k.storm_c[i] = in.storm_cloud && in.storm_conv ? in.storm_c[i] : 0.0f;  // D229
  {  // D234
    const int n = std::clamp(in.wake_count, 0, Sky::Inputs::kWakeSegments);
    for (int i = 0; i < n; ++i)
      for (int c = 0; c < 4; ++c) k.wake_seg[i * 2][c] = in.wake[i][c], k.wake_seg[i * 2 + 1][c] = in.wake[i][4 + c];
    k.wake_n[0] = float(n);
    static const bool wake_debug = [] {
      const char* v = std::getenv("NXR_WAKE_DEBUG");
      return v && *v == '1';
    }();
    k.wake_n[1] = wake_debug ? 1.0f : 0.0f;
  }
  if (in.cloud_mass && in.cloud_mass_size > 0.0f)  // D232
    k.mass_w[0] = in.cloud_mass_origin[0], k.mass_w[1] = in.cloud_mass_origin[1], k.mass_w[2] = 1.0f / in.cloud_mass_size,
    k.mass_w[3] = 1.0f;
  k.mass_b[0] = Smooth(0.45f, 0.9f, std::max(in.match_weather, weather));
  if (in.terrain && in.terrain_size > 0.0f) {  // D231
    std::memcpy(k.terr_scale, in.terrain_scale, sizeof(k.terr_scale));
    std::memcpy(k.terr_offset, in.terrain_offset, sizeof(k.terr_offset));
    // (Only x, y and z are the decode's; w is never set by the game, so it held whatever the memory had. Zero, so the
    // whole block is set and repeats run to run; no shader reads it.)
    k.terr_scale[3] = k.terr_offset[3] = 0.0f;
    std::memcpy(k.terr_uv, in.terrain_uv, sizeof(k.terr_uv));
    k.terr[0] = in.terrain_size, k.terr[1] = in.terrain_decode, k.terr[2] = 1.0f;
  }
  if (in.ground && in.ground_amount && in.ground_size > 0.0f)  // D231
    k.ground_w[0] = in.ground_origin[0], k.ground_w[1] = in.ground_origin[1], k.ground_w[2] = 1.0f / in.ground_size, k.ground_w[3] = 1.0f;
  // D267, third step: the billows' two carried layers (without the field: carried by the wind alone).
  k.ground_f0[0] = in.ground_flow[0], k.ground_f0[1] = in.ground_flow[1], k.ground_f0[2] = in.ground_flow[2];
  k.ground_f0[3] = in.ground_flow[9];
  k.ground_f1[0] = in.ground_flow[3], k.ground_f1[1] = in.ground_flow[4], k.ground_f1[2] = in.ground_flow[5];
  k.ground_f1[3] = in.ground_flow[6];
  k.ground_f2[0] = in.ground_flow[7], k.ground_f2[1] = in.ground_flow[8];
  static const float probe = [] {  // NXR_GROUND_FOG_PROBE=1 (a developer's): the field at the eye, in a corner
    const char* v = std::getenv("NXR_GROUND_FOG_PROBE");
    return v && *v ? float(std::atof(v)) : 0.0f;
  }();
  k.ground_f2[2] = probe;
  StoreLinear(k.moon_color, kMoon, 0.0f);
  StoreLinear(k.moon_light, kMoon, 0.0f);
  for (int i = 0; i < 3; ++i) k.moon_light[i] *= moon_energy * 0.3f;
  // Under the weather the sky's colours go grey (their own brightness, a little less).
  // D295: and as much under the clouds as drawn (SkyLightUnderClouds: how much of the sun's light they leave, from
  // none taken to the most, NXR_WORLD_LIGHT's `least`): the darker of the two. These colours are the clouds' own light
  // from the sky (D271), the haze's and the horizon's: under an overcast its grey, not a clear day's blue (the overcast
  // as drawn was a bluish grey, and the sea mirrored it so). The weather's alone kept for the sky-light cube's read
  // (Sky::ReadSkyCubeLight's clear sky).
  float grey_by = weather;
  if (const WorldLight w = WorldLightFor(el); w.on)
    grey_by = std::max(weather, std::clamp((1.0f - w.key) / std::max(1.0f - Tune().least, 1e-3f), 0.0f, 1.0f));
  // (The clouds' share of it toward a plain grey, not the weather's bluish one: with the sun's warm light on the
  // overcast's foot that left it lavender, run d287_d_t1400: 122, 124, 137.)
  auto grey_as = [](float by, float clouds) {
    return [by, clouds](const Rgb& c) {
      const float l = (c.r + c.g + c.b) / 3.0f * 0.85f;
      return Mix(c, Mix(Rgb{l, l, l * 1.04f}, Rgb{l * 0.98f, l, l * 0.96f}, clouds), 0.75f * by);
    };
  };
  const auto grey = grey_as(grey_by, grey_by > weather ? (grey_by - weather) / std::max(grey_by, 1e-3f) : 0.0f);
  const float dusk = physical ? 0.0f : 1.0f;  // (D277: the physical sky has its own dusk)
  const Rgb horizon_now = Mix(Mix(day_horizon, kDuskHaze, warm * 0.55f * day * dusk), kNightHorizon, night);
  const Rgb zenith_now = Mix(Mix(day_zenith, kDuskZenith, warm * 0.3f * day * dusk), kNightZenith, night);
  StoreLinear(k.fog, grey(Mix(Mix(day_fog, kDuskHaze, warm * 0.5f * day * dusk), kNightFog, night)), 0.0f);
  StoreLinear(k.horizon, grey(horizon_now), 0.0f);
  StoreLinear(k.mid, grey(Mix(Mix(day_mid, kDuskMid, warm * 0.3f * day * dusk), kNightMid, night)), 0.0f);
  StoreLinear(k.zenith, grey(zenith_now), 0.0f);
  {
    float h[4], z[4];
    StoreLinear(h, grey_as(weather, 0.0f)(horizon_now), 0.0f), StoreLinear(z, grey_as(weather, 0.0f)(zenith_now), 0.0f);
    for (int c = 0; c < 3; ++c) clear_palette_[c] = h[c], clear_palette_[3 + c] = z[c];
  }
  // Community Night 1 and other extensions (layout plan step 7): their palette (community_show.cpp).
  ws::FillContext ctx = ExtensionContext(in, sea, 0.0f);
  ws::Extensions().Fill(ws::FillPoint::kPalette, ctx, &k, sizeof(k));
  // Fair weather: cumulus from 1500 m, 1800 m deep at the most; a light wind carries them.
  // The weather brings more cloud (toward a whole cover) and denser.
  // D208: the weather outside the hurricane; the clouds' shader adds the hurricane's own where it is.
  const float outside = std::clamp(in.storm_b[2] > 0.5f ? in.weather_outside : weather, 0.0f, 1.0f);
  // D297: the cloud types (the upgrade list's sixth step). From 55% of the cover set the cumulus hand their cover over
  // to a broken deck of their own (stratocumulus, cloud_deck below): the cumulus back to the 30% look by 80%, the
  // deck's cover from none at 55% to 79% at 80% (its holes the rest) and closed at 95%. Under 55% all as before. The
  // weather still closes the cumulus in toward a whole cover as before. NXR_SKY_DEFINES=OLD_CLOUD_TYPES (and
  // NXR_CLOUD_TYPES_AB's other turns): as before, no deck, no shear, the rain foot by depth (D293).
  static const bool old_types_def = SkyDefined("OLD_CLOUD_TYPES");
  static const double types_ab = [] {  // NXR_CLOUD_TYPES_AB=<seconds> (a developer's): new and old by turns
    const char* v = std::getenv("NXR_CLOUD_TYPES_AB");
    const double t = v ? std::atof(v) : 0.0;
    return std::isfinite(t) && t > 0.0 ? t : 0.0;
  }();
  bool old_types = old_types_def;
  if (types_ab > 0.0) {
    static const auto start = std::chrono::steady_clock::now();
    old_types = int64_t(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / types_ab) % 2 != 0;
    static int was = -1;
    if (int(old_types) != was) {
      was = int(old_types);
      REXLOG_INFO("[native_x_renderer] sky: cloud types A/B: {}", old_types ? "old" : "new");
    }
  }
  const float cover_set = std::clamp(CoverCycle(in.coverage), 0.0f, 1.0f);
  WsCloudCover covers = ws_cloud_cover(cover_set, outside, g_cloud_deck.load(std::memory_order_relaxed), old_types);
  // D654 (the user, 16 Dec 2026: "We also need layers of clouds all the way up to cirrus, with cloud types and coverage
  // that match specific weather, such as Rain, Snow, Storms and their types, etc."): which clouds stand at which height
  // by the weather, in place of one rule for all. NXR_SKY_DEFINES=OLD_CLOUD_LAYERS: as before.
  static const bool old_layers = SkyDefined("OLD_CLOUD_LAYERS") || SkyDefined("OLD_HIGH_CLOUDS");
  const bool by_weather = !old_layers && !old_types;
  WsCloudLayers layers = {};
  k.wind_fog_b[3] = g_aurora.load(std::memory_order_relaxed);  // D658
  // The aurora's light in the air: the haze, the horizon and the clouds lit by them (chosen, a tenth of the land's).
  if (float glow[3]; AuroraGlow(k.sun_color[3] > 0.5f ? -90.0f : 0.0f, in.seconds, glow))
    for (int c = 0; c < 3; ++c) k.fog[c] += 0.10f * glow[c], k.horizon[c] += 0.10f * glow[c];
  if (by_weather) {
    layers = LayersNow(in, cover_set, outside);
    const float deck_set = g_cloud_deck.load(std::memory_order_relaxed);
    covers.deck = std::isfinite(deck_set) && deck_set >= 0.0f ? std::min(deck_set, 1.0f) : layers.deck;
    covers.cumulus = layers.cumulus;
    covers.cover = std::clamp(layers.cumulus + (1.0f - layers.cumulus) * layers.close * outside, 0.0f, 1.0f);
    const float mid = g_cloud_mid.load(std::memory_order_relaxed), high = g_cloud_high.load(std::memory_order_relaxed);
    if (std::isfinite(mid) && mid >= 0.0f) layers.mid = std::min(mid, 1.0f);
    if (std::isfinite(high) && high >= 0.0f) layers.high = std::min(high, 1.0f);
    k.layers[0] = layers.mid > 0.004f ? layers.mid : 0.0f, k.moon_dir[3] = layers.high > 0.004f ? layers.high : 0.0f;
    k.cloud_high[0] = layers.mid_sheet, k.cloud_high[1] = layers.high_sheet;
    k.cloud_high[2] = layers.mid >= 0.999f ? -1.0f : WeatherLevel(1, 1.0f - layers.mid);
    k.cloud_high[3] = layers.high >= 0.999f ? -1.0f : WeatherLevel(0, 1.0f - layers.high);
  }
  const float deck_cover = covers.deck;
  k.cloud[0] = covers.cover;
  for (int i = 0; i < 4; ++i) k.storm_a[i] = in.storm_a[i], k.storm_b[i] = in.storm_b[i];
  {  // (D217, a check: what the sky's passes get of the storm, every 10 s)
    static auto said = std::chrono::steady_clock::time_point{};
    if (std::chrono::steady_clock::now() - said > std::chrono::seconds(10)) {
      said = std::chrono::steady_clock::now();
      REXLOG_INFO("[native_x_renderer] sky: the storm as the sky gets it: a {:.0f} {:.0f} {:.0f} {:.0f}, b {:.2f} {:.2f} {:.0f} "
                  "{:.2f}; the weather here {:.2f}, outside {:.2f}, the cover {:.2f}, the eye {:.0f} {:.0f} {:.0f}, scale {:.2f}",
                  in.storm_a[0], in.storm_a[1], in.storm_a[2], in.storm_a[3], in.storm_b[0], in.storm_b[1], in.storm_b[2],
                  in.storm_b[3], in.weather, in.weather_outside, k.cloud[0], in.eye[0], in.eye[1], in.eye[2], k.misc[2]);
    }
  }
  // Taller and fuller (the user, 16 Nov 2026: "more vertically dense. Right now they look thin and whispy"): the
  // layer 2800 m deep in its own scale (was 1800) and its clouds of a taller kind (0.62, was 0.5).
  k.cloud[1] = 0.62f, k.cloud[2] = 1500.0f, k.cloud[3] = 2800.0f;
  // In the world the layer is smaller by this (sky.h: the planes reach it), its base at the height set.
  // D293 (the user, 3 Dec 2026: "I'd like to have the clouds big and low"; big, low cumulus): the whole layer was
  // scaled by its base's height (the base at 1,500 of its units), so a lower base made every cloud as much smaller and
  // the sky looked the same from the ground. Now the scale is the clouds' own size (their shape's width across, 4,500 of
  // the layer's units: native_x_renderer_cloud_width), the layer's depth set apart (native_x_renderer_cloud_depth; kept
  // 2,200 units or more: under that the overcast's bands, layer_amount, would begin), and the base wherever its height
  // puts it in those units. Everything else is in the layer's units and follows. NXR_SKY_DEFINES=OLD_CLOUD_SCALE: as
  // before (the scale from the base's height).
  static const bool old_scale = SkyDefined("OLD_CLOUD_SCALE");
  const float height = std::clamp(in.cloud_height, 100.0f, 3000.0f);
  float scale = height / k.cloud[2];
  if (!old_scale) {
    float width = g_cloud_width.load(std::memory_order_relaxed), depth = g_cloud_depth.load(std::memory_order_relaxed);
    if (!std::isfinite(width)) width = kCloudWidthDefault;
    if (!std::isfinite(depth)) depth = kCloudDepthDefault;
    scale = std::clamp(width, 300.0f, 9000.0f) / 4500.0f;
    k.cloud[3] = std::clamp(std::clamp(depth, 100.0f, 5000.0f) / scale, 2200.0f, 6000.0f);
    k.cloud[2] = height / scale;
  }
  k.misc[2] = scale;
  cloud_top_ = (k.cloud[2] + k.cloud[3] + 400.0f) * scale;  // (the march's shell: cloud_shell)
  {
    // D297: the broken deck: its cover (above), base and depth in the world (by default 300 m deep, its base half way
    // up the cumulus's layer: 1,000 m over a 250 m base and 1,500 m depth), kept inside the march's shell; the weather
    // map's r its sheet begins at for that cover. And the wind's shear: none to the default's light wind (30%), 0.45 m
    // downwind a metre up at a gale (tops of a 1,500 m cloud 670 m on); native_x_renderer_cloud_shear sets it.
    float depth = g_cloud_deck_depth.load(std::memory_order_relaxed);
    depth = std::isfinite(depth) && depth > 0.0f ? std::clamp(depth, 50.0f, 1500.0f) : by_weather ? layers.deck_depth : 300.0f;
    float base = g_cloud_deck_height.load(std::memory_order_relaxed);
    if (!(std::isfinite(base) && base > 0.0f)) base = height + (by_weather ? layers.deck_base : 0.5f) * k.cloud[3] * scale;
    const float lowest = height, highest = cloud_top_ - 20.0f * scale;
    depth = std::min(depth, std::max(highest - lowest, 1.0f));
    base = std::clamp(base, lowest, std::max(highest - depth, lowest));
    k.cloud_deck[0] = deck_cover, k.cloud_deck[1] = base / scale, k.cloud_deck[2] = depth / scale;
    k.cloud_deck[3] = deck_cover >= 0.999f ? -1.0f : WeatherLevel(0, 1.0f - deck_cover);
    float shear = g_cloud_shear.load(std::memory_order_relaxed);
    if (!(std::isfinite(shear) && shear >= 0.0f)) shear = 0.45f * Smooth(0.3f, 1.0f, std::clamp(in.wind, 0.0f, 1.0f));
    k.cloud_kinds[0] = old_types ? 0.0f : std::min(shear, 2.0f);
    k.cloud_kinds[2] = types_ab > 0.0 ? (old_types ? 1.0f : 2.0f) : 0.0f;
    k.cloud_kinds[3] = old_types ? 1.0f : 0.0f;
    if (old_types) k.cloud_deck[0] = 0.0f;
  }
  {
    // D293: the rain cloud's dark foot: the rain's state (a state of the weather of its own to come: for now from the
    // weather outside a storm, rain from 55% of it as the rain here, or native_x_renderer_cloud_rain), and how dark.
    // Which clouds rain is the shader's: the deepest columns first, all but the shallow at heavy rain, and the storm's.
    const float set = g_cloud_rain.load(std::memory_order_relaxed);
    // (D297: from the weather outside a storm from 40% of it, as the rain begins on the ground (55%), heavy by 80%: with
    // the weather alone no rain cloud was ever drawn outside a storm, as D293 had it.)
    const float wet = std::isfinite(set) && set >= 0.0f ? std::min(set, 1.0f)
                      : old_types ? Smooth(0.5f, 0.92f, outside) : Smooth(0.4f, 0.8f, outside);
    k.rain_cloud[0] = wet;
    // D297: the rain cells' share of the sky, from a tenth at a drizzle to 55% at heavy rain, and the weather map's g
    // they begin at for it (2: none).
    k.cloud_kinds[1] = !old_types && wet > 0.001f ? WeatherLevel(1, 1.0f - (0.08f + 0.47f * wet)) : 2.0f;
    static auto said = std::chrono::steady_clock::time_point{};  // (every 10 s, what the types are)
    if (std::chrono::steady_clock::now() - said > std::chrono::seconds(10)) {
      said = std::chrono::steady_clock::now();
      REXLOG_INFO("[native_x_renderer] sky: the cloud types (D297): {}; the cover set {:.2f}, the cumulus's {:.2f}; the "
                  "deck {:.2f} from {:.0f} m, {:.0f} m deep (its level {:.3f}); the shear {:.3f}; the rain {:.2f} (its "
                  "level {:.3f})",
                  old_types ? "as before" : "on", cover_set, k.cloud[0], k.cloud_deck[0], k.cloud_deck[1] * scale,
                  k.cloud_deck[2] * scale, k.cloud_deck[3], k.cloud_kinds[0], wet, k.cloud_kinds[1]);
    }
    static const float dark = [] {  // NXR_RAIN_BASE_DARK=<0..1> (a developer's): how dark at the most
      const char* v = std::getenv("NXR_RAIN_BASE_DARK");
      const float d = v && *v ? float(std::atof(v)) : -1.0f;
      return std::isfinite(d) && d >= 0.0f ? std::min(d, 1.0f) : 0.95f;
    }();
    static const bool old_rain = SkyDefined("OLD_RAIN_BASE");
    k.rain_cloud[1] = old_rain ? 0.0f : dark;
    // NXR_RAIN_BASE_AB=<seconds> (a developer's): the dark foot on and off by turns of that many seconds, a mark in the
    // view's top left corner, 16 to 32 pixels in (blue on, yellow off), so both show in one run.
    static const double ab = [] {
      const char* v = std::getenv("NXR_RAIN_BASE_AB");
      const double s = v ? std::atof(v) : 0.0;
      return std::isfinite(s) && s > 0.0 ? s : 0.0;
    }();
    k.rain_cloud[2] = 0.0f;
    if (ab > 0.0) {
      static const auto start = std::chrono::steady_clock::now();
      const bool on = int64_t(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / ab) % 2 == 0;
      if (!on) k.rain_cloud[1] = 0.0f;
      k.rain_cloud[2] = on ? 2.0f : 1.0f;
    }
  }
  k.drift[0] = float(std::fmod(in.seconds * 6.0, 50400.0)), k.drift[1] = float(std::fmod(in.seconds * 3.0, 50400.0));
  cloud_drift_[0] = k.drift[0], cloud_drift_[1] = k.drift[1], cloud_scale_ = scale, cloud_known_ = true;  // D229
  // How the clouds form and change: Beachhead's forming clock (atmosphere_view.gd's _evolve: 1 a second at its
  // 100% cloud generation speed), kept by the renderer at the rate set (renderer.cpp, World).
  k.drift[2] = float(std::fmod(in.evolve, 1000.0)), k.drift[3] = 1.0f + 0.8f * outside;
  cloud_coverage_ = CoverAmount(k.cloud[0]), cloud_evolve_ = k.drift[2];  // D234 (D294: the amount, as the clouds have it)

  // The fog. D444: the distance fog's haze from WeatherSphere (ws_distance_fog): AtmosphereKit's measured response, the
  // setting squared times 0.022/m, to a sight of some 140 m at its most and lower the thicker (before, 0.0035/m: a
  // sight of about 860 m at its most, the fog only thickened toward the map's edge); the storm's mist adds to it and
  // brings a low layer of its own. The ground fog: to 28 m over the sea, a sight of about 60 m in its patches at its
  // most.
  const float mist = Smooth(0.45f, 1.0f, weather);
  const float fog = std::clamp(fog_set, 0.0f, 1.0f), ground = std::clamp(in.ground_fog, 0.0f, 1.0f);
  k.eye_world[0] = in.eye[0], k.eye_world[1] = in.eye[1], k.eye_world[2] = in.eye[2], k.eye_world[3] = sea;
  // (The mist stays low, 300 m: thicker or higher it hid the storm's clouds whole, run fog6.)
  const WsDistanceFog dist_fog = ws_distance_fog(fog, mist, old_dist_fog);
  k.fog_a[0] = dist_fog.density, k.fog_a[1] = dist_fog.height;
  // D194: the storm's mist (the user, 18 Nov 2026: "low but thick Ground fog should be all over the map being kicked
  // up by that 100% storm weather"): from 75% of the weather, the ground fog thicker (to a sight of about 60 m in it
  // at the eye's height), lower (to 12 m) and everywhere (the shader fills its patches in and lays it on the ground).
  const float gale = Smooth(0.75f, 1.0f, weather);
  k.gale[0] = gale;
  // D231: the ground fog is the surface fog now (the sheet in the shader), no longer a share of this layer, which
  // is the storm's mist alone. The sheet: as deep as set (shin high: half a metre), seen straight down through it
  // hiding by 3 times the setting's square whatever its depth (thick at its most), and as sparse as set (from
  // everywhere to a few small patches: the level of its noise, which is 0.5 on average, where its patches begin).
  k.fog_a[2] = mist * 0.0035f + gale * 0.022f;
  k.fog_a[3] = Lerp(Lerp(28.0f, 60.0f, mist), 12.0f, gale);
  if (ground > 0.001f) {
    const float deep = std::clamp(in.ground_fog_height, 0.2f, 5.0f);
    // (Its density: thin enough for the billows to show, sky.cpp's shader.)
    k.surf[0] = 3.2f * ground * ground / deep, k.surf[1] = deep;
    k.surf_b[0] = std::clamp(in.ground_fog_reach, 1.0f, 500.0f);
    k.surf[2] = Lerp(0.05f, 0.72f, std::clamp(in.ground_fog_sparse, 0.0f, 1.0f)), k.surf[3] = 1.0f;
  }
  k.fog_b[0] = in.depth_near;
  k.fog_b[1] = Smooth(0.45f, 0.9f, weather);
  k.fog_b[2] = sea_known_ ? 1.0f : 0.0f;
  // The rain here: from a little over half the weather; none over the clouds it falls from.
  // (D212: the eye's height over the sea, as the cloud base is set: the user, 19 Nov 2026: "rain also shouldn't show
  // when the camera is above the clouds". Taken over the world's 0 before, which on Guadalcanal, its sea at 173 m,
  // put the fade 173 m low.)
  // (D303: by in.eye[1] - sea, as D298's line below. k.eye[1] is already over the sea, and taking the sea off it again
  // put the fade the sea's height too high: 215 m on Wake Island, used still when the rain map is not read (its first
  // seconds, a readback older than 2 s, OLD_RAIN_MAP) and by the lens then. NXR_SKY_DEFINES=OLD_RAIN_FADE: as before.)
  static const bool old_rain_fade = SkyDefined("OLD_RAIN_FADE");
  k.fog_b[3] = Smooth(0.55f, 0.95f, weather) *
               (1.0f - Smooth(k.cloud[2] * scale, (k.cloud[2] + 0.3f * k.cloud[3]) * scale,
                              old_rain_fade ? k.eye[1] - sea : in.eye[1] - sea));
  // D298: the fade over the cloud base alone, for the rain map's rain at the eye (PrepareRainMap), and the weather
  // outside a storm (the storm's rain at each place, as here at the eye). (By the eye's height over the sea: k.eye[1]
  // is that already, so the line above took the sea off twice, and on Wake Island the rain faded 215 m too high: D303.)
  k.rain_map_b[3] = 1.0f - Smooth(k.cloud[2] * scale, (k.cloud[2] + 0.3f * k.cloud[3]) * scale, in.eye[1] - sea);
  k.rain_map_b[0] = in.storm_b[2] > 0.5f ? std::clamp(in.weather_outside, 0.0f, 1.0f) : weather;
  // The rain's lean: the wind's setting, to 35 degrees at its most. Its cover.
  // A strong storm drives it far harder (the user, 17 Nov 2026: "Wind setting should also drastically affect rain
  // slant at 100% storm strength"): from 80% of the weather the lean grows to 2.1 (65 degrees) at full wind.
  k.rain[0] = std::clamp(in.wind, 0.0f, 1.0f) * (0.7f + 1.4f * Smooth(0.8f, 1.0f, weather));
  k.rain[1] = in.cover ? 1.0f : 0.0f;
  k.ssr[0] = SeaReflection() ? 1.0f : 0.0f;
  k.ssr[1] = std::clamp(in.wind, 0.0f, 1.0f);
  k.ssr[2] = sea_mask ? (sea_after ? 2.0f : 1.0f) : 0.0f;
  static const bool sea_debug = [] {
    const char* v = std::getenv("NXR_SEA_DEBUG");
    return v && *v == '1';
  }();
  if (sea_debug) k.ssr[2] += 10.0f;
  k.ssr[3] = sea_mask_uv[0];
  std::memcpy(k.cover_m, in.cover_m, sizeof(k.cover_m));
  // The lightning, in the middle of the cloud layer.
  const SkyFlash flash = SkyFlashAt(in.seconds, std::max(in.match_weather, weather));  // D208
  k.flash[0] = std::round(in.eye[0] / 4000.0f) * 4000.0f + flash.x;
  k.flash[1] = (k.cloud[2] + 0.45f * k.cloud[3]) * scale;
  k.flash[2] = std::round(in.eye[2] / 4000.0f) * 4000.0f + flash.z;
  k.flash[3] = flash.light;
  // Community Night 1 and other extensions (layout plan step 7): their light in the clouds and their slots' values
  // (community_show.cpp).
  ctx.sea = sea, ctx.ground_fog = ground;
  ws::Extensions().Fill(ws::FillPoint::kLightning, ctx, &k, sizeof(k));
  FillBolt(in, k, std::max(in.match_weather, weather), sea, scale);  // D208
  {
    // D291: the fog pass reads the sky-light cube while it is fresh (composed within the last second). NXR_SKY_CUBE_AB
    // =<seconds> (a developer's): the cube made as always, the fog pass reading it and the palette by turns of that
    // many seconds, a mark in the view's corner saying which (green the cube), so both show in one run.
    static const double ab = [] {
      const char* v = std::getenv("NXR_SKY_CUBE_AB");
      const double s = v ? std::atof(v) : 0.0;
      return std::isfinite(s) && s > 0.0 ? s : 0.0;
    }();
    static const auto start = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    bool use = sky_cube_ok_ && now - sky_cube_at_ < std::chrono::seconds(1);
    if (ab > 0.0) use = use && int64_t(std::chrono::duration<double>(now - start).count() / ab) % 2 == 0;
    k.sky_cube[2] = use ? 1.0f : 0.0f;
    k.sky_cube[3] = ab > 0.0 ? 1.0f : 0.0f;
  }
  last_fill_.assign(reinterpret_cast<const uint8_t*>(&k), reinterpret_cast<const uint8_t*>(&k) + sizeof(k));
  if (!said_) {
    said_ = true;
    REXLOG_INFO("[native_x_renderer] sky: the view {}x{}; {:.1f} h: the sun {:.0f} degrees up, night {:.2f}; the eye at "
                "{:.0f}, {:.0f}, {:.0f}",
                in.width, in.height, hour, el, night, in.eye[0], in.eye[1], in.eye[2]);
  }
}

// D221: the world jumped to a new round (renderer SnapWorld): the lens, what is held and the storm's sway and blurred
// edges dry at once, and the clouds' frames start again (their blend would show the last round's clouds for a moment).
void Sky::DryForNewRound(const Inputs& in) {
  // D640: what the weather left on the ground cleared (another server joined, the Christmas event off): the rain map
  // made again from nothing (its wetness and its lying snow), the snow's own state with it, so no snow lies where the
  // world now has none (the grass's white follows the map's, D428).
  if (in.ground_clears != ground_clears_) {
    ground_clears_ = in.ground_clears;
    rain_map_reset_ = true;
    snow_here_ = 0.0f, wet_here_ = 0.0f, rain_here_ = 0.0f;
    snow_ever_ = false, g_snow_ever.store(false, std::memory_order_relaxed);
  }
  if (in.world_snaps == world_snaps_) return;
  world_snaps_ = in.world_snaps;
  lens_wet_ = lens_peak_ = splash_wet_ = splash_peak_ = weapon_wet_ = weapon_peak_ = 0.0f;
  rain_map_reset_ = true;  // D298: the last round's wetness not carried into this one
  sway_ = edge_ = 0.0f;
  history_valid_ = false;
}

// D637: the snow pass's two targets at the view's size (made again when it changes).
bool Sky::SnowOutTargets(uint32_t width, uint32_t height) {
  if (width == 0 || height == 0) return false;
  if (snow_out_[0] && snow_out_[1] && snow_out_w_ == width && snow_out_h_ == height) return true;
  snow_out_[0].Release(), snow_out_[1].Release();
  TextureDesc desc;
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = width, desc.Height = height;
  desc.Format = kSnowOutFormat;
  desc.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
  for (int i = 0; i < 2; ++i) {
    desc.Name = i == 0 ? "NativeXRenderer sky the lying snow (D637)" : "NativeXRenderer sky the lying snow's wet (D637)";
    device_->CreateTexture(desc, nullptr, &snow_out_[i]);
  }
  snow_out_w_ = width, snow_out_h_ = height;
  return snow_out_[0] && snow_out_[1];
}

bool Sky::FogWanted(const Inputs& in) {
  return in.fog > 0.001f || in.ground_fog > 0.001f || in.weather > 0.45f || in.debug == 4 || in.debug == 5 || in.debug == 6 ||
         SeaReflection() || HorizonHaze() ||  // D238: the haze is there with no fog set too
         g_cloud_rain.load(std::memory_order_relaxed) > 0.001f || g_rain_set.load(std::memory_order_relaxed) > 0.001f ||
         g_wet_set.load(std::memory_order_relaxed) > 0.001f ||  // D298: rain cells' rain, the rain or the wetness set
         g_snow_cover_set.load(std::memory_order_relaxed) > 0.001f || g_snow_ever.load(std::memory_order_relaxed);  // D302: snow set, or any fallen
}

// The sea's height from the small target's copy (made a few frames ago): the view's lowest heights; where the lowest
// of them lie flat (the 5th and the 20th of a hundred within a metre), that is the sea, or a deck or an airfield
// with no sea in sight. The lowest such seen in the last minutes is taken.
// D275: the clouds' shadow map (the user, 30 Nov 2026: "Cloud shadow map, then sky next"; after three-geospatial's
// beer shadow maps, Takram, MIT). The clouds' own shader draws it with bolt.w's 16 set (kCloudPS): 512 x 512 texels over
// 32 km of the layer round the eye, each the cloud along the light's way from the layer's top down. Two textures by
// turns: the one drawn into is not the one the shader's resources hold (the mode does not read it, but it is bound);
// the march that follows reads the one just drawn. Leaves `k` with shadow_map.w 1 in the constants.
// NXR_CLOUD_SHADOW=0 (a developer's): none.
void Sky::DrawCloudShadow(IDeviceContext* context, SkyConstantBlock& k) {
  static const bool off = [] {
    const char* v = std::getenv("NXR_CLOUD_SHADOW");
    return v && *v == '0';
  }();
  for (RefCntAutoPtr<ITexture>* t : {std::addressof(cloud_shadow_[0]), std::addressof(cloud_shadow_[1]),
                                      std::addressof(cloud_shadow_aux_)}) {
    if (*t) continue;
    TextureDesc d;
    d.Name = "NativeXRenderer clouds shadow map";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = kCloudShadowSize, d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(d, nullptr, &(*t));
  }
  auto bind = [&](ITexture* t) {
    if (auto* v = cloud_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "cloudShadowTex"))
      v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  };
  if (!cloud_shadow_[0] || !cloud_shadow_[1] || !cloud_shadow_aux_) return;
  const int into = cloud_shadow_now_ ^ 1;
  bind(cloud_shadow_[cloud_shadow_now_]);
  if (off) return;
  void* data = nullptr;
  // Drawn every third frame (the clouds drift a metre or two in that time, the map's texels are 62 m; every frame
  // it was a fifth again of the march's time, run cl_m_new): on the others the last one stands, where it was drawn.
  if (cloud_shadow_drawn_ && (cloud_shadow_frames_++ % 3) != 0) {
    k.shadow_map[0] = cloud_shadow_at_[0], k.shadow_map[1] = cloud_shadow_at_[1], k.shadow_map[3] = 1.0f;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    return;
  }
  SkyConstantBlock map = k;
  map.bolt[3] += 16.0f;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &map, sizeof(map));
  context->UnmapBuffer(constants_, MAP_WRITE);
  ITextureView* both[2] = {cloud_shadow_[into]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
                           cloud_shadow_aux_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET)};
  context->SetRenderTargets(2, both, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = viewport.Height = float(kCloudShadowSize);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(cloud_pso_);
  context->CommitShaderResources(cloud_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  cloud_shadow_now_ = into;
  bind(cloud_shadow_[into]);
  cloud_shadow_drawn_ = true;
  cloud_shadow_time_ = std::chrono::steady_clock::now();
  cloud_shadow_at_[0] = k.shadow_map[0], cloud_shadow_at_[1] = k.shadow_map[1];
  static const bool old_edge = SkyDefined("OLD_SHADOW_EDGE");  // D289 (then no soft copy made)
  cloud_shadow_soft_ok_ = !old_edge && SoftenCloudShadow(context, k);
  k.shadow_map[3] = 1.0f;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
}

// D289: the clouds' shadow map made soft for the ground's shade (the upgrade list's second step, 2 Dec 2026: "blurred,
// mipped cloud shadow map"; a cloud's shadow on the ground had an edge one texel wide, 19 m of the world, and the map
// none filtered for the air's light to come). As the map is drawn (every third frame), a Gaussian of one texel across
// then down (kShadowBlurPS: of the light let through, and of the depth) into a texture of its own, then its mips; the
// fog pass reads a mip as wide as the edge should be there (CloudShadowThrough). The clouds' own march keeps the
// map as drawn (its front, mean and depth: a blurred front means nothing). False when it could not be made (the
// fog pass then reads no map). Cost: two passes of 512 x 512 texels, seven reads each, and the mips, a third of frames.
bool Sky::SoftenCloudShadow(IDeviceContext* context, const SkyConstantBlock& k) {
  if (!shadow_blur_ps_ || !cloud_shadow_[cloud_shadow_now_]) return false;
  if (!cloud_shadow_half_ || !cloud_shadow_soft_) {
    TextureDesc d;
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = kCloudShadowSize, d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    d.Name = "NativeXRenderer clouds shadow map, blurred across";
    if (!cloud_shadow_half_) device_->CreateTexture(d, nullptr, &cloud_shadow_half_);
    d.Name = "NativeXRenderer clouds shadow map, soft";
    d.MipLevels = 6;  // 512 down to 16 texels (the fog pass reads to the 4th below the first)
    d.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;
    if (!cloud_shadow_soft_) device_->CreateTexture(d, nullptr, &cloud_shadow_soft_);
    if (!cloud_shadow_half_ || !cloud_shadow_soft_) return false;
  }
  if (!shadow_blur_pso_) {
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky shadow blur";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = TEX_FORMAT_RGBA16_FLOAT;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = shadow_blur_ps_;
    SamplerDesc point;  // (texelFetch reads: the sampler is not used, but a combined one wants one)
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    SamplerDesc repeat;
    repeat.MinFilter = repeat.MagFilter = repeat.MipFilter = FILTER_TYPE_LINEAR;
    repeat.AddressU = repeat.AddressV = repeat.AddressW = TEXTURE_ADDRESS_WRAP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "shadowInTex", point}, {SHADER_TYPE_PIXEL, "weatherTex", repeat}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 2;
    device_->CreateGraphicsPipelineState(info, &shadow_blur_pso_);
    if (shadow_blur_pso_) shadow_blur_pso_->CreateShaderResourceBinding(&shadow_blur_srb_, true);
  }
  if (!shadow_blur_srb_) return false;
  if (auto* v = shadow_blur_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "SkyConstants")) v->Set(constants_);
  if (auto* v = shadow_blur_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "weatherTex"))
    v->Set(weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  Viewport viewport;
  viewport.Width = viewport.Height = float(kCloudShadowSize);
  viewport.MaxDepth = 1.0f;
  auto pass = [&](ITexture* from, ITexture* into, float mode) {
    SkyConstantBlock blur = k;
    blur.shadow_map[3] = mode;
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &blur, sizeof(blur));
    context->UnmapBuffer(constants_, MAP_WRITE);
    ITextureView* rt = into->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    context->SetRenderTargets(1, &rt, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->SetViewports(1, &viewport, 0, 0);
    if (auto* v = shadow_blur_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "shadowInTex"))
      v->Set(from->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    context->SetPipelineState(shadow_blur_pso_);
    context->CommitShaderResources(shadow_blur_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  };
  pass(cloud_shadow_[cloud_shadow_now_], cloud_shadow_half_, 2.0f);
  pass(cloud_shadow_half_, cloud_shadow_soft_, 3.0f);
  context->GenerateMips(cloud_shadow_soft_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  return true;
}

// D301: the fog's glow (the upgrade list's ninth step: "In fog, mist, heavy rain and the ground fog, lights should
// bloom into the medium"). Whether the view holds any fog for it this pass, and how strong (native_x_renderer_fog_glow:
// below 0 derived, 0.5: half of what the fog scatters is scattered forward within the pyramid's reach; the rest is the
// fog's own light, as before). The fog it reads is the weather's: the distance fog's setting and the storm's mist
// (fog_a.x), the mist's low layer (fog_a.z), the far rain's shafts while any may fall, the ground fog (surf); not the
// clear day's air (D296) or the horizon's haze, so a clear sky's picture is the same as before. Nothing in the view:
// no pyramid (glow.x 0, the fog pass reads nothing). NXR_SKY_DEFINES=OLD_FOG_GLOW: never.
bool Sky::PrepareGlow(const Inputs& in, SkyConstantBlock& k) {
  static const bool old = SkyDefined("OLD_FOG_GLOW");
  std::fill(k.glow, k.glow + 4, 0.0f);
  std::fill(k.glow_b, k.glow_b + 4, 0.0f);
  std::fill(k.glow_c, k.glow_c + 4, 0.0f);
  glow_this_ = false;
  // (Every 10 s: of the fog passes since the last line, how many made the glow.)
  static uint32_t passes = 0, made = 0;
  static auto said_at = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  if (std::chrono::duration<double>(now - said_at).count() >= 10.0) {
    REXLOG_INFO("[native_x_renderer] sky: the fog's glow (D301): made in {} of {} fog passes{}", made, passes,
                old ? " (OLD_FOG_GLOW)" : glow_failed_ ? " (could not be made)" : "");
    said_at = now, passes = made = 0;
  }
  ++passes;
  if (old || !glow_ps_ || glow_failed_ || !FogWanted(in) || in.width < 16 || in.height < 16) return false;
  const bool fog = k.fog_a[0] > 0.0f || k.fog_a[2] > 0.0f || k.surf[3] > 0.5f || k.fog_b[1] > 0.001f || k.rain_map_d[3] > 0.5f ||
                   (k.snow_b[2] > 0.5f && k.snow[2] > 0.5f && in.wind > 0.3f);  // (D302: and snow a wind may lift: gusts from 9 m/s)
  if (!fog) return false;
  const float set = g_fog_glow.load(std::memory_order_relaxed);
  const float amount = std::isfinite(set) && set >= 0.0f ? std::min(set, 1.0f) : 0.5f;
  if (amount <= 0.0f) return false;
  // NXR_FOG_GLOW_AB=<seconds> (a developer's): the glow and none by turns, a mark at the top 208 to 224 pixels in
  // (green the glow, red none), logged at each turn; the pyramid not made in the turns without.
  static const double ab = [] {
    const char* v = std::getenv("NXR_FOG_GLOW_AB");
    const double s = v ? std::atof(v) : 0.0;
    return std::isfinite(s) && s > 0.0 ? s : 0.0;
  }();
  if (ab > 0.0) {
    static const auto start = std::chrono::steady_clock::now();
    const bool on = int64_t(std::floor(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / ab)) % 2 == 0;
    static int said = -1;
    if (int(on) != said) {
      said = int(on);
      REXLOG_INFO("[native_x_renderer] sky: fog glow A/B: {}", on ? "the glow" : "none");
    }
    k.glow[1] = on ? 2.0f : 1.0f;
    if (!on) return false;
  }
  k.glow[0] = amount, k.glow[3] = float(kGlowLevels - 1);
  glow_this_ = true;
  ++made;
  return true;
}

// D301: the pyramid (kGlowPS) from the scene before the fog (`scene`, the fog pass's own copy of it), drawn after that
// copy and before the fog's draw. Levels of half the view, a quarter, ... (6: 640 x 360 down to 20 x 11 at 1280 x 720),
// the downs, then the ups from the last but one to the first, each up copied into its mip of glow_ (the last level is
// its own down). Leaves the constants as they were (`k`). False when it could not be made (no glow then).
bool Sky::DrawGlow(IDeviceContext* context, const Inputs& in, const SkyConstantBlock& k, ITexture* scene) {
  if (!glow_this_ || !scene) return false;
  const uint32_t w0 = std::max((in.width + 1) / 2, 1u), h0 = std::max((in.height + 1) / 2, 1u);
  if (!glow_ || glow_w_ != w0 || glow_h_ != h0) {
    glow_.Release();
    for (auto& t : glow_down_) t.Release();
    for (auto& t : glow_up_) t.Release();
    glow_w_ = w0, glow_h_ = h0;
    TextureDesc d;
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    for (int i = 0; i < kGlowLevels; ++i) {
      d.Width = std::max(w0 >> i, 1u), d.Height = std::max(h0 >> i, 1u);
      d.Name = "NativeXRenderer sky fog glow, down";
      device_->CreateTexture(d, nullptr, &glow_down_[i]);
      if (i < kGlowLevels - 1) {
        d.Name = "NativeXRenderer sky fog glow, up";
        device_->CreateTexture(d, nullptr, &glow_up_[i]);
      }
    }
    d.Name = "NativeXRenderer sky fog glow";
    d.Width = w0, d.Height = h0, d.MipLevels = kGlowLevels;
    d.BindFlags = BIND_SHADER_RESOURCE;
    device_->CreateTexture(d, nullptr, &glow_);
    bool all = glow_;
    for (int i = 0; i < kGlowLevels; ++i) all = all && glow_down_[i] && (i == kGlowLevels - 1 || glow_up_[i]);
    if (!all) {
      glow_failed_ = true;
      REXLOG_WARN("[native_x_renderer] sky: the fog's glow could not be made (its textures); none from now");
      return false;
    }
  }
  if (!glow_pso_) {
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky fog glow";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = TEX_FORMAT_RGBA16_FLOAT;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = glow_ps_;
    SamplerDesc clamp_linear;
    clamp_linear.MinFilter = clamp_linear.MagFilter = clamp_linear.MipFilter = FILTER_TYPE_LINEAR;
    clamp_linear.AddressU = clamp_linear.AddressV = clamp_linear.AddressW = TEXTURE_ADDRESS_CLAMP;
    SamplerDesc repeat;
    repeat.MinFilter = repeat.MagFilter = repeat.MipFilter = FILTER_TYPE_LINEAR;
    repeat.AddressU = repeat.AddressV = repeat.AddressW = TEXTURE_ADDRESS_WRAP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "glowSrcTex", clamp_linear},
                                       {SHADER_TYPE_PIXEL, "glowLowerTex", clamp_linear},
                                       {SHADER_TYPE_PIXEL, "weatherTex", repeat}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 3;
    device_->CreateGraphicsPipelineState(info, &glow_pso_);
    if (glow_pso_) glow_pso_->CreateShaderResourceBinding(&glow_srb_, true);
    if (!glow_srb_) {
      glow_failed_ = true;
      REXLOG_WARN("[native_x_renderer] sky: the fog's glow could not be made (its pipeline); none from now");
      return false;
    }
  }
  if (auto* v = glow_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "SkyConstants")) v->Set(constants_);
  if (auto* v = glow_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "weatherTex")) v->Set(weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  auto pass = [&](ITexture* from, ITexture* lower, ITexture* into, float mode, float share, float sx, float sy) {
    const TextureDesc& fd = from->GetDesc();
    const TextureDesc& id = into->GetDesc();
    SkyConstantBlock g = k;
    g.glow_b[0] = mode, g.glow_b[1] = share, g.glow_b[2] = sx, g.glow_b[3] = sy;
    g.glow_c[0] = float(id.Width), g.glow_c[1] = float(id.Height);
    g.glow_c[2] = 1.0f / float(std::max(fd.Width, 1u)), g.glow_c[3] = 1.0f / float(std::max(fd.Height, 1u));
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &g, sizeof(g));
    context->UnmapBuffer(constants_, MAP_WRITE);
    ITextureView* rt = into->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    context->SetRenderTargets(1, &rt, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(id.Width), viewport.Height = float(id.Height), viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    if (auto* v = glow_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "glowSrcTex")) v->Set(from->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (auto* v = glow_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "glowLowerTex"))
      v->Set((lower ? lower : from)->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    context->SetPipelineState(glow_pso_);
    context->CommitShaderResources(glow_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  };
  // The first level from the view's part of the scene's texture (it can be larger than the view).
  const TextureDesc& sd = scene->GetDesc();
  const float sx = std::clamp(float(in.width) / float(std::max(sd.Width, 1u)), 0.0f, 1.0f);
  const float sy = std::clamp(float(in.height) / float(std::max(sd.Height, 1u)), 0.0f, 1.0f);
  pass(scene, nullptr, glow_down_[0], 0.0f, 0.0f, sx, sy);
  for (int i = 1; i < kGlowLevels; ++i) pass(glow_down_[i - 1], nullptr, glow_down_[i], 1.0f, 0.0f, 1.0f, 1.0f);
  for (int i = kGlowLevels - 2; i >= 0; --i) {
    ITexture* lower = i == kGlowLevels - 2 ? glow_down_[kGlowLevels - 1].RawPtr() : glow_up_[i + 1].RawPtr();
    pass(glow_down_[i], lower, glow_up_[i], 2.0f, 1.0f / float(kGlowLevels - i), 1.0f, 1.0f);
  }
  for (int i = 0; i < kGlowLevels; ++i) {
    CopyTextureAttribs copy(i == kGlowLevels - 1 ? glow_down_[i] : glow_up_[i], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, glow_,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    copy.DstMipLevel = uint32_t(i);
    context->CopyTexture(copy);
  }
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
  return true;
}

ITexture* Sky::CloudShadowForFog() {
  // (D278: the weather map without one: not read then.)
  return cloud_shadow_soft_ok_ && cloud_shadow_soft_ ? cloud_shadow_soft_.RawPtr()  // D289: the soft copy
         : cloud_shadow_[cloud_shadow_now_]          ? cloud_shadow_[cloud_shadow_now_].RawPtr()
                                                     : weather_.RawPtr();
}

// D290: the air's volume (the upgrade list's third step, 2 Dec 2026: "froxel fog volume: light shafts"; the user, 30
// Nov 2026: "Fix the light shafts, either with the screen-space sun rays, or doing it volumetric"). kFroxelCS fills it
// before the fog pass, which reads it per pixel by its depth. Only by day, with the clouds' shadows on and their map
// fresh: otherwise the fog pass draws the haze as before (k.frox.x 0). 90 columns down and as many across as keep
// the cells square on the screen (160 at 16:9, 8 x 8 pixels at 1280 x 720); 64 slices to 4 km (as far as the shadow
// map reaches with room for a low sun's slant: its 32 km of the layer are 9.6 km of the world at the usual cloud
// height). Two volumes by turns: the one drawn last frame is the history.
// OFF by default: NXR_SKY_DEFINES=FROXEL_ON turns it on (OLD_FROXEL, or no FROXEL_ON: none, the fog pass as before).
// With the clouds' base at its usual 450 m the air under them is thin, and a ray across it passes many clouds'
// shadows: what it made in the runs of 2 Dec 2026 was greyer, darker air under broken cloud and a narrower glow
// round the sun, not beams one would point at (decisions.md D290).
constexpr uint32_t kFroxelRows = 90, kFroxelSlices = 64;
constexpr float kFroxelReach = 4000.0f;
// D296 (the air in the world, the user, 3 Dec 2026: "it doesn't look like any of the fog volume or haze is actually in
// the world"): ON by default, the volume drawn whenever the fog pass is (by night too, and without the clouds' shadows:
// the air's light is there; only its shade needs the shadow map), and its light laid over the world (kFroxelCS's
// second volume, kFogPS's AirAt) in place of D238's haze. NXR_SKY_DEFINES=OLD_AIR_WORLD (or OLD_FROXEL): as before
// (and FROXEL_ON then D290 as it was). NXR_AIR_AB=<seconds> (a developer's): the new air and the old by turns, a mark at
// the top 80 to 96 pixels in (orange new, blue old), the volume not drawn in the old turns.
// The haze (air_a.y): AIR_HAZE (NXR_AIR_HAZE, 1/m at the sea, 2e-4 by default: a sight of about 18 km, a tropical
// sea's haze on a clear day; 8e-5 left the island a kilometre off hardly touched, 3e-4 began to be a mist) times 1 + (the sky's haze - 1) / 2: the sky's haze is 1 + 5 x the fog's setting + 2 x the
// weather's (Fill), so the fog's setting at its most is 3.5 times it (the fog setting's own haze, fog_a, on top).
// native_x_renderer_air_haze sets the sky's haze for it (not synced). Its scale height NXR_AIR_HAZE_H (1000 m).
static bool AirWorldOld() { return SkyDefined("OLD_AIR_WORLD") || SkyDefined("OLD_FROXEL"); }
static double AirAb() {
  static const double s = [] {
    const char* v = std::getenv("NXR_AIR_AB");
    const double d = v ? std::atof(v) : 0.0;
    return std::isfinite(d) && d > 0.0 ? d : 0.0;
  }();
  return s;
}
static bool AirAbOldTurn() {
  if (AirAb() <= 0.0) return false;
  static const auto start = std::chrono::steady_clock::now();
  return int64_t(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / AirAb()) % 2 == 1;
}
static float EnvFloat(const char* name, float fallback, float lo, float hi) {
  const char* v = std::getenv(name);
  const float f = v && *v ? float(std::atof(v)) : fallback;
  return std::isfinite(f) ? std::clamp(f, lo, hi) : fallback;
}
bool Sky::PrepareFroxels(const Inputs& in, SkyConstantBlock& k) {
  static const bool d283 = SkyDefined("FROXEL_ON") && !SkyDefined("OLD_FROXEL");
  const bool ab_old = AirAbOldTurn();
  const bool air = !AirWorldOld() && !ab_old;
  const bool was = froxel_drawn_;
  froxel_this_ = false;
  froxel_drawn_ = false;
  air_this_ = false;
  k.air_a[3] = AirAb() > 0.0 && !AirWorldOld() ? (ab_old ? 1.0f : 2.0f) : 0.0f;
  const float sun_y = k.sun_dir[1] / std::max(std::sqrt(k.sun_dir[0] * k.sun_dir[0] + k.sun_dir[1] * k.sun_dir[1] +
                                                       k.sun_dir[2] * k.sun_dir[2]), 1e-6f);
  const bool shade = k.shadow_map[3] >= 0.5f && k.layers[2] >= 0.5f && k.sun_color[3] < 0.5f && k.sun_dir[3] > 0.0f &&
                     sun_y > 0.05f;
  if (!froxel_cs_ || !in.width || !in.height || !(air || (d283 && shade))) return false;
  const uint32_t cols = std::clamp(uint32_t(std::lround(double(kFroxelRows) * in.width / in.height)), kFroxelRows, 256u);
  for (RefCntAutoPtr<ITexture>* t : {std::addressof(froxel_[0]), std::addressof(froxel_[1]), std::addressof(air_volume_)}) {
    if (*t && (*t)->GetDesc().Width == cols) continue;
    t->Release();
    TextureDesc d;
    d.Name = t == std::addressof(air_volume_) ? "NativeXRenderer sky air in the world" : "NativeXRenderer sky froxels";
    d.Type = RESOURCE_DIM_TEX_3D;
    d.Width = cols, d.Height = kFroxelRows, d.Depth = kFroxelSlices;
    d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
    device_->CreateTexture(d, nullptr, &(*t));
    if (!*t) return false;
    froxel_drawn_ = false;
  }
  if (!air_columns_ || air_columns_->GetDesc().Width != cols) {  // D296: the air's colour by direction
    air_columns_.Release();
    TextureDesc d;
    d.Name = "NativeXRenderer sky air's colour by direction";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = cols, d.Height = kFroxelRows;
    d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
    device_->CreateTexture(d, nullptr, &air_columns_);
    if (!air_columns_) return false;
  }
  if (!froxel_pso_) {
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky froxels";
    info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    info.pCS = froxel_cs_;
    SamplerDesc lin, wrap;
    lin.MinFilter = lin.MagFilter = lin.MipFilter = FILTER_TYPE_LINEAR;
    lin.AddressU = lin.AddressV = lin.AddressW = TEXTURE_ADDRESS_CLAMP;
    wrap.MinFilter = wrap.MagFilter = wrap.MipFilter = FILTER_TYPE_LINEAR;
    wrap.AddressU = wrap.AddressV = wrap.AddressW = TEXTURE_ADDRESS_WRAP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "cloudShadowTex", lin},
                                       {SHADER_TYPE_COMPUTE, "froxelLastTex", lin},
                                       {SHADER_TYPE_COMPUTE, "weatherTex", wrap},
                                       {SHADER_TYPE_COMPUTE, "skyTableTex", lin},  // D296
                                       {SHADER_TYPE_COMPUTE, "airThroughTex", lin},
                                       {SHADER_TYPE_COMPUTE, "airManyTex", lin}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 6;
    device_->CreateComputePipelineState(info, &froxel_pso_);
    if (froxel_pso_) froxel_pso_->CreateShaderResourceBinding(&froxel_srb_, true);
    if (!froxel_srb_) REXLOG_ERROR("[native_x_renderer] sky: no pipeline for the air's volume (froxels)");
  }
  if (!froxel_srb_) return false;
  // This frame's view: the clip x, y, w from a world offset (the inverse of the rays' rows), for the next frame.
  double a[3][3];
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) a[r][c] = in.inverse[r][c];
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (!(std::fabs(det) > 1e-12) || !std::isfinite(det)) return false;
  float m[3][4] = {};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) {
      const int r1 = (c + 1) % 3, r2 = (c + 2) % 3, c1 = (r + 1) % 3, c2 = (r + 2) % 3;
      m[r][c] = float((a[r1][c1] * a[r2][c2] - a[r1][c2] * a[r2][c1]) / det);  // (the adjugate's transpose, over det)
    }
  // The last frame's, to blend with: if it was drawn, the same size, and the eye has not jumped (30 m: a respawn).
  const float jx = in.eye[0] - froxel_last_eye_[0], jy = in.eye[1] - froxel_last_eye_[1], jz = in.eye[2] - froxel_last_eye_[2];
  const bool blend = was && jx * jx + jy * jy + jz * jz < 900.0f;
  k.frox[0] = 1.0f, k.frox[1] = kFroxelReach, k.frox[2] = float(kFroxelSlices), k.frox[3] = float(cols);
  if (air) {  // D296
    static const float haze_base = EnvFloat("NXR_AIR_HAZE", 2e-4f, 0.0f, 0.01f);
    static const float haze_h = EnvFloat("NXR_AIR_HAZE_H", 1000.0f, 50.0f, 8000.0f);
    const float set = g_air_haze_set.load(std::memory_order_relaxed);
    const float haze = std::isfinite(set) && set >= 0.0f ? std::min(set, 20.0f) : std::max(k.phys[1], 1.0f);
    // D444: the weather menu's Haze (native_x_renderer_haze, 0 none) on top, by WeatherSphere's ws_air_haze: a haze's
    // own range, to a sight of about a kilometre (NXR_SKY_DEFINES=OLD_AIR_HAZE: as the fog's setting feeds the sky's
    // haze, at most 5e-4/m more, which touched only the map's far edge). NXR_HAZE_SWEEP (tests): see SweepSet.
    static const bool old_haze_set = SkyDefined("OLD_AIR_HAZE");
    bool old_haze = old_haze_set;
    const float haze_more = SweepSet("NXR_HAZE_SWEEP", "haze", g_haze_set.load(std::memory_order_relaxed), old_haze);
    k.air_a[0] = 1.0f, k.air_a[1] = ws_air_haze(haze_base * (1.0f + 0.5f * (haze - 1.0f)), haze_more, old_haze),
    k.air_a[2] = haze_h;
    const WorldLight w = WorldLightFor(90.0f - std::acos(std::clamp(sun_y, -1.0f, 1.0f)) * 57.29578f);
    // (As Fill greys the palette by the clouds: none taken to the most, NXR_WORLD_LIGHT's `least`.)
    k.air_b[0] = w.on ? std::clamp((1.0f - w.key) / std::max(1.0f - Tune().least, 1e-3f), 0.0f, 1.0f) : 0.0f;
    // (What the clouds round the eye let through of the sun: D295's probe, 1 without it.)
    const float set_o = g_overcast_set.load(std::memory_order_relaxed);
    k.air_b[1] = !w.on ? 1.0f : std::isfinite(set_o) && set_o >= 0.0f ? 1.0f - std::min(set_o, 1.0f)
                                                                       : Smooth(0.03f, 0.35f, g_world_sun.load(std::memory_order_relaxed));
    // D444: the distant blur (native_x_renderer_haze_blur, 0 none: the default), far detail softened as the haze hides it.
    // NXR_HAZE_BLUR_AB=<seconds> (tests): on and off by turns of that many seconds (each turn logged).
    k.air_b[2] = g_haze_blur.load(std::memory_order_relaxed);
    static const double blur_ab = [] {
      const char* v = std::getenv("NXR_HAZE_BLUR_AB");
      const double t = v ? std::atof(v) : 0.0;
      return std::isfinite(t) && t > 0.0 ? t : 0.0;
    }();
    if (blur_ab > 0.0) {
      static const auto start = std::chrono::steady_clock::now();
      const int turn = int(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / blur_ab);
      static std::atomic<int> said{-1};
      if (said.exchange(turn) != turn)
        REXLOG_INFO("[native_x_renderer] sky: the distant blur's A/B (D444): {}", turn % 2 == 0 ? "on" : "off");
      if (turn % 2 != 0) k.air_b[2] = 0.0f;
    }
    // (The sky's and the air's tables: drawn by the sky's pass with the physical sky in a 16 bit float view, D288.)
    k.air_b[3] = k.phys[0] > 0.5f && sky_table_[table_now_[2]] && air_through_[table_now_[0]] && air_many_[table_now_[1]] &&
                 air_drawn_ > 0 && !SkyDefined("OLD_AIR")
                     ? 1.0f : 0.0f;
    air_this_ = true;
  }
  for (int i = 0; i < 3; ++i) k.frox_eye[i] = froxel_last_eye_[i];
  k.frox_eye[3] = blend ? 1.0f : 0.0f;
  std::memcpy(k.frox_m, froxel_last_m_, sizeof(k.frox_m));
  std::memcpy(k.frox_ndc, froxel_last_ndc_, sizeof(k.frox_ndc));
  // Where in its cell each is looked up this frame: Halton's sequences (2, 3 across; 5 along), 64 places; a tenth of
  // this frame to nine tenths of the last (about the last ten frames).
  auto halton = [](uint32_t i, uint32_t b) {
    float f = 1.0f, r = 0.0f;
    for (; i; i /= b) f /= float(b), r += f * float(i % b);
    return r;
  };
  const uint32_t f = uint32_t(froxel_frames_++ % 64) + 1;
  k.frox_jit[0] = halton(f, 2), k.frox_jit[1] = halton(f, 3), k.frox_jit[2] = halton(f, 5);
  k.frox_jit[3] = blend ? 0.1f : 1.0f;
  std::memcpy(froxel_last_m_, m, sizeof(m));
  std::memcpy(froxel_last_ndc_, in.to_ndc, sizeof(froxel_last_ndc_));
  std::memcpy(froxel_last_eye_, in.eye, sizeof(froxel_last_eye_));
  froxel_this_ = true;
  return true;
}

void Sky::DrawFroxels(IDeviceContext* context) {
  if (!froxel_this_) return;
  const int into = froxel_now_ ^ 1;
  ITexture* out = froxel_[into];
  auto set = [&](const char* name, IDeviceObject* object) {
    if (auto* v = froxel_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
  };
  set("SkyConstants", constants_);
  set("weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("cloudShadowTex", CloudShadowForFog()->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("froxelLastTex", froxel_[froxel_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("froxelOut", out->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  // D296: the air's outputs and the tables it reads (the scene's black texel in their place without them: not read
  // then, air_b.w 0).
  set("airOut", air_volume_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  set("airColOut", air_columns_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  {
    ITexture* none = no_scene_ ? no_scene_.RawPtr() : weather_.RawPtr();
    ITexture* table = sky_table_[table_now_[2]] ? sky_table_[table_now_[2]].RawPtr() : none;
    ITexture* through = air_through_[table_now_[0]] ? air_through_[table_now_[0]].RawPtr() : none;
    ITexture* many = air_many_[table_now_[1]] ? air_many_[table_now_[1]].RawPtr() : none;
    set("skyTableTex", table->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set("airThroughTex", through->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set("airManyTex", many->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  context->SetPipelineState(froxel_pso_);
  context->CommitShaderResources(froxel_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  const TextureDesc& d = out->GetDesc();
  context->DispatchCompute(DispatchComputeAttribs((d.Width + 7) / 8, (d.Height + 7) / 8, 1));
  froxel_now_ = into;
  froxel_drawn_ = true;
}

// D292: the clouds' light cache (the upgrade list's fifth step, 2 Dec 2026: "cloud light cache"; kCloudLightCS, read by
// the march in CloudLightRead). Two volumes of the light's columns through the layer round the eye, from 300 m under
// the layer's base (its wander and the planet's curve) to its top (cloud.z + cloud.w + 400, as the march's shell):
//  - near: 512 columns each way, 125 of the layer's m apart (64 km), 64 slices of 52 m; read whole to 28 km from its
//    middle, giving way to the far one over the next 2 km;
//  - far: 256 columns each way, 625 m apart (160 km), 32 slices of 105 m; read whole to 70 km, giving way to the
//    march's own steps over the next 5 km (the march goes no further than 60 km, but a low sun's columns lean).
//    (500 m apart, read whole to 56 km: under a whole cover the far steps of the rays along the horizon, past 56 km,
//    were all of the march's saving: none, run lc_f_95.)
// (One volume a shadow map's texel apart, 32 km across, saved the march almost nothing: most of the far steps' cost in
// a level view is in the clouds past 14 km, toward the horizon, runs lc_a_45, lc_c_45_all.) Their middles where the
// light's way down from the layer's middle over the eye enters the top (a low sun's columns lean far). Every 64th row of
// each made again a frame (all of it in 64 frames, about a second at 60 frames a second, in which the sun hardly moves
// and the clouds drift some metres; every 8th, 32nd and 64th cost 0.09, 0.05 and 0.03 ms, the
// first one thread a column, the others a thread a slice). The last 2 km (near) and 4 km (far) to an edge are where a
// moving eye's new columns may not have been made yet. Out of date as a whole (and not read until made again) when the
// eye or the light jumps. R16F, 32 + 4 MB. NXR_SKY_DEFINES=OLD_CLOUD_LIGHT (or OLD_SHADE): none of it made, the march as before.
// NXR_CLOUD_LIGHT_AB=<frames> (a developer's): the march reads it, then not, by turns of that many frames, with a mark
// in the view's top left corner (green: read; red: not), for old and new in one run; the cache made all along.
// NXR_CLOUD_LIGHT_CELL, _SLICES, _EVERY (a developer's): the near volume's column width, its slices, the rows' turn.
constexpr uint32_t kCloudLightSize = 512, kCloudLightFarSize = 256, kCloudLightFarSlices = 32;
constexpr float kCloudLightFarCell = 625.0f;
static uint32_t CloudLightSlices() {  // 16, 32 or 64 (a group's threads)
  static const uint32_t n = [] {
    const char* v = std::getenv("NXR_CLOUD_LIGHT_SLICES");
    const int s = v ? std::atoi(v) : 64;
    return uint32_t(s == 16 || s == 32 || s == 64 ? s : 64);
  }();
  return n;
}
static float CloudLightCell() {  // 30 to 250 of the layer's m
  static const float c = [] {
    const char* v = std::getenv("NXR_CLOUD_LIGHT_CELL");
    return v ? std::clamp(float(std::atof(v)), 30.0f, 250.0f) : 125.0f;
  }();
  return c;
}
static uint32_t CloudLightEvery() {  // 1 to 64
  static const uint32_t e = [] {
    const char* v = std::getenv("NXR_CLOUD_LIGHT_EVERY");
    const int n = v ? std::atoi(v) : 64;
    return uint32_t(n == 1 || n == 2 || n == 4 || n == 8 || n == 16 || n == 32 || n == 64 ? n : 64);
  }();
  return e;
}
bool Sky::PrepareCloudLight(const Inputs& in, SkyConstantBlock& k) {
  static const bool old = SkyDefined("OLD_CLOUD_LIGHT") || SkyDefined("OLD_SHADE");
  static const uint32_t ab = [] {
    const char* v = std::getenv("NXR_CLOUD_LIGHT_AB");
    return uint32_t(std::clamp(v ? std::atoi(v) : 0, 0, 100000));
  }();
  cloud_light_this_ = false;
  k.cloud_light[0] = 0.0f;
  if (old || !cloud_light_cs_) return false;
  if (!cloud_light_ || !cloud_light_far_) {
    for (int far = 0; far < 2; ++far) {
      TextureDesc d;
      d.Name = far ? "NativeXRenderer sky clouds' light, far" : "NativeXRenderer sky clouds' light, near";
      d.Type = RESOURCE_DIM_TEX_3D;
      d.Width = d.Height = far ? kCloudLightFarSize : kCloudLightSize;
      d.Depth = far ? kCloudLightFarSlices : CloudLightSlices();
      d.Format = TEX_FORMAT_R16_FLOAT;
      d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
      device_->CreateTexture(d, nullptr, far ? &cloud_light_far_ : &cloud_light_);
    }
    if (!cloud_light_ || !cloud_light_far_) {
      REXLOG_ERROR("[native_x_renderer] sky: no textures for the clouds' light cache");
      cloud_light_cs_.Release();  // (not asked again)
      return false;
    }
    cloud_light_made_ = 0;
    REXLOG_INFO("[native_x_renderer] sky: the clouds' light cache (D292): near {}x{}x{} a column {:.0f} m of the layer, "
                "far {}x{}x{} {:.0f} m; every {}th row a frame",
                kCloudLightSize, kCloudLightSize, CloudLightSlices(), CloudLightCell(), kCloudLightFarSize,
                kCloudLightFarSize, kCloudLightFarSlices, kCloudLightFarCell, CloudLightEvery());
  }
  if (!cloud_light_pso_) {
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky clouds' light";
    info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    info.pCS = cloud_light_cs_;
    SamplerDesc clamp, wrap;
    clamp.MinFilter = clamp.MagFilter = clamp.MipFilter = FILTER_TYPE_LINEAR;
    clamp.AddressU = clamp.AddressV = clamp.AddressW = TEXTURE_ADDRESS_CLAMP;
    wrap.MinFilter = wrap.MagFilter = wrap.MipFilter = FILTER_TYPE_LINEAR;
    wrap.AddressU = wrap.AddressV = wrap.AddressW = TEXTURE_ADDRESS_WRAP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "weatherTex", wrap},
                                       {SHADER_TYPE_COMPUTE, "shapeTex", wrap},
                                       {SHADER_TYPE_COMPUTE, "detailTex", wrap},
                                       {SHADER_TYPE_COMPUTE, "stormCloudTex", clamp},
                                       {SHADER_TYPE_COMPUTE, "stormConvTex", clamp},
                                       {SHADER_TYPE_COMPUTE, "cloudMassTex", clamp}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 6;
    device_->CreateComputePipelineState(info, &cloud_light_pso_);
    if (cloud_light_pso_) cloud_light_pso_->CreateShaderResourceBinding(&cloud_light_srb_, true);
    if (!cloud_light_srb_) {
      REXLOG_ERROR("[native_x_renderer] sky: no pipeline for the clouds' light cache");
      cloud_light_cs_.Release();
      return false;
    }
  }
  // The eye in the layer and the light the cache is made for (the moon's at night, as the march's), as the shader has it.
  const float scale = std::max(k.misc[2], 1e-3f);
  const float e[3] = {k.eye[0] / scale, k.eye[1] / scale, k.eye[2] / scale};
  const float* l0 = k.sun_color[3] > 0.5f ? k.moon_dir : k.sun_dir;
  float l[3] = {l0[0], l0[1], l0[2]};
  float len = std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
  if (!(len > 1e-6f) || !std::isfinite(len) || !std::isfinite(e[0]) || !std::isfinite(e[2])) return false;
  for (float& c : l) c /= len;
  l[1] = std::max(l[1], 0.12f);
  len = std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
  for (float& c : l) c /= len;
  const float cell = CloudLightCell();
  const uint32_t every = CloudLightEvery();
  // All of it out of date when the eye jumps (a respawn, the cloud height set: 8 near columns in a frame) or the light
  // does (night and day handing over, the hour set: half a degree in a frame), or when it was last made over half a
  // second ago (the clouds may have changed while the sky was not drawn).
  const float dx = e[0] - cloud_light_eye_[0], dy = e[1] - cloud_light_eye_[1], dz = e[2] - cloud_light_eye_[2];
  const float turn = l[0] * cloud_light_dir_[0] + l[1] * cloud_light_dir_[1] + l[2] * cloud_light_dir_[2];
  if (dx * dx + dy * dy + dz * dz > 64.0f * cell * cell || turn < 0.99996f ||
      !(in.seconds >= cloud_light_at_ && in.seconds - cloud_light_at_ < 0.5))
    cloud_light_made_ = 0;
  cloud_light_at_ = in.seconds;
  std::memcpy(cloud_light_eye_, e, sizeof(cloud_light_eye_));
  std::memcpy(cloud_light_dir_, l, sizeof(cloud_light_dir_));
  cloud_light_made_ = std::min(cloud_light_made_ + 1, every);
  const bool whole = cloud_light_made_ >= every;
  const bool read_now = whole && (ab == 0 || (cloud_light_frames_ / ab) % 2 == 0);
  if (ab > 0 && cloud_light_frames_ % ab == 0)
    REXLOG_INFO("[native_x_renderer] sky: the clouds' light cache A/B: {} from here", read_now ? "read" : "not read");
  ++cloud_light_frames_;
  // Their middles: where the light's way down from the layer's middle over the eye enters the top.
  const float y_lo = k.cloud[2] - 300.0f, span = k.cloud[3] + 700.0f;
  const float lean = (y_lo + span - (k.cloud[2] + 0.5f * k.cloud[3])) / l[1];
  const float mx = e[0] + l[0] * lean, mz = e[2] + l[2] * lean;
  k.cloud_light[0] = (read_now ? 1.0f : 0.0f) + (ab > 0 ? 2.0f : 0.0f);
  k.cloud_light[1] = float(kCloudLightSize), k.cloud_light[2] = cell, k.cloud_light[3] = 8.0f * kCloudLightFarCell;
  k.cloud_light_b[0] = y_lo, k.cloud_light_b[1] = span;
  k.cloud_light_b[2] = std::round(mx / cell), k.cloud_light_b[3] = std::round(mz / cell);
  k.cloud_light_c[0] = float(cloud_light_row_ % every), k.cloud_light_c[1] = float(every);
  k.cloud_light_c[2] = float(kCloudLightSize / 2 - 32) * cell, k.cloud_light_c[3] = 16.0f * cell;
  k.cloud_light_d[0] = kCloudLightFarCell, k.cloud_light_d[1] = float(kCloudLightFarSize / 2 - 16) * kCloudLightFarCell;
  k.cloud_light_d[2] = std::round(mx / kCloudLightFarCell), k.cloud_light_d[3] = std::round(mz / kCloudLightFarCell);
  cloud_light_row_ = (cloud_light_row_ + 1) % every;
  cloud_light_this_ = true;
  return true;
}

void Sky::DrawCloudLight(IDeviceContext* context, const Inputs& in) {
  if (!cloud_light_this_ || !cloud_light_srb_) return;
  auto set = [&](const char* name, IDeviceObject* object) {
    if (auto* v = cloud_light_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
  };
  set("SkyConstants", constants_);
  set("weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("shapeTex", shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("detailTex", detail_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("stormCloudTex", StormCloudView(in));
  set("stormConvTex", StormCloudView(in, true));
  set("cloudMassTex", in.cloud_mass && in.cloud_mass_size > 0.0f ? in.cloud_mass : StormCloudView(in));
  set("cloudLightOut", cloud_light_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  set("cloudLightFarOut", cloud_light_far_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  context->SetPipelineState(cloud_light_pso_);
  context->CommitShaderResources(cloud_light_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  // (Groups of 64 threads, a column's slices each, two columns to a group with 32: kCloudLightCS; the near volume's
  // groups first.)
  const uint32_t every = CloudLightEvery();
  auto groups = [every](uint32_t n, uint32_t slices) {
    const uint32_t per = 64 / std::min(slices, 64u);
    return (n * ((n + every - 1) / every) + per - 1) / per;
  };
  context->DispatchCompute(
      DispatchComputeAttribs(groups(kCloudLightSize, CloudLightSlices()) + groups(kCloudLightFarSize, kCloudLightFarSlices), 1, 1));
}

// D298: the rain where the rain cloud is, and the ground's wetness from the rain that fell (the upgrade list's seventh
// step; the user's weather model, 3 Dec 2026: "where rain falls from where the rain cloud is; wetness and puddles from
// rain accumulated and drying", each derived with an override). Before, the rain, the far shafts, the lens, what is held
// in the hand, the ground's wet look and the rain's sound all followed one number, the weather at the eye (storm.h's
// WeatherAt), so a rain cell drawn overhead (D297) rained nothing, and the ground dried the moment the rain stopped.
// The rain map (kRainMapCS): 128 x 128 texels of 200 m round the eye (25.6 km), made every 4th fog pass from the clouds'
// own density (the rain cells, the storm's raining columns) and the storm's rain shield; the wetness carried on in it.
// The rain at the eye is read back (a 2 x 2 copy, read at the next making) for what the CPU drives: the lens, what is
// held, the sound (RainHere); the fog pass reads the map itself: the streaks at the eye, the far shafts along each ray
// and the wet look where each pixel's ground is. The wetness's rates (rain_map_c): wet at 1/40 s at full rain (a
// downpour soaks the ground in about two minutes, a drizzle more slowly and less), dry at (0.35 + 1.3 x the sunshine)
// (1 + 0.8 x the wind) / 900 s once the rain stops: about 7 minutes to a third under a clear noon sun with a breeze, half
// an hour under an overcast or at night. NXR_WET_CLOCK=<x> (a developer's): the wetness's clock x times as fast.
// NXR_SKY_DEFINES=OLD_RAIN_MAP: none of it made, all as before. NXR_RAIN_MAP_AB=<s> (a developer's): the map read and not
// by turns of that many seconds, a mark at the top 144 to 160 pixels in (green read, red not), made all along (the
// wetness kept); NXR_RAIN_MAP_LOG=<s>: a line every that many seconds (10 by default) of what it says at the eye.
constexpr uint32_t kRainMapSize = 128;
constexpr float kRainMapCell = 200.0f;
bool Sky::PrepareRainMap(IDeviceContext* context, const Inputs& in, SkyConstantBlock& k) {
  static const bool old = SkyDefined("OLD_RAIN_MAP");
  static const double ab = [] {
    const char* v = std::getenv("NXR_RAIN_MAP_AB");
    const double s = v ? std::atof(v) : 0.0;
    return std::isfinite(s) && s > 0.0 ? s : 0.0;
  }();
  static const double clock = [] {
    const char* v = std::getenv("NXR_WET_CLOCK");
    const double s = v ? std::atof(v) : 1.0;
    return std::isfinite(s) && s > 0.0 ? std::min(s, 1000.0) : 1.0;
  }();
  static const double log_every = [] {
    const char* v = std::getenv("NXR_RAIN_MAP_LOG");
    const double s = v ? std::atof(v) : 10.0;
    return std::isfinite(s) && s > 0.0 ? s : 10.0;
  }();
  rain_map_this_ = false;
  for (float* v : {k.rain_map, k.rain_map_c, k.rain_map_d}) std::fill(v, v + 4, 0.0f);
  k.rain_map_b[1] = k.rain_map_b[2] = -1.0f;
  if (old || !rain_map_cs_) return false;
  if (!rain_map_[0] || !rain_map_[1] || !rain_map_read_ || !rain_map_none_) {
    for (int i = 0; i < 2; ++i) {
      TextureDesc d;
      d.Name = "NativeXRenderer sky rain map";
      d.Type = RESOURCE_DIM_TEX_2D;
      d.Width = d.Height = kRainMapSize;
      d.Format = TEX_FORMAT_RGBA32_FLOAT;  // (the wetness's steps are a few ten thousandths: too fine for halves)
      d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
      device_->CreateTexture(d, nullptr, &rain_map_[i]);
    }
    TextureDesc r;
    r.Name = "NativeXRenderer sky rain map, read";
    r.Type = RESOURCE_DIM_TEX_2D;
    r.Width = r.Height = 2;
    r.Format = TEX_FORMAT_RGBA32_FLOAT;
    r.Usage = USAGE_STAGING;
    r.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(r, nullptr, &rain_map_read_);
    TextureDesc z;
    z.Name = "NativeXRenderer sky no rain map";
    z.Type = RESOURCE_DIM_TEX_2D;
    z.Width = z.Height = 1;
    z.Format = TEX_FORMAT_RGBA32_FLOAT;
    z.Usage = USAGE_IMMUTABLE;
    z.BindFlags = BIND_SHADER_RESOURCE;
    const float nothing[4] = {};
    TextureSubResData texel{nothing, sizeof(nothing)};
    TextureData data(&texel, 1);
    device_->CreateTexture(z, &data, &rain_map_none_);
    if (!rain_map_[0] || !rain_map_[1] || !rain_map_read_ || !rain_map_none_) {
      REXLOG_ERROR("[native_x_renderer] sky: no textures for the rain map");
      rain_map_cs_.Release();  // (not asked again)
      return false;
    }
    rain_map_made_ = false, rain_map_reset_ = true;
    REXLOG_INFO("[native_x_renderer] sky: the rain map (D298): {}x{} texels of {:.0f} m round the eye", kRainMapSize,
                kRainMapSize, kRainMapCell);
  }
  if (!rain_map_pso_) {
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky rain map";
    info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    info.pCS = rain_map_cs_;
    SamplerDesc clamp, wrap, point;
    clamp.MinFilter = clamp.MagFilter = clamp.MipFilter = FILTER_TYPE_LINEAR;
    clamp.AddressU = clamp.AddressV = clamp.AddressW = TEXTURE_ADDRESS_CLAMP;
    wrap.MinFilter = wrap.MagFilter = wrap.MipFilter = FILTER_TYPE_LINEAR;
    wrap.AddressU = wrap.AddressV = wrap.AddressW = TEXTURE_ADDRESS_WRAP;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "weatherTex", wrap},
                                       {SHADER_TYPE_COMPUTE, "shapeTex", wrap},
                                       {SHADER_TYPE_COMPUTE, "detailTex", wrap},
                                       {SHADER_TYPE_COMPUTE, "stormCloudTex", clamp},
                                       {SHADER_TYPE_COMPUTE, "stormConvTex", clamp},
                                       {SHADER_TYPE_COMPUTE, "cloudMassTex", clamp},
                                       {SHADER_TYPE_COMPUTE, "rainLastTex", point}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 7;
    device_->CreateComputePipelineState(info, &rain_map_pso_);
    if (rain_map_pso_) rain_map_pso_->CreateShaderResourceBinding(&rain_map_srb_, true);
    if (!rain_map_srb_) {
      REXLOG_ERROR("[native_x_renderer] sky: no pipeline for the rain map");
      rain_map_cs_.Release();
      return false;
    }
  }
  const auto now = std::chrono::steady_clock::now();
  // What the last map made said at the eye (its 2 x 2 copy, made 4 fog passes ago): the rain there and the wetness,
  // between the four texels by where the eye was in them.
  if (rain_map_wait_ > 0 && --rain_map_wait_ == 0) {
    MappedTextureSubresource mapped;
    context->MapTextureSubresource(rain_map_read_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (mapped.pData) {
      float t[2][2][4];
      for (int y = 0; y < 2; ++y)
        std::memcpy(t[y], static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.Stride, sizeof(t[y]));
      context->UnmapTextureSubresource(rain_map_read_, 0, 0);
      const float fx = std::clamp(rain_map_eye_[0], 0.0f, 1.0f), fz = std::clamp(rain_map_eye_[1], 0.0f, 1.0f);
      auto at = [&](int c) {
        return Lerp(Lerp(t[0][0][c], t[0][1][c], fx), Lerp(t[1][0][c], t[1][1][c], fx), fz);
      };
      const float r = at(0), w = at(1), c = at(3);
      if (std::isfinite(r) && std::isfinite(w)) {
        rain_here_ = std::clamp(r, 0.0f, 1.0f), wet_here_ = std::clamp(w, 0.0f, 1.0f);
        rain_here_known_ = true, rain_here_at_ = now;
      }
      if (std::isfinite(c)) snow_here_ = std::clamp(c, 0.0f, 1.0f);  // D302
    }
  }
  // Made every 4th fog pass (and at once when there is none); its constants for the fog's read are the latest made's.
  const bool due = !rain_map_made_ || rain_map_frames_ % 4 == 0;
  ++rain_map_frames_;
  float cell_at[2] = {rain_map_at_[0], rain_map_at_[1]};
  // How much sun shines (the sun up, the direct light the clouds leave it, D295's): for the drying and the snow's melt.
  const float sunshine = (1.0f - std::clamp(k.sun_color[3], 0.0f, 1.0f)) * Smooth(0.0f, 0.35f, k.sun_dir[1]) *
                         std::clamp(k.world_light[0] > 0.0f ? k.world_light[0] : 1.0f, 0.0f, 1.0f) *
                         (1.0f - 0.75f * std::clamp(k.layers[3], 0.0f, 1.0f));
  if (due) {
    const float ex = in.eye[0] / kRainMapCell, ez = in.eye[2] / kRainMapCell;
    if (!std::isfinite(ex) || !std::isfinite(ez) || std::abs(ex) > 1e6f || std::abs(ez) > 1e6f) return false;
    cell_at[0] = std::floor(ex) - float(kRainMapSize / 2), cell_at[1] = std::floor(ez) - float(kRainMapSize / 2);
    double dt = rain_map_made_ ? std::chrono::duration<double>(now - rain_map_time_).count() : 0.0;
    dt = std::clamp(std::isfinite(dt) ? dt : 0.0, 0.0, 2.0) * clock;  // (a long hitch is not a long drying)
    rain_map_time_ = now;
    // How fast it dries: by the sunshine and the wind.
    const float drying = (0.35f + 1.3f * sunshine) * (1.0f + 0.8f * std::clamp(in.wind, 0.0f, 1.0f)) / 900.0f;
    k.rain_map_c[0] = float(dt), k.rain_map_c[1] = 1.0f / 40.0f, k.rain_map_c[2] = drying;
    rain_dry_rate_ = drying;
    k.rain_map_c[3] = rain_map_reset_ || !rain_map_made_ ? 1.0f : 0.0f;
    k.rain_map_d[0] = rain_map_at_[0], k.rain_map_d[1] = rain_map_at_[1], k.rain_map_d[2] = rain_map_made_ ? 1.0f : 0.0f;
    rain_map_last_at_[0] = rain_map_at_[0], rain_map_last_at_[1] = rain_map_at_[1];
    rain_map_at_[0] = cell_at[0], rain_map_at_[1] = cell_at[1];
    // (Where the eye is in the 2 x 2 texels copied out: those round it, by their middles.)
    const float ux = ex - cell_at[0] - 0.5f, uz = ez - cell_at[1] - 0.5f;
    rain_map_eye_[0] = ux - std::floor(ux), rain_map_eye_[1] = uz - std::floor(uz);
    rain_map_this_ = true;
  }
  PrepareSnow(in, k, sunshine, due);  // D302
  float rain_set = g_rain_set.load(std::memory_order_relaxed);
  const float wet_set = g_wet_set.load(std::memory_order_relaxed);
  {
    // NXR_RAIN_SET_AT=<from>,<to>,<rain> (a developer's, for the wetness's rise and drying in one run): the rain set
    // everywhere from `from` to `to` seconds after the first map, none set before and after (the clouds' own then).
    static const std::array<double, 3> set_at = [] {
      std::array<double, 3> s{-1.0, -1.0, 0.0};
      if (const char* v = std::getenv("NXR_RAIN_SET_AT"))
        if (std::sscanf(v, "%lf,%lf,%lf", &s[0], &s[1], &s[2]) != 3) s = {-1.0, -1.0, 0.0};
      return s;
    }();
    static const auto first = now;
    const double since = std::chrono::duration<double>(now - first).count();
    if (set_at[1] > set_at[0] && set_at[0] >= 0.0 && !(rain_set >= 0.0f)) {
      static int was = -1;
      const bool in_it = since >= set_at[0] && since < set_at[1];
      if (int(in_it) != was) {
        was = int(in_it);
        REXLOG_INFO("[native_x_renderer] sky: the rain map's test: the rain {} {:.2f} ({:.0f} s)",
                    in_it ? "set to" : "the clouds' own, not", set_at[2], since);
      }
      if (in_it) rain_set = float(set_at[2]);
    }
    // NXR_RAIN_WAVE=<low>,<high>,<period>[,<from>] (a developer's, D305: the fall's test): the rain set everywhere rising
    // and falling between low and high, a sine of that period (s), from `from` seconds after the first map (0).
    static const std::array<double, 4> wave = [] {
      std::array<double, 4> s{-1.0, -1.0, 0.0, 0.0};
      if (const char* v = std::getenv("NXR_RAIN_WAVE"))
        if (std::sscanf(v, "%lf,%lf,%lf,%lf", &s[0], &s[1], &s[2], &s[3]) < 3 || !(s[2] > 0.0)) s = {-1.0, -1.0, 0.0, 0.0};
      return s;
    }();
    if (wave[0] >= 0.0 && wave[1] >= 0.0 && !(rain_set >= 0.0f) && since >= wave[3])
      rain_set = float(wave[0] + (wave[1] - wave[0]) * (0.5 - 0.5 * std::cos(6.283185307 * (since - wave[3]) / wave[2])));
  }
  k.rain_map_b[1] = std::isfinite(rain_set) && rain_set >= 0.0f ? std::min(rain_set, 1.0f) : -1.0f;
  k.rain_map_b[2] = std::isfinite(wet_set) && wet_set >= 0.0f ? std::min(wet_set, 1.0f) : -1.0f;
  {
    // D428: whether it snows on this map, for the grass's white: the snow's share of what falls (the temperature's,
    // D302) times whether anything falls on the map: the rain set everywhere (the Christmas preset's, D317), the rain
    // cells' state (D293: rain from 40% of the weather outside a storm), a storm, or the rain at the eye.
    const bool fresh_here = rain_here_known_ && now - rain_here_at_ < std::chrono::seconds(2);
    float falls = std::max(k.rain_map_b[1], 0.0f);
    falls = std::max(falls, std::clamp(k.rain_cloud[0], 0.0f, 1.0f));
    falls = std::max(falls, Smooth(0.55f, 0.95f, std::clamp(in.weather, 0.0f, 1.0f)));
    if (fresh_here) falls = std::max(falls, rain_here_);
    // (12 Dec 2026, the owner: the grass and the ground white "during snow build-up too". The white follows the snow
    // that lies at the eye (D302's cover, read back from the rain map): it whitens as the snow builds, from a trace to
    // 60% cover, and goes back to green as it melts. Falling snow alone, with none lying yet, no longer whitens it.)
    (void)falls;
    snow_grass_ = Smooth(0.02f, 0.6f, std::clamp(snow_here_, 0.0f, 1.0f));
    snow_grass_at_ = now;
  }
  // Whether any rain may fall in sight (the far shafts are marched only then): rain cells, a storm, or the rain set.
  k.rain_map_d[3] = k.cloud_kinds[1] < 1.5f || k.rain_cloud[0] > 0.001f || k.storm_b[2] > 0.5f || k.rain_map_b[1] > 0.0f ||
                            k.fog_b[1] > 0.0f
                        ? 1.0f : 0.0f;
  bool read = rain_map_made_ || rain_map_this_;
  if (ab > 0.0) {
    static const auto start = std::chrono::steady_clock::now();
    static int was = -1;
    const bool on = int64_t(std::chrono::duration<double>(now - start).count() / ab) % 2 == 0;
    if (int(on) != was) {
      was = int(on);
      REXLOG_INFO("[native_x_renderer] sky: rain map A/B: {}", on ? "new" : "old");
    }
    read = read && on;
  }
  k.rain_map[0] = cell_at[0], k.rain_map[1] = cell_at[1], k.rain_map[2] = kRainMapCell;
  // (+4: rain cells in the sky or the rain set: the map is read along the far shafts' march; without, the storm's own.)
  const bool cells = k.cloud_kinds[1] < 1.5f || k.rain_map_b[1] >= 0.0f || (k.cloud_kinds[3] > 0.5f && k.rain_cloud[0] > 0.001f);
  k.rain_map[3] = (read ? 1.0f : 0.0f) + (ab > 0.0 ? 2.0f : 0.0f) + (cells ? 4.0f : 0.0f);
  // The rain here for what the CPU drives (the lens, what is held, Fog's lens block reads fog_b.w): the map's at the
  // eye, under the cloud base; the same set everywhere if it is set.
  const bool fresh = rain_here_known_ && now - rain_here_at_ < std::chrono::seconds(2);
  if (read && k.mass_w[3] < 0.5f && (fresh || k.rain_map_b[1] >= 0.0f)) {
    // (The storm's own at the eye itself as before, whatever the map's 200 m texels blended: as the fog pass has it.)
    const float here = k.rain_map_b[1] >= 0.0f ? k.rain_map_b[1]
                                                : std::max(rain_here_, Smooth(0.55f, 0.95f, std::clamp(in.weather, 0.0f, 1.0f)));
    k.fog_b[3] = here * k.rain_map_b[3];
    // (D302: the rain's sound for the share that is rain: snow falls quietly.)
    NoteRainHere(here * (1.0f - snow_share_now_), k.rain_map_b[2] >= 0.0f ? k.rain_map_b[2] : wet_here_);
  }
  // (NXR_RAIN_MAP_LOG: the whole map, copied with a making a log line ago, read: where it rains round the eye.)
  static const bool log_set = std::getenv("NXR_RAIN_MAP_LOG") != nullptr;
  if (rain_map_full_wait_ > 0 && --rain_map_full_wait_ == 0 && rain_map_full_) {
    MappedTextureSubresource mapped;
    context->MapTextureSubresource(rain_map_full_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (mapped.pData) {
      const int n = int(kRainMapSize);
      int near_raining = 0, raining = 0;
      float nearest_rain = 1e9f, nearest_dry = 1e9f, rain_dir[2] = {}, dry_dir[2] = {};
      double wet_sum = 0.0;
      for (int y = 0; y < n; ++y) {
        const float* row = reinterpret_cast<const float*>(static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.Stride);
        for (int x = 0; x < n; ++x) {
          const float r = row[x * 4], w = row[x * 4 + 1];
          const float dx = (rain_map_full_at_[0] + x + 0.5f) * kRainMapCell - rain_map_full_eye_[0];
          const float dz = (rain_map_full_at_[1] + y + 0.5f) * kRainMapCell - rain_map_full_eye_[1];
          const float d = std::sqrt(dx * dx + dz * dz);
          if (!std::isfinite(r) || !std::isfinite(w) || d > 6000.0f) continue;
          ++near_raining, wet_sum += w;
          if (r > 0.3f) {
            ++raining;
            if (d < nearest_rain) nearest_rain = d, rain_dir[0] = dx, rain_dir[1] = dz;
          } else if (d < nearest_dry) {
            nearest_dry = d, dry_dir[0] = dx, dry_dir[1] = dz;
          }
        }
      }
      context->UnmapTextureSubresource(rain_map_full_, 0, 0);
      REXLOG_INFO("[native_x_renderer] sky: the rain map (D298) within 6 km: raining (over 0.3) {:.2f} of it, the ground's "
                  "wetness {:.3f} on the whole; the nearest rain {:.0f} m off ({:+.0f} {:+.0f}), the nearest dry {:.0f} m "
                  "off ({:+.0f} {:+.0f})",
                  near_raining ? float(raining) / float(near_raining) : 0.0f, near_raining ? wet_sum / near_raining : 0.0,
                  std::min(nearest_rain, 99999.0f), rain_dir[0], rain_dir[1], std::min(nearest_dry, 99999.0f), dry_dir[0],
                  dry_dir[1]);
    }
  }
  static auto said = std::chrono::steady_clock::time_point{};
  if (now - said > std::chrono::duration<double>(log_every)) {
    said = now;
    rain_map_full_due_ = log_set;
    REXLOG_INFO("[native_x_renderer] sky: the rain map (D298): {}; the rain here {:.3f} (as the weather here had it {:.3f}), "
                "the ground here wet {:.3f}; drying {:.5f}/s, the wetness's clock x{:.0f}; the rain cells' level {:.3f}, "
                "the rain's state {:.2f}; set: rain {:.2f}, wet {:.2f}; the eye {:.0f} {:.0f}",
                read ? "read" : "not read", rain_here_, Smooth(0.55f, 0.95f, std::clamp(in.weather, 0.0f, 1.0f)),
                wet_here_, rain_dry_rate_, clock, k.cloud_kinds[1], k.rain_cloud[0],
                k.rain_map_b[1], k.rain_map_b[2], in.eye[0], in.eye[2]);
  }
  return rain_map_this_;
}

// D302: snow (the user, 30 Nov 2026: "With the holidays coming up, I'd love to add Snow, blizzards, and snow building
// up on the ground for fun"; the weather model's state "precipitation rate with temperature (rain or snow)" and derived
// "snow cover from snowfall and melting"). The temperature (native_x_renderer_temperature, degrees C, a state of its
// own: by default 15, where nothing changes) says what share of what falls is snow: none over 2 degrees, all under -1,
// sleet between. The cover, in the rain map's a (kRainMapCS), grows with the snow that falls at a place, from bare to
// whole in 10 minutes of the heaviest snow (half an hour of a light one), and melts over freezing (at 5 degrees in 15
// minutes) and in the sun near it (from -6 degrees: a whole cover in 40 minutes of full sun at 0); melting it wets the
// ground under it (D298's wetness). native_x_renderer_snow_cover sets it everywhere (snow on the ground under a clear
// sky). NXR_WET_CLOCK speeds its clock as the wetness's. NXR_SKY_DEFINES=OLD_SNOW: none of it (rain whatever the
// temperature). NXR_SNOW_AB=<s> (a developer's): the fog pass draws the snow and none by turns of that many seconds (the
// cover kept on growing), a mark at the top 240 to 256 pixels in (white the snow, black none).
void Sky::PrepareSnow(const Inputs& in, SkyConstantBlock& k, float sunshine, bool due) {
  static const bool old = SkyDefined("OLD_SNOW");
  static const double ab = [] {
    const char* v = std::getenv("NXR_SNOW_AB");
    const double s = v ? std::atof(v) : 0.0;
    return std::isfinite(s) && s > 0.0 ? s : 0.0;
  }();
  std::fill(k.snow, k.snow + 4, 0.0f);
  std::fill(k.snow_b, k.snow_b + 4, 0.0f);
  k.snow[1] = -1.0f;
  snow_share_now_ = 0.0f;
  SetLightningSnowShare(0.0f);  // (D457)
  if (old) return;
  float t = g_temperature.load(std::memory_order_relaxed);
  {
    // NXR_SNOW_TEMP_AT=<from>,<degrees> (a developer's, for the snow's fall and its melt in one run): the temperature
    // set to that from `from` seconds after the first fog pass on.
    static const std::array<double, 2> at = [] {
      std::array<double, 2> s{-1.0, 0.0};
      if (const char* v = std::getenv("NXR_SNOW_TEMP_AT"))
        if (std::sscanf(v, "%lf,%lf", &s[0], &s[1]) != 2) s = {-1.0, 0.0};
      return s;
    }();
    static const auto first = std::chrono::steady_clock::now();
    if (at[0] >= 0.0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count() >= at[0]) {
      static bool said = false;
      if (!said) REXLOG_INFO("[native_x_renderer] sky: the snow's test: the temperature now {:.1f} C", at[1]);
      said = true;
      t = float(at[1]);
    }
  }
  t = std::isfinite(t) ? std::clamp(t, -60.0f, 60.0f) : 15.0f;
  const float share = 1.0f - Smooth(-1.0f, 2.0f, t);
  const float set = g_snow_cover_set.load(std::memory_order_relaxed);
  const float cover_set = std::isfinite(set) && set >= 0.0f ? std::min(set, 1.0f) : -1.0f;
  // NXR_SNOW_RATE_SCALE=<x> (a developer's, D438: the build-up and its melt in a short run): both rates that many times.
  static const float rate_scale = [] {
    const char* v = std::getenv("NXR_SNOW_RATE_SCALE");
    const float x = v ? float(std::atof(v)) : 1.0f;
    return std::isfinite(x) && x > 0.0f ? std::min(x, 100.0f) : 1.0f;
  }();
  snow_grow_rate_ = rate_scale / 600.0f;
  snow_melt_rate_ = rate_scale * (std::max(t, 0.0f) / 4500.0f + std::clamp(sunshine, 0.0f, 1.0f) * Smooth(-6.0f, 0.0f, t) / 2400.0f);
  // D493 (the owner: "Let's focus on getting the snow done right now", the measured rates first): build-up +0.0075/s at
  // the heaviest snowfall, melt in the rain over freezing -0.011/s (weather-spec-package.md, Surface rates).
  if (REXCVAR_GET(native_x_renderer_snow_rates_measured)) {
    snow_grow_rate_ = rate_scale * 0.0075f;
    if (rain_here_ * (1.0f - share) > 0.02f) snow_melt_rate_ = std::max(snow_melt_rate_, rate_scale * 0.011f * Smooth(0.0f, 1.0f, t));
  }
  k.snow[0] = share, k.snow[1] = cover_set, k.snow[2] = 1.0f, k.snow[3] = t;
  k.snow_b[0] = snow_grow_rate_, k.snow_b[1] = snow_melt_rate_;
  if (share > 0.0f || cover_set > 0.0f) snow_ever_ = true, g_snow_ever.store(true, std::memory_order_relaxed);
  k.snow_b[2] = snow_ever_ ? 1.0f : 0.0f;
  if (ab > 0.0) {
    static const auto start = std::chrono::steady_clock::now();
    const bool on = int64_t(std::floor(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / ab)) % 2 == 0;
    static int said = -1;
    if (int(on) != said) {
      said = int(on);
      REXLOG_INFO("[native_x_renderer] sky: snow A/B: {}", on ? "the snow" : "none");
    }
    if (!on) k.snow[2] = 0.0f;
    k.snow_b[3] = on ? 2.0f : 1.0f;
  }
  snow_share_now_ = k.snow[2] > 0.5f ? share : 0.0f;
  SetLightningSnowShare(snow_share_now_);  // D457
  (void)due;
  static auto said = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  if (now - said > std::chrono::seconds(10)) {
    said = now;
    REXLOG_INFO("[native_x_renderer] sky: the snow (D302): {}; the temperature {:.1f} C, the snow's share of what falls "
                "{:.2f}; falling here {:.3f}; lying here {:.3f} (set {:.2f}); it grows {:.5f}/s at the heaviest, melts "
                "{:.5f}/s (sunshine {:.2f}); the wind's setting {:.2f}; the grass's white (D428) {:.2f}",
                snow_ever_ ? "on" : "none yet", t, share, rain_here_ * share, snow_here_, cover_set, snow_grow_rate_,
                snow_melt_rate_, sunshine, std::clamp(in.wind, 0.0f, 1.0f), snow_grass_);
  }
}

// D304: the rain's and the snow's blocker map (the user, 4 Dec 2026, round 2 of the upgrade list: "The top-down rain and
// snow blocker map"; D298 left it out as too dear, D302's snow showed why it is wanted: cover was the game's sun shadow
// map, so a hut's sun shadow had no snow, the bare patch moved with the sun, at a low sun the cover lay far to the
// roof's side, and rain fell through roofs the sun's shadow missed). A depth map of what stands over each place round
// the eye, seen from above along the way the rain or the snow falls (straight down and the wind's lean: x = x + l.x
// (y - from), z likewise), orthographic, the main view's world draws of a frame drawn again into it every few frames
// (DrawPath::DrawBlockers: those that write depth, not the weapon's, the sea's or the terrain's patches; a vehicle lags
// by those frames). After the rain occlusion map of Tatarchuk 2006 ("Artist-directable real-time rain rendering in city
// environments") and the technique briefs' "rain occlusion map": its middle snapped to whole texels so its edges do not
// crawl, its lean in steps of 0.05, readers using the map with the place it was drawn with (two by turns).
// NXR_SKY_DEFINES=OLD_PRECIP_COVER: none made, the cover as before. Measuring aids: NXR_BLOCKER_EVERY=<frames> (8),
// NXR_BLOCKER_SIZE=<texels> (1024), NXR_BLOCKER_SPAN=<m> (512), NXR_BLOCKER_ALWAYS=1 (made in dry weather too),
// NXR_BLOCKER_AB=<s> (read and not by turns, a mark 272 to 288 px in at the top: green the map's, red the shadow map's),
// NXR_BLOCKER_FLIP=1 (the map's rows the other way: a check of the orientation).
namespace {
uint32_t BlockerEnv(const char* name, uint32_t fallback, uint32_t lo, uint32_t hi) {
  const char* v = std::getenv(name);
  const long n = v && *v ? std::strtol(v, nullptr, 10) : long(fallback);
  return uint32_t(std::clamp(n, long(lo), long(hi)));
}
}  // namespace
bool Sky::BlockerDue(uint64_t frame) const {
  static const bool old = SkyDefined("OLD_PRECIP_COVER");
  static const uint64_t every = BlockerEnv("NXR_BLOCKER_EVERY", 8, 1, 120);
  static const bool always = [] {
    const char* v = std::getenv("NXR_BLOCKER_ALWAYS");
    return v && *v == '1';
  }();
  if (old || blocker_failed_ || failed_ || !device_) return false;
  // D306: every frame, a slice of the draws each (the redraw every 8th frame was a spike of about a millisecond at the
  // airfield, every 8th frame, at the game's high frame rates: run d298_a_pace, frame times folded at 8).
  return (blocker_wanted_ || always) && (BlockerSlices() > 1 || frame % every == 0);
}

// D306: how many frames a map's draws are spread over: NXR_BLOCKER_EVERY's (8); 1 with NXR_BLOCKER_SPREAD=0 (D304's way:
// all on one frame in that many).
// NXR_BLOCKER_SPREAD_AB=<s> (a measuring aid): spread and not by turns of that many seconds (logged as they change).
uint32_t Sky::BlockerSlices() const {
  static const uint32_t slices = [] {
    const char* v = std::getenv("NXR_BLOCKER_SPREAD");
    return v && *v == '0' ? 1u : std::min(BlockerEnv("NXR_BLOCKER_EVERY", 8, 1, 120), 16u);
  }();
  static const double ab = [] {
    const char* v = std::getenv("NXR_BLOCKER_SPREAD_AB");
    const double s = v ? std::atof(v) : 0.0;
    return std::isfinite(s) && s > 0.0 ? s : 0.0;
  }();
  if (ab > 0.0) {
    static const auto start = std::chrono::steady_clock::now();
    const bool on = int64_t(std::floor(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / ab)) % 2 == 0;
    static int said = -1;
    if (int(on) != said) {
      said = int(on);
      REXLOG_INFO("[native_x_renderer] sky: blocker map spread A/B: {}", on ? "spread" : "all on one frame");
    }
    if (!on) return 1u;
  }
  return slices;
}

bool Sky::BlockerTarget(const Inputs& in, ITextureView** color, ITextureView** depth, double to_map[16], uint32_t* size,
                        bool* fresh) {
  if (!device_ || blocker_failed_ || !color || !depth || !to_map || !size || !fresh) return false;
  static const uint32_t n = BlockerEnv("NXR_BLOCKER_SIZE", 1024, 128, 4096) / 8 * 8;
  static const double span = double(BlockerEnv("NXR_BLOCKER_SPAN", 512, 64, 4096));
  static const bool flip = [] {
    const char* v = std::getenv("NXR_BLOCKER_FLIP");
    return v && *v == '1';
  }();
  for (int i = 0; i < 2 && !blocker_failed_; ++i) {
    if (blocker_depth_[i]) continue;
    TextureDesc t;
    t.Name = "NativeXRenderer the rain's blocker map";
    t.Type = RESOURCE_DIM_TEX_2D;
    t.Width = t.Height = n;
    t.Format = TEX_FORMAT_D32_FLOAT;
    t.BindFlags = BIND_SHADER_RESOURCE | BIND_DEPTH_STENCIL;
    device_->CreateTexture(t, nullptr, &blocker_depth_[i]);
    if (!blocker_depth_[i]) blocker_failed_ = true;
  }
  if (!blocker_color_ && !blocker_failed_) {
    TextureDesc t;
    t.Name = "NativeXRenderer the rain's blocker map (colour, not read)";
    t.Type = RESOURCE_DIM_TEX_2D;
    t.Width = t.Height = n;
    t.Format = TEX_FORMAT_R8_UNORM;
    t.BindFlags = BIND_RENDER_TARGET;
    device_->CreateTexture(t, nullptr, &blocker_color_);
    if (!blocker_color_) blocker_failed_ = true;
  }
  if (blocker_failed_) {
    REXLOG_ERROR("[native_x_renderer] sky: the blocker map (D304) could not be made ({}x{})", n, n);
    return false;
  }
  const float ex = in.eye[0], ey = in.eye[1], ez = in.eye[2];
  if (!std::isfinite(ex) || !std::isfinite(ey) || !std::isfinite(ez)) return false;
  const int next = blocker_made_ ? 1 - blocker_now_ : blocker_now_;
  // D306: a map's later slices go into the same map at the same place (begun again if the slices stopped coming for a
  // moment: the eye may be far off by then).
  const auto now = std::chrono::steady_clock::now();
  if (blocker_slice_ > 0 && now - blocker_slice_at_ > std::chrono::milliseconds(250)) blocker_slice_ = 0, blocker_cycle_drawn_ = blocker_cycle_missing_ = 0;
  blocker_slice_at_ = now;
  {  // D668: this slice's view, for CarryBlockers: u w = (x - ndc.z w) / ndc.x of the clip's x and w, v likewise
    float (*v)[4] = blocker_views_[std::min<uint32_t>(blocker_slice_, 15u)];
    double row[3][4];
    for (int r = 0; r < 3; ++r) {
      row[r][3] = 0.0;
      for (int c = 0; c < 3; ++c) row[r][c] = in.forward[r][c], row[r][3] -= double(in.forward[r][c]) * in.eye[c];
    }
    for (int c = 0; c < 4; ++c) {
      v[0][c] = float((row[0][c] - in.to_ndc[2] * row[2][c]) / (in.to_ndc[0] != 0.0f ? in.to_ndc[0] : 1.0f));
      v[1][c] = float((row[1][c] - in.to_ndc[3] * row[2][c]) / (in.to_ndc[1] != 0.0f ? in.to_ndc[1] : 1.0f));
      v[2][c] = float(row[2][c]);
    }
  }
  *fresh = blocker_slice_ == 0;
  if (!*fresh) {
    std::copy(blocker_to_map_, blocker_to_map_ + 16, to_map);
    *color = blocker_color_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    *depth = blocker_depth_[next]->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
    *size = n;
    return *color && *depth;
  }
  BlockerPlace& p = blocker_place_[next];
  // The lean in steps of 0.05 (a gust does not move every texel), at most 4 (the snow's in a gale, 76 degrees).
  // D427: and kept as the last map's until the wind's is a whole step off it (a lean about half way between two steps
  // went back and forth between them with the gusts, every thing's cover moving with it: the snow's patches came and
  // went, TekRantGaming's playtest of 10 Dec 2026).
  const BlockerPlace& last = blocker_place_[blocker_now_];
  for (int a = 0; a < 2; ++a) {
    const float l = std::isfinite(blocker_lean_[a]) ? std::clamp(blocker_lean_[a], -4.0f, 4.0f) : 0.0f;
    // D668: straight down while snow lies: what lies was gathered over many gusts, and a roof's bare patch moved with
    // each step of the lean; and a map seen straight down can be carried into the next one texel for texel.
    if (in.snow_in_world && snow_grass_ > 0.001f) p.lean[a] = 0.0f;
    else p.lean[a] = blocker_made_ && std::abs(l - last.lean[a]) < 0.075f ? last.lean[a] : std::round(l / 0.05f) * 0.05f;
  }
  // Its heights: from 48 m under the eye to 80 m over it (in steps of 8 m): a plane far overhead is not a roof, and from
  // high up the ground is past it (the shadow map's cover there, as before).
  p.from = std::floor(ey / 8.0f + 0.5f) * 8.0f;
  p.bottom = p.from - 48.0f, p.range = 128.0f;
  p.size = float(n);
  p.texel = float(span / double(n));
  const double tx = double(p.texel);
  const double u = double(ex) + double(p.lean[0]) * (double(ey) - p.from);
  const double v = double(ez) + double(p.lean[1]) * (double(ey) - p.from);
  const double mu = std::floor(u / tx + 0.5) * tx, mv = std::floor(v / tx + 0.5) * tx;
  p.middle[0] = float(mu), p.middle[1] = float(mv);
  // Rows (clip = T (x, y, z, 1)): x = s (x + l.x (y - from) - middle), y = -s (z + l.z (y - from) - middle) (the map's row
  // then grows with z: Diligent's NDC has +y at the top), z = (y - bottom) / range, w = 1.
  const double s = 2.0 / span, lx = p.lean[0], lz = p.lean[1], from = p.from;
  const double ys = flip ? -1.0 : 1.0;
  const double rows[16] = {s,   s * lx,           0.0,      -s * (lx * from + mu),
                           0.0, -ys * s * lz,     -ys * s,  ys * s * (lz * from + mv),
                           0.0, 1.0 / p.range,    0.0,      -double(p.bottom) / p.range,
                           0.0, 0.0,              0.0,      1.0};
  std::copy(rows, rows + 16, to_map);
  std::copy(rows, rows + 16, blocker_to_map_);
  *color = blocker_color_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  *depth = blocker_depth_[next]->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL);
  *size = n;
  return *color && *depth;
}

// D502, D503: the original's Ambient Fog Color, the dark MPC value its snowflakes (x Snow Ambient 3.51) and its wind fog
// (x 1.3) are lit by (weather-spec-package.md, UPDATE 2026-12-13; captures 364390 at midday, 63333 at night): midday
// 0.084 0.032 0.021, night 0.0030 0.0039 0.0070. Between the two (unmeasured) by the sky's night share, geometrically.
// Times the exposure (the scene's units). The fog pass's AmbientFogColor (fog_ps.glsl) is the same.
static void AmbientFogColor(float night, float exposure, float out[3]) {
  static constexpr float kDay[3] = {0.084f, 0.032f, 0.021f}, kNight[3] = {0.0030f, 0.0039f, 0.0070f};
  const float n = std::clamp(night, 0.0f, 1.0f);
  for (int c = 0; c < 3; ++c) out[c] = std::exp(std::log(kDay[c]) * (1.0f - n) + std::log(kNight[c]) * n) * exposure;
}

// D548 (the owner: "the reddish color is from the dust measurement, not the blizzard"): the colour of what the wind
// carries, for the wind fog (D503) and the flakes' Ambient Fog Color (D502). The reddish midday value above is the
// dust's; the reference data has no daytime value of the snow's own (only the night blizzard's, which is the fog the
// sky lights). So the snow's is the fog the scene shows (k.fog, as AtmosphereKit's wind fog takes it: "the added
// colour is the fog the scene shows"), the dust's the measured one, mixed by the dust's share of what is carried.
// `snow_scale` turns the scene's fog into the measured value's terms (1 for the wind fog, 1 / 3.51 for the flakes,
// whose shader multiplies it by Snow Ambient 3.51).
static void FogTintFor(const SkyConstantBlock& k, float dust_share, float exposure, float snow_scale, float out[3]) {
  float dust[3];
  AmbientFogColor(k.sun_color[3], exposure, dust);
  const float d = std::clamp(dust_share, 0.0f, 1.0f);
  for (int c = 0; c < 3; ++c) out[c] = k.fog[c] * exposure * snow_scale * (1.0f - d) + dust[c] * d;
}

bool Sky::ParticleWorld(ParticleWorldNow& out) const {
  if (last_fog_.size() != sizeof(SkyConstantBlock)) return false;
  SkyConstantBlock k;
  std::memcpy(&k, last_fog_.data(), sizeof(k));
  std::memcpy(out.block[0], k.block_a, 16), std::memcpy(out.block[1], k.block_b, 16), std::memcpy(out.block[2], k.block_c, 16);
  out.blocker = nullptr;
  if (blocker_made_ && blocker_depth_[blocker_now_] && std::fmod(k.block_a[3], 2.0f) > 0.5f)
    out.blocker = blocker_depth_[blocker_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  const float falling = std::clamp(k.fog_b[3], 0.0f, 1.0f);
  const float share = k.snow[2] > 0.5f ? std::clamp(snow_share_now_, 0.0f, 1.0f) : 0.0f;
  out.rain = falling * (1.0f - share), out.snow = falling * share;
  out.wet = std::clamp(wet_here_, 0.0f, 1.0f);
  out.wind_way[0] = k.wind_b[0], out.wind_way[1] = k.wind_b[1], out.wind_speed = std::max(k.wind_b[2], 0.0f);
  const float x = k.view[2];
  for (int c = 0; c < 3; ++c) {
    out.ambient[c] = (k.fog[c] + 2.0f * k.moon_light[c]) * x;
    out.sun[c] = k.sun_color[c] * k.sun_dir[3] * (1.0f - k.sun_color[3]) * std::clamp(k.world_light[0], 0.0f, 1.0f) * x;
  }
  std::memcpy(out.fog, k.fog, 12);
  out.fog[3] = 0.0f;
  FogTintFor(k, dust_share_now_, x, 1.0f / 3.51f, out.snow_fog);  // D502, D548
  out.puddle_noise = puddles_.Noise();
  out.puddles = (int(k.bolt[3] + 0.5f) & 1024) != 0 && out.puddle_noise;
  return true;
}

void Sky::BlockerHold() {
  const auto now = std::chrono::steady_clock::now();
  if (blocker_made_ && now - blocker_at_ < std::chrono::seconds(2)) blocker_at_ = now;
}

// D668: the tops the last blocker map had that this one has not, kept where the view did not show their place in every
// one of its slices. The game draws only what is in view, and the map was made of that alone: turning away from the
// carrier's deck and back, its snow (which lies only where the map has a top) was gone until a new map was in. What
// the view did show all along and is not there is gone (a roof destroyed) and is not kept. Only between two maps seen
// straight down, a whole number of texels apart, so nothing blurs however long it is carried.
namespace {
constexpr const char* kCarryPS = R"(#version 450
layout(set = 0, binding = 0) uniform CarryConstants {
  vec4 shift;        // x, y the new map's middle less the last one's (texels), z its size, w how many views
  vec4 place;        // the new map's middle (x, z), a texel (m)
  vec4 heights;      // its lowest height and range, the last one's
  vec4 views[48];
};
layout(set = 0, binding = 1) uniform sampler2D lastTex;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy), from = at + ivec2(round(shift.xy));
  int n = int(shift.z);
  if (any(lessThan(from, ivec2(0))) || any(greaterThanEqual(from, ivec2(n)))) discard;
  float z = texelFetch(lastTex, from, 0).r;
  if (z <= 0.0) discard;
  vec4 p = vec4(place.x + (gl_FragCoord.x - 0.5 * shift.z) * place.z, heights.z + z * heights.w,
                place.y + (gl_FragCoord.y - 0.5 * shift.z) * place.z, 1.0);
  bool shown = true;
  for (int i = 0; i < int(shift.w) && shown; ++i) {
    float w = dot(views[i * 3 + 2], p);
    vec2 uv = vec2(dot(views[i * 3], p), dot(views[i * 3 + 1], p)) / max(w, 1e-3);
    shown = w > 0.5 && all(greaterThan(uv, vec2(0.01))) && all(lessThan(uv, vec2(0.99)));
  }
  if (shown) discard;
  float d = (p.y - heights.x) / heights.y;
  if (d <= 0.0 || d >= 1.0) discard;
  gl_FragDepth = d;
}
)";
}  // namespace
void Sky::CarryBlockers(IDeviceContext* context, int from, int to) {
  const BlockerPlace &a = blocker_place_[from], &b = blocker_place_[to];
  if (a.lean[0] != 0.0f || a.lean[1] != 0.0f || b.lean[0] != 0.0f || b.lean[1] != 0.0f || a.texel != b.texel || a.size != b.size)
    return;
  struct {
    float shift[4], place[4], heights[4], views[48][4];
  } c{};
  if (!blocker_carry_tried_) {
    blocker_carry_tried_ = true;
    RefCntAutoPtr<IShader> ps = MakeShader(device_, SHADER_TYPE_PIXEL, kCarryPS, "NativeXRenderer sky blocker map carried PS");
    BufferDesc d;
    d.Name = "NativeXRenderer sky blocker map carried constants";
    d.Size = sizeof(c);
    d.Usage = USAGE_DYNAMIC;
    d.BindFlags = BIND_UNIFORM_BUFFER;
    d.CPUAccessFlags = CPU_ACCESS_WRITE;
    device_->CreateBuffer(d, nullptr, &blocker_carry_constants_);
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky blocker map carried";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 0;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_D32_FLOAT;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
    info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = True;
    info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNC_GREATER;
    info.pVS = vs_;
    info.pPS = ps;
    SamplerDesc point;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "lastTex", point}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    if (ps && blocker_carry_constants_) device_->CreateGraphicsPipelineState(info, &blocker_carry_pso_);
    if (blocker_carry_pso_) blocker_carry_pso_->CreateShaderResourceBinding(&blocker_carry_srb_, true);
    if (blocker_carry_srb_)
      REXLOG_INFO("[native_x_renderer] sky: the blocker map keeps what is out of view (D668)");
    else
      REXLOG_ERROR("[native_x_renderer] sky: the blocker map's carrying over (D668) could not be made");
  }
  if (!blocker_carry_srb_) return;
  c.shift[0] = std::round((b.middle[0] - a.middle[0]) / b.texel), c.shift[1] = std::round((b.middle[1] - a.middle[1]) / b.texel);
  c.shift[2] = b.size, c.shift[3] = float(std::min(BlockerSlices(), 16u));
  c.place[0] = b.middle[0], c.place[1] = b.middle[1], c.place[2] = b.texel;
  c.heights[0] = b.bottom, c.heights[1] = b.range, c.heights[2] = a.bottom, c.heights[3] = a.range;
  std::memcpy(c.views, blocker_views_, sizeof(blocker_views_));
  void* data = nullptr;
  context->MapBuffer(blocker_carry_constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  if (!data) return;
  std::memcpy(data, &c, sizeof(c));
  context->UnmapBuffer(blocker_carry_constants_, MAP_WRITE);
  if (auto* v = blocker_carry_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "CarryConstants")) v->Set(blocker_carry_constants_);
  if (auto* v = blocker_carry_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "lastTex"))
    v->Set(blocker_depth_[from]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  context->SetRenderTargets(0, nullptr, blocker_depth_[to]->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL),
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = viewport.Height = b.size;
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  const Rect scissor{0, 0, int(b.size), int(b.size)};
  context->SetScissorRects(1, &scissor, 0, 0);
  context->SetPipelineState(blocker_carry_pso_);
  context->CommitShaderResources(blocker_carry_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->Draw(DrawAttribs{3, DRAW_FLAG_NONE});
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void Sky::BlockerDrawn(uint32_t drawn, uint32_t missing, IDeviceContext* context, const Inputs* in) {
  // D306: read once all its slices are in (BlockerSlices).
  blocker_cycle_drawn_ += drawn;
  blocker_cycle_missing_ += missing;
  if (++blocker_slice_ < BlockerSlices()) return;
  blocker_slice_ = 0;
  const uint32_t all = blocker_cycle_drawn_;
  blocker_cycle_drawn_ = 0;
  blocker_drawn_ = all;
  const uint32_t lacking = std::exchange(blocker_cycle_missing_, 0u);
  if (!all) return;  // (the last one stays: nothing was ready to draw)
  // D643: a map some models are missing from, their pipelines still being made (the first flash of a session lights
  // everything with shaders not drawn into it before), is not read: the last one stays until a whole one is made, a
  // second at most (a pipeline that cannot be made does not stop the map).
  if (lacking && blocker_made_) {
    const auto held_now = std::chrono::steady_clock::now();
    if (!blocker_held_from_.time_since_epoch().count()) blocker_held_from_ = held_now;
    if (held_now - blocker_held_from_ < std::chrono::seconds(1)) return;
  } else {
    blocker_held_from_ = {};
  }
  // (D668: not from a map of some time ago: another level's, or another place's.)
  if (blocker_made_ && context && in && in->snow_in_world && std::chrono::steady_clock::now() - blocker_at_ < std::chrono::seconds(2))
    CarryBlockers(context, blocker_now_, 1 - blocker_now_);
  blocker_now_ = blocker_made_ ? 1 - blocker_now_ : blocker_now_;
  blocker_made_ = true;
  blocker_at_ = std::chrono::steady_clock::now();
}

void Sky::BlockerConstants(const Inputs& in, SkyConstantBlock& k) {
  static const bool old = SkyDefined("OLD_PRECIP_COVER");
  static const double ab = [] {
    const char* v = std::getenv("NXR_BLOCKER_AB");
    const double s = v ? std::atof(v) : 0.0;
    return std::isfinite(s) && s > 0.0 ? s : 0.0;
  }();
  std::fill(k.block_a, k.block_a + 4, 0.0f);
  std::fill(k.block_b, k.block_b + 4, 0.0f);
  std::fill(k.block_c, k.block_c + 4, 0.0f);
  const auto now = std::chrono::steady_clock::now();
  // Wanted while the fog pass reads cover: it rains or snows (here or anywhere the rain map says it may), the ground is
  // wet or snowy (as set, or within 45 minutes of the last rain or snow: the wetness dries in 7 to 30), or the cover's
  // debug view is on.
  const bool falling = k.fog_b[3] > 0.001f || k.rain_map_d[3] > 0.5f;
  if (falling) blocker_wet_at_ = now;
  const bool recently = blocker_wet_at_.time_since_epoch().count() && now - blocker_wet_at_ < std::chrono::minutes(45);
  blocker_wanted_ = !old && (falling || recently || wet_here_ > 0.002f || snow_ever_ || k.rain_map_b[2] > 0.0f ||
                             k.snow[1] > 0.0f || in.debug == 6);
  // The lean the map is seen along: the rain's (the streaks': the match's wind's way times rain.x) and the snow's (the
  // flakes': the wind's speed over 6 m/s, at most 4), by the snow's share of what falls.
  {
    const float rl[2] = {k.wind_b[0] * k.rain[0], k.wind_b[1] * k.rain[0]};
    float sl[2] = {k.wind_b[0] * std::max(k.wind_b[2], 0.0f) / 6.0f, k.wind_b[1] * std::max(k.wind_b[2], 0.0f) / 6.0f};
    const float sll = std::sqrt(sl[0] * sl[0] + sl[1] * sl[1]);
    if (sll > 4.0f) sl[0] *= 4.0f / sll, sl[1] *= 4.0f / sll;
    if (REXCVAR_GET(native_x_renderer_snow_lean_measured)) {
      // D497: the flakes' own lean (D492 as amended: 6.5 m/s sideways at full wind, by (W/10)^1.5, over 3.6 m/s down
      // in a blizzard): at most 1.8 m a metre, not 4. The longer lean drew a tank's lee in a blizzard as a long bare
      // patch with the hull's stepped outline (runs ro46 to ro50).
      const float share = std::pow(std::clamp(std::max(k.wind_b[2], 0.0f) / 16.5f, 0.0f, 1.0f), 1.5f);
      sl[0] = k.wind_b[0] * 1.8f * share, sl[1] = k.wind_b[1] * 1.8f * share;
    }
    const float share = std::clamp(snow_share_now_, 0.0f, 1.0f);
    for (int a = 0; a < 2; ++a) {
      const float l = rl[a] + (sl[a] - rl[a]) * share;
      if (std::isfinite(l)) blocker_lean_[a] = l;
    }
  }
  k.block_c[3] = (in.snow_in_world ? 1.0f : 0.0f) + (in.grass_speckle ? 2.0f : 0.0f);  // D668, D669
  const bool fresh = blocker_made_ && now - blocker_at_ < std::chrono::seconds(2);
  bool on = true;
  if (ab > 0.0) {
    static const auto start = now;
    on = int64_t(std::floor(std::chrono::duration<double>(now - start).count() / ab)) % 2 == 0;
    static int said = -1;
    if (int(on) != said) {
      said = int(on);
      REXLOG_INFO("[native_x_renderer] sky: blocker map A/B: {}", on ? "the map" : "the shadow map");
    }
  }
  if (!old && fresh) {
    const BlockerPlace& p = blocker_place_[blocker_now_];
    k.block_a[0] = p.lean[0], k.block_a[1] = p.lean[1], k.block_a[2] = p.from, k.block_a[3] = on ? 1.0f : 0.0f;
    k.block_b[0] = p.middle[0], k.block_b[1] = p.middle[1], k.block_b[2] = p.texel, k.block_b[3] = p.size;
    k.block_c[0] = p.bottom, k.block_c[1] = p.range;
    if (ab > 0.0) k.block_a[3] += 2.0f;
  }
  static auto said = std::chrono::steady_clock::time_point{};
  if (now - said > std::chrono::seconds(10)) {
    said = now;
    const BlockerPlace& p = blocker_place_[blocker_now_];
    REXLOG_INFO("[native_x_renderer] sky: the blocker map (D304): {}; wanted {}, {} draws in the last, {:.2f} s old; "
                "middle {:.1f} {:.1f}, {:.3f} m a texel, {:.0f} texels, heights {:.0f} to {:.0f}, lean {:.2f} {:.2f} "
                "(now {:.2f} {:.2f}, the snow's share {:.2f}); the eye {:.0f} {:.0f} {:.0f}",
                old ? "off (OLD_PRECIP_COVER)" : fresh ? (on ? "read" : "not read (A/B)") : "none", blocker_wanted_,
                blocker_drawn_, blocker_made_ ? std::chrono::duration<double>(now - blocker_at_).count() : -1.0,
                p.middle[0], p.middle[1], p.texel, p.size, p.bottom, p.bottom + p.range, p.lean[0], p.lean[1],
                blocker_lean_[0], blocker_lean_[1], snow_share_now_, in.eye[0], in.eye[1], in.eye[2]);
  }
}

// D305: the precipitation's fall (the user, 4 Dec 2026, from their own play: "Rain and Snow play in both directions, and
// should only flow downward, never upward"). kFogPS drew a streak's or a flake's place along its column as the rain's
// clock (up to an hour) times its speed over the spacing AS THEY WERE IN THAT FRAME. The snow's speed and spacing follow
// the wind at the eye (D299: its gusts change it every moment), the streaks' spacing a downpour (closer from 75% of the
// rain here, which the rain map changes as cells and storms pass): each change counted the clock's whole hour again at
// the new figure, so the flakes and the streaks rushed up or down the columns by many metres a second, both ways in
// turn, the more so the longer the session. And the cylinders were turned with the lean, the wind at the eye with its
// gusts: each gust swung the whole field round the eye, the drops far up the lean (looking up into the rain) up and
// down with it. Now (kFogPS's fall_new) the drops stand in columns of a sheared frame (the lean moves them sideways
// only), a fixed height apart, falling at a fixed speed down the frame on this clock, which only counts on (a step a pass
// of at most 0.025 s: a drop moves at most a third of the closest spacing a pass, so a low frame rate slows the fall
// instead of showing a drop most of the way to the next, going back); their heights counted from the world's level
// (the eye's height followed: up at once, down no faster than half the slowest fall, so a drop never rises in the
// world nor on the screen while the eye drops fast, in a plane's dive); the wind at the eye that leans them followed
// over a moment (NXR_PRECIP_LEAN_TAU, 1 s). NXR_SKY_DEFINES=OLD_PRECIP_FALL: as before. NXR_PRECIP_FALL_AB=<s>: by turns
// (a mark 304 to 320 px in at the top: cyan the new fall, orange as before).
void Sky::PrecipClocks(const Inputs& in, SkyConstantBlock& k) {
  static const bool old = SkyDefined("OLD_PRECIP_FALL");
  static const double ab = [] {
    const char* v = std::getenv("NXR_PRECIP_FALL_AB");
    const double s = v ? std::atof(v) : 0.0;
    return std::isfinite(s) && s > 0.0 ? s : 0.0;
  }();
  static const double tau = [] {
    const char* v = std::getenv("NXR_PRECIP_LEAN_TAU");
    const double s = v && *v ? std::atof(v) : 1.0;
    return std::isfinite(s) && s >= 0.0 ? s : 1.0;
  }();
  constexpr double kMaxStep = 0.025;              // (s of the clock a pass at the most)
  constexpr double kRainSlowest = 8.0, kSnowSlowest = 1.4 * 0.8;  // (m/s down: kFogPS's slowest column of each)
  const double dt = std::isfinite(precip_step_) ? std::clamp(precip_step_, 0.0, 1.0 / 30.0) : 0.0;
  const double step = std::min(dt, kMaxStep);
  precip_clock_ = std::fmod(precip_clock_ + step, 3600.0);
  if (!(precip_clock_ >= 0.0)) precip_clock_ = 0.0;
  // The wind at the eye (WindLocal's, worked out in PrepareWindMap; the match's way where it is not), followed.
  float wx = k.wind_b[0], wz = k.wind_b[1];
  if (k.wind_b[3] > 0.0f && wind_here_now_) wx = wind_here_[0], wz = wind_here_[1];
  const float kept_x = precip_wind_[0], kept_z = precip_wind_[1];
  if (!precip_wind_set_ || !std::isfinite(precip_wind_[0]) || !std::isfinite(precip_wind_[1])) {
    precip_wind_[0] = wx, precip_wind_[1] = wz, precip_wind_set_ = true;
  } else {
    const float a = tau > 0.0 ? float(1.0 - std::exp(-dt / tau)) : 1.0f;
    precip_wind_[0] += (wx - precip_wind_[0]) * a, precip_wind_[1] += (wz - precip_wind_[1]) * a;
  }
  // The heights the drops are counted from: the eye's, followed up at once and down at half the slowest fall at most.
  const double eye_y = std::isfinite(in.eye[1]) ? double(in.eye[1]) : 0.0;
  const double rain_was = precip_level_[0], snow_was = precip_level_[1];
  if (!precip_level_set_ || std::abs(precip_level_[0]) > 1e4 || std::abs(precip_level_[1]) > 1e4) {
    precip_level_[0] = precip_level_[1] = eye_y, precip_level_set_ = true;
  } else {
    const double rise = eye_y - precip_eye_y_;
    precip_level_[0] += std::max(rise, -0.5 * kRainSlowest * dt);
    precip_level_[1] += std::max(rise, -0.5 * kSnowSlowest * dt);
  }
  const double eye_was = precip_eye_y_;
  precip_eye_y_ = eye_y;
  bool on = !old;
  if (on && ab > 0.0) {
    static const auto start = std::chrono::steady_clock::now();
    on = int64_t(std::floor(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / ab)) % 2 == 0;
    static int said = -1;
    if (int(on) != said) {
      said = int(on);
      REXLOG_INFO("[native_x_renderer] sky: precipitation's fall A/B: {}", on ? "new" : "as before");
    }
  }
  k.precip_a[0] = float(precip_clock_), k.precip_a[1] = float(precip_level_[0]);
  k.precip_a[2] = precip_wind_[0], k.precip_a[3] = precip_wind_[1];
  k.precip_b[0] = float(precip_level_[1]), k.precip_b[1] = k.precip_b[2] = k.precip_b[3] = 0.0f;
  k.precip_c[0] = k.precip_c[1] = 0.0f;
  k.precip_c[2] = (on ? 1.0f : 0.0f) + (ab > 0.0 && !old ? 2.0f : 0.0f);
  k.precip_c[3] = 0.0f;
  // NXR_RAIN_TRACE=1 (tests): each second, how the streaks and the flakes moved up and down in each pass: as before (the
  // rain's clock times the speed over the spacing now, from the downpour here and the wind at the eye as it is; the
  // turned cylinders' swing with the lean) and the new fall (in the world and against the eye), the eye's own speed.
  static const bool trace = [] {
    const char* v = std::getenv("NXR_RAIN_TRACE");
    return v && *v == '1';
  }();
  if (!trace) return;
  struct Side {
    int up = 0;
    double least = 1e9, most = -1e9;  // m/s down (above 0: down)
    void Note(double v) { least = std::min(least, v), most = std::max(most, v), up += v < 0.0; }
  };
  static Side rain_old, snow_old, swing_rain[2], swing_snow, rain_world, rain_eye, snow_world, snow_eye;
  static double adv_rain = 0.0, adv_snow = 0.0, eye_lo = 1e9, eye_hi = -1e9, heavy_lo = 1e9, heavy_hi = -1e9;
  static double rain_lo = 1e9, rain_hi = -1e9, aside = 0.0;
  static int passes = 0, told = 0, old_up_run = 0;
  static double last_tsec = -1.0, last_rain_old = 0.0, last_snow_old[2] = {};
  static float last_raw[2] = {};
  static auto last_at = std::chrono::steady_clock::now(), said = last_at;
  const auto now = std::chrono::steady_clock::now();
  const double wall = std::chrono::duration<double>(now - last_at).count();
  const double tsec = k.rain[2];
  const float share = k.snow[2] > 0.5f ? std::clamp(k.snow[0], 0.0f, 1.0f) : 0.0f;
  const float rain_now = std::max(std::isfinite(k.fog_b[3]) ? k.fog_b[3] : 0.0f, 0.0f) * (1.0f - share);
  const double heavy = Smooth(0.75f, 1.0f, rain_now);
  // As before: the clock times the speed over the spacing now (the slowest streak's column, 8 m/s, 1.2 m before the
  // downpour; the snow's slowest and fastest column on its nearest cylinder, from the wind at the eye unfollowed).
  auto snow_speed = [&](float x, float z) {
    double lx = double(x) * std::max(k.wind_b[2], 0.0f) / 6.0, lz = double(z) * std::max(k.wind_b[2], 0.0f) / 6.0;
    const double ll = std::sqrt(lx * lx + lz * lz);
    if (ll > 4.0) lx *= 4.0 / ll, lz *= 4.0 / ll;
    return 1.4 * std::sqrt(1.0 + lx * lx + lz * lz);
  };
  const double raw_speed = snow_speed(wx, wz), cv0 = std::max(0.2, raw_speed / 60.0 * 3.2);
  const double rain_old_rows = tsec * kRainSlowest / (1.2 * (1.0 - 0.35 * heavy));
  const double snow_old_rows[2] = {tsec * raw_speed * 0.8 / cv0, tsec * raw_speed * 1.2 / cv0};
  // The turned cylinders' axis (unit) for a lean.
  auto axis = [&](float x, float z, double lean_scale, double cap, double out[3]) {
    double lx = x * lean_scale, lz = z * lean_scale;
    const double ll = std::sqrt(lx * lx + lz * lz);
    if (ll > cap) lx *= cap / ll, lz *= cap / ll;
    const double n = std::sqrt(lx * lx + 1.0 + lz * lz);
    out[0] = -lx / n, out[1] = 1.0 / n, out[2] = -lz / n;
  };
  if (passes > 0 && wall > 1e-4 && tsec >= last_tsec && dt > 0.0) {
    rain_old.Note((rain_old_rows - last_rain_old) * 1.2 * (1.0 - 0.35 * heavy) / wall);
    snow_old.Note(std::min(snow_old_rows[0] - last_snow_old[0], snow_old_rows[1] - last_snow_old[1]) * cv0 / wall);
    // The swing, as before: a drop on the turned cylinder goes up or down as fast as the axis turns times its distance
    // across the lean; on its side (rain 31.5 m out) and five times as far up its way (looking up into the rain), less
    // its own fall down; the snow's at 26.3 m.
    double a0[3], a1[3], s0[3], s1[3];
    axis(last_raw[0], last_raw[1], k.rain[0], 2.6, a0), axis(wx, wz, k.rain[0], 2.6, a1);
    axis(last_raw[0], last_raw[1], std::max(k.wind_b[2], 0.0f) / 6.0, 4.0, s0), axis(wx, wz, std::max(k.wind_b[2], 0.0f) / 6.0, 4.0, s1);
    auto turn = [](const double* p, const double* q) {
      return std::sqrt((q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]));
    };
    const double tr = turn(a0, a1), ts = turn(s0, s1);
    swing_rain[0].Note(kRainSlowest * a1[1] - 31.5 * tr / wall);
    swing_rain[1].Note(kRainSlowest * a1[1] - 31.5 * std::sqrt(1.0 + 25.0 * (1.0 - a1[1] * a1[1])) * tr / wall);
    swing_snow.Note(1.4 - 26.3 * ts / wall);
    // The new fall: the slowest streak and flake in the world (the eye's rise less the level's, less its fall) and
    // against the eye (less the level's rise, less its fall).
    const double rise = (eye_y - eye_was) / wall;
    const double lr = (precip_level_[0] - rain_was) / wall, ls = (precip_level_[1] - snow_was) / wall;
    const double fr = kRainSlowest * step / wall, fs = kSnowSlowest * step / wall;
    rain_world.Note(fr - (rise - lr)), rain_eye.Note(fr + lr);
    snow_world.Note(fs - (rise - ls)), snow_eye.Note(fs + ls);
    // (Sideways: how fast a drop 100 m up its way moves across with the followed lean's change.)
    const double dlx = (precip_wind_[0] - kept_x) * k.rain[0], dlz = (precip_wind_[1] - kept_z) * k.rain[0];
    aside = std::max(aside, 100.0 * std::sqrt(dlx * dlx + dlz * dlz) / wall);
    adv_rain = std::max(adv_rain, step * 11.0 / (1.2 * 0.65));
    adv_snow = std::max(adv_snow, step * 1.4 * 1.2 / 0.2);
    eye_lo = std::min(eye_lo, rise), eye_hi = std::max(eye_hi, rise);
    heavy_lo = std::min(heavy_lo, heavy), heavy_hi = std::max(heavy_hi, heavy);
    rain_lo = std::min(rain_lo, double(rain_now)), rain_hi = std::max(rain_hi, double(rain_now));
    // NXR_FRAME_DUMP's "rain" start: the streaks or the flakes as before going up for 30 passes in a row.
    const bool old_up = (rain_now > 0.05f && (rain_old_rows - last_rain_old) < 0.0) ||
                        (rain_now * share > 0.0f && std::min(snow_old_rows[0] - last_snow_old[0], snow_old_rows[1] - last_snow_old[1]) < 0.0);
    old_up_run = old_up ? old_up_run + 1 : 0;
    if (old_up_run == 30 && !g_frame_dump_now.exchange(true))
      REXLOG_INFO("[native_x_renderer] precip trace: as before the fall went up for 30 passes in a row: a frame dump "
                  "starts now (if NXR_FRAME_DUMP says rain)");
    if (told < 20 && old_up_run == 1) {
      ++told;
      REXLOG_INFO("[native_x_renderer] precip trace: as before UP from this pass: streaks {:+.2f} m/s (rain {:.3f}, "
                  "downpour {:.3f}), flakes {:+.2f} m/s (wind here {:.2f} {:.2f}, speed {:.2f} m/s); clock {:.3f} s",
                  (rain_old_rows - last_rain_old) * 1.2 * (1.0 - 0.35 * heavy) / wall, rain_now, heavy,
                  std::min(snow_old_rows[0] - last_snow_old[0], snow_old_rows[1] - last_snow_old[1]) * cv0 / wall, wx,
                  wz, raw_speed, tsec);
    }
  }
  if (passes == 0 || wall > 1e-4) {
    ++passes, last_at = now, last_tsec = tsec, last_rain_old = rain_old_rows;
    last_snow_old[0] = snow_old_rows[0], last_snow_old[1] = snow_old_rows[1];
    last_raw[0] = wx, last_raw[1] = wz;
  }
  if (std::chrono::duration<double>(now - said).count() >= 1.0 && passes > 1) {
    said = now;
    REXLOG_INFO("[native_x_renderer] precip trace (D305): {} passes ({}), rain here {:.2f} to {:.2f}, downpour {:.2f} to "
                "{:.2f}, snow's share {:.2f}, wind {:.1f} m/s, lean {:.2f}; AS BEFORE: streaks {:+.1f} to {:+.1f} m/s "
                "down, up in {}; flakes {:+.2f} to {:+.2f}, up in {}; the turned field's swing less the fall: streaks at "
                "the side {:+.1f}, up in {}, up their way {:+.1f}, up in {}; flakes {:+.2f}, up in {}; NEW: streaks in "
                "the world {:+.2f} to {:+.2f}, up in {}, against the eye {:+.2f} to {:+.2f}, up in {}; flakes in the world "
                "{:+.2f} to {:+.2f}, up in {}, against the eye {:+.2f} to {:+.2f}, up in {}; a pass's most of the closest "
                "spacing: streaks {:.2f}, flakes {:.2f}; sideways 100 m up {:.2f} m/s; the eye up {:+.2f} to {:+.2f} m/s",
                passes - 1, on ? "new" : "as before", rain_lo, rain_hi, heavy_lo, heavy_hi, share, k.wind_b[2],
                k.rain[0], rain_old.least, rain_old.most, rain_old.up, snow_old.least, snow_old.most, snow_old.up,
                swing_rain[0].least, swing_rain[0].up, swing_rain[1].least, swing_rain[1].up, swing_snow.least,
                swing_snow.up, rain_world.least, rain_world.most, rain_world.up, rain_eye.least, rain_eye.most,
                rain_eye.up, snow_world.least, snow_world.most, snow_world.up, snow_eye.least, snow_eye.most,
                snow_eye.up, adv_rain, adv_snow, aside, eye_lo, eye_hi);
    rain_old = snow_old = swing_rain[0] = swing_rain[1] = swing_snow = Side{};
    rain_world = rain_eye = snow_world = snow_eye = Side{};
    adv_rain = adv_snow = aside = 0.0, eye_lo = heavy_lo = rain_lo = 1e9, eye_hi = heavy_hi = rain_hi = -1e9, passes = 1;
  }
}

void Sky::DrawRainMap(IDeviceContext* context, const Inputs& in) {
  if (!rain_map_this_ || !rain_map_srb_) return;
  const int next = rain_map_made_ ? 1 - rain_map_now_ : rain_map_now_;
  auto set = [&](const char* name, IDeviceObject* object) {
    if (auto* v = rain_map_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
  };
  set("SkyConstants", constants_);
  set("weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("shapeTex", shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("detailTex", detail_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("stormCloudTex", StormCloudView(in));
  set("stormConvTex", StormCloudView(in, true));
  set("cloudMassTex", in.cloud_mass && in.cloud_mass_size > 0.0f ? in.cloud_mass : StormCloudView(in));
  set("rainLastTex", rain_map_[1 - next]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("rainOut", rain_map_[next]->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  context->SetPipelineState(rain_map_pso_);
  context->CommitShaderResources(rain_map_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs(kRainMapSize / 8, kRainMapSize / 8, 1));
  rain_map_now_ = next, rain_map_made_ = true, rain_map_reset_ = false;
  // The 2 x 2 texels round the eye copied out (PrepareRainMap reads them at the next making, when this is long done).
  if (rain_map_wait_ == 0) {
    const float ux = in.eye[0] / kRainMapCell - rain_map_at_[0] - 0.5f, uz = in.eye[2] / kRainMapCell - rain_map_at_[1] - 0.5f;
    const uint32_t x0 = uint32_t(std::clamp(int(std::floor(ux)), 0, int(kRainMapSize) - 2));
    const uint32_t z0 = uint32_t(std::clamp(int(std::floor(uz)), 0, int(kRainMapSize) - 2));
    Box box(x0, x0 + 2, z0, z0 + 2);
    CopyTextureAttribs copy(rain_map_[next], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, rain_map_read_,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    copy.pSrcBox = &box;
    context->CopyTexture(copy);
    rain_map_wait_ = 4;
  }
  if (rain_map_full_due_ && rain_map_full_wait_ == 0) {
    rain_map_full_due_ = false;
    if (!rain_map_full_) {
      TextureDesc d;
      d.Name = "NativeXRenderer sky rain map, read whole";
      d.Type = RESOURCE_DIM_TEX_2D;
      d.Width = d.Height = kRainMapSize;
      d.Format = TEX_FORMAT_RGBA32_FLOAT;
      d.Usage = USAGE_STAGING;
      d.CPUAccessFlags = CPU_ACCESS_READ;
      device_->CreateTexture(d, nullptr, &rain_map_full_);
    }
    if (rain_map_full_) {
      CopyTextureAttribs copy(rain_map_[next], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, rain_map_full_,
                              RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->CopyTexture(copy);
      rain_map_full_at_[0] = rain_map_at_[0], rain_map_full_at_[1] = rain_map_at_[1];
      rain_map_full_eye_[0] = in.eye[0], rain_map_full_eye_[1] = in.eye[2];
      rain_map_full_wait_ = 8;
    }
  }
}

// D298: the rain map the fog pass reads (a texel of nothing before one is made).
ITexture* Sky::RainMapForFog() {
  if (rain_map_made_ && rain_map_[rain_map_now_]) return rain_map_[rain_map_now_];
  return rain_map_none_;
}

// D299: the wind field (the upgrade list's eighth step, "3D terrain-following wind"; the user's weather model: "drift and
// slant from wind", derived, with an override). The match's wind is one number for the whole map (its way fixed: where
// the rain leans to); the wind at a place is derived from it, the ground and the gusts: kWindMapCS's map round the eye
// (128 x 128 texels of 16 m: the ground's shelter, rises and slopes, made again only when the eye has gone 512 m, the
// ground standing still) and kWindRead's gusts carried down the wind at its speed. What reads it: the rain's lean at the
// eye (the streaks) and the wind's sound (WindHere, from the map read back and the same gusts worked out here). No fluid: nothing our renderer or the game draws is pushed by a wind that a
// fluid's wakes and eddies would show (decisions.md D299 lists what was looked at). Each player's own: no gameplay reads
// it.
constexpr uint32_t kWindMapSize = 128;
constexpr float kWindMapCell = 16.0f;
namespace {
// The fog pass's h21 and kWindRead's WindNoise on the CPU (float, as the shader works).
float WindNoiseCpu(float px, float py) { return ws_wind_noise(px, py); }
}  // namespace

// D300: the match's wind's way, where it blows to (world x and z, unit): toward -(6, 3), the way the clouds drift
// (Fill's drift, read at p + drift: what is seen moves toward -drift), lean with height (cloud_density's shear) and
// carry the ground fog (renderer.cpp's step.wind, -6 and -3 times a share). Until D300 the rain leant and fell toward
// +(6, 3) and D299's field followed it: the rain blew against the clouds, and a hill's lee lay on its upwind side.
// One way now for all; kFogPS's streaks and far shafts and kWindMapCS take it from wind_b.xy. NXR_SKY_DEFINES=
// OLD_WIND_WAY: +(6, 3) as before.
static void MatchWindWay(float& x, float& z) {
  static const bool old = SkyDefined("OLD_WIND_WAY");
  const float s = old ? 1.0f : -1.0f;
  x = s * 0.894427f, z = s * 0.447214f;
}

bool Sky::PrepareWindMap(IDeviceContext* context, const Inputs& in, SkyConstantBlock& k) {
  static const bool old = SkyDefined("OLD_WIND_FIELD");
  static const double ab = [] {
    const char* v = std::getenv("NXR_WIND_FIELD_AB");
    const double s = v ? std::atof(v) : 0.0;
    return std::isfinite(s) && s > 0.0 ? s : 0.0;
  }();
  static const double log_every = [] {
    const char* v = std::getenv("NXR_WIND_FIELD_LOG");
    const double s = v ? std::atof(v) : 10.0;
    return std::isfinite(s) && s > 0.0 ? s : 10.0;
  }();
  static const float gust_amp = [] {  // NXR_SKY_DEFINES=GUST <x>: the gusts' strength (kWindRead), the same here
    const char* v = std::getenv("NXR_SKY_DEFINES");
    if (!v) return 0.5f;
    const char* g = std::strstr(v, "GUST ");
    const float s = g ? float(std::atof(g + 5)) : 0.5f;
    return std::isfinite(s) && s >= 0.0f ? s : 0.5f;
  }();
  wind_map_this_ = false;
  wind_here_now_ = false;  // (D305: set below when the wind here is worked out)
  std::fill(k.wind_map, k.wind_map + 4, 0.0f);
  std::fill(k.wind_c, k.wind_c + 4, 0.0f);
  // The match's wind's way: where it blows to (D300: toward -(6, 3) of x and z, as the clouds, their shear and the
  // ground fog drift; the rain's streaks and far shafts lean that way from wind_b.xy).
  float wx = 0.0f, wz = 0.0f;
  MatchWindWay(wx, wz);
  const float wind = std::isfinite(in.wind) ? std::clamp(in.wind, 0.0f, 1.0f) : 0.0f;
  const float speed = 1.0f + 19.0f * wind;  // m/s: a breeze at 30% about 7, a gale 20
  k.wind_b[0] = wx, k.wind_b[1] = wz, k.wind_b[2] = speed, k.wind_b[3] = 0.0f;
  const auto now = std::chrono::steady_clock::now();
  const double dt = wind_time_.time_since_epoch().count()
                        ? std::clamp(std::chrono::duration<double>(now - wind_time_).count(), 0.0, 0.25)
                        : 0.0;
  wind_time_ = now;
  wind_travel_ += speed * dt;
  if (!(wind_travel_ >= 0.0 && wind_travel_ < 1e12)) wind_travel_ = 0.0;
  // (Each size's offset in its own cells, wrapped where its noise's lattice repeats: kWindRead's WindNoise.)
  k.wind_c[0] = float(std::fmod(wind_travel_ / 120.0, 256.0));
  k.wind_c[1] = float(std::fmod(wind_travel_ / 45.0, 256.0));
  k.wind_c[2] = float(std::fmod(0.6 * wind_travel_ / 25.0, 256.0));
  if (old) return false;
  const float set = g_wind_local.load(std::memory_order_relaxed);
  float amount = std::isfinite(set) && set >= 0.0f ? std::min(set, 4.0f) : 1.0f;
  if (ab > 0.0) {  // NXR_WIND_FIELD_AB: by turns, the field and the match's wind alike everywhere
    static const auto start = now;
    const bool on = int64_t(std::floor(std::chrono::duration<double>(now - start).count() / ab)) % 2 == 0;
    static int said = -1;
    if (int(on) != said) {
      said = int(on);
      REXLOG_INFO("[native_x_renderer] sky: wind field A/B: {}", on ? "the field" : "the match's alike");
    }
    if (!on) amount = 0.0f;
  }
  k.wind_b[3] = amount;
  if (!wind_map_cs_) return false;
  if (!wind_map_ || !wind_map_read_ || !wind_map_none_) {
    TextureDesc d;
    d.Name = "NativeXRenderer sky wind map";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = kWindMapSize;
    d.Format = TEX_FORMAT_RGBA32_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
    device_->CreateTexture(d, nullptr, &wind_map_);
    TextureDesc r = d;
    r.Name = "NativeXRenderer sky wind map, read";
    r.BindFlags = BIND_NONE;
    r.Usage = USAGE_STAGING;
    r.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(r, nullptr, &wind_map_read_);
    TextureDesc z;
    z.Name = "NativeXRenderer sky no wind map";
    z.Type = RESOURCE_DIM_TEX_2D;
    z.Width = z.Height = 1;
    z.Format = TEX_FORMAT_RGBA32_FLOAT;
    z.Usage = USAGE_IMMUTABLE;
    z.BindFlags = BIND_SHADER_RESOURCE;
    const float level[4] = {wx, wz, 0.0f, 0.0f};
    TextureSubResData texel{level, sizeof(level)};
    TextureData data(&texel, 1);
    device_->CreateTexture(z, &data, &wind_map_none_);
    if (!wind_map_ || !wind_map_read_ || !wind_map_none_) {
      REXLOG_ERROR("[native_x_renderer] sky: no textures for the wind map");
      wind_map_cs_.Release();  // (not asked again)
      return false;
    }
    wind_map_made_ = false;
    REXLOG_INFO("[native_x_renderer] sky: the wind field (D299): {}x{} texels of {:.0f} m round the eye", kWindMapSize,
                kWindMapSize, kWindMapCell);
  }
  if (!wind_map_pso_) {
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky wind map";
    info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    info.pCS = wind_map_cs_;
    SamplerDesc wrap, point;
    wrap.MinFilter = wrap.MagFilter = wrap.MipFilter = FILTER_TYPE_LINEAR;
    wrap.AddressU = wrap.AddressV = wrap.AddressW = TEXTURE_ADDRESS_WRAP;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "weatherTex", wrap}, {SHADER_TYPE_COMPUTE, "heightTex", point}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 2;
    device_->CreateComputePipelineState(info, &wind_map_pso_);
    if (wind_map_pso_) wind_map_pso_->CreateShaderResourceBinding(&wind_map_srb_, true);
    if (!wind_map_srb_) {
      REXLOG_ERROR("[native_x_renderer] sky: no pipeline for the wind map");
      wind_map_cs_.Release();
      return false;
    }
  }
  // The copy made a few fog passes ago, read back (for the wind's sound and the log).
  if (wind_map_wait_ > 0 && --wind_map_wait_ == 0) {
    MappedTextureSubresource mapped;
    context->MapTextureSubresource(wind_map_read_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (mapped.pData) {
      wind_cpu_.resize(size_t(kWindMapSize) * kWindMapSize * 4);
      for (uint32_t y = 0; y < kWindMapSize; ++y)
        std::memcpy(wind_cpu_.data() + size_t(y) * kWindMapSize * 4,
                    static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.Stride, kWindMapSize * 4 * sizeof(float));
      context->UnmapTextureSubresource(wind_map_read_, 0, 0);
      wind_read_at_[0] = wind_copy_at_[0], wind_read_at_[1] = wind_copy_at_[1];
      // NXR_WIND_FIELD_DUMP=<file> (a developer's): each map read back written there (raw float32 rgba, 128 x 128, rows
      // along z), its first texel in the log.
      static const char* dump = std::getenv("NXR_WIND_FIELD_DUMP");
      if (dump && *dump) {
        if (FILE* f = std::fopen(dump, "wb")) {
          std::fwrite(wind_cpu_.data(), sizeof(float), wind_cpu_.size(), f);
          std::fclose(f);
          REXLOG_INFO("[native_x_renderer] sky: the wind map written to {}: first texel {:.0f} {:.0f} (x {:.0f} m)", dump,
                      wind_read_at_[0], wind_read_at_[1], kWindMapCell);
        }
      }
    } else {
      wind_copy_due_ = true;  // (not ready: copied again)
    }
  }
  // Made again when the eye has gone a quarter of the map from its middle, the level's heightmap changed, or every
  // 1,800 fog passes (in case it was not yet whole). (Not by the terrain's constants: they are the frame's first terrain
  // draw's, a patch's, and change with the view while the heightmap and the world on it stay the same: 58 makings in
  // 90 s standing still, run d292_a_carrier.)
  const bool have_terrain = in.terrain && in.terrain_size > 0.0f;
  ++wind_map_frames_;
  if (have_terrain) {
    const float ex = in.eye[0] / kWindMapCell, ez = in.eye[2] / kWindMapCell;
    const float half = float(kWindMapSize / 2);
    const float terr[4] = {in.terrain_size, in.terrain_decode, 0.0f, 0.0f};
    const bool moved = std::abs(ex - (wind_map_at_[0] + half)) > half / 2.0f || std::abs(ez - (wind_map_at_[1] + half)) > half / 2.0f;
    const bool changed = std::memcmp(terr, wind_map_terr_, sizeof(terr)) != 0 || in.terrain != wind_map_terrain_;
    if (!wind_map_made_ || moved || changed || wind_map_frames_ - wind_map_made_at_ > 1800) {
      if (log_every < 5.0 && wind_makes_ < 40)
        REXLOG_INFO("[native_x_renderer] sky: the wind map made again: {}{}{}{}; eye {:.0f} {:.0f}, terrain {} {} {} {} -> "
                    "{} {} {} {}", wind_map_made_ ? "" : "first ", moved ? "moved " : "", changed ? "terrain " : "",
                    wind_map_frames_ - wind_map_made_at_ > 1800 ? "frames" : "", in.eye[0], in.eye[2], wind_map_terr_[0],
                    wind_map_terr_[1], wind_map_terr_[2], wind_map_terr_[3], terr[0], terr[1], terr[2], terr[3]);
      wind_map_at_[0] = std::floor(ex) - half, wind_map_at_[1] = std::floor(ez) - half;
      std::memcpy(wind_map_terr_, terr, sizeof(terr));
      wind_map_terrain_ = in.terrain;
      wind_map_made_at_ = wind_map_frames_;
      wind_map_this_ = true;
    }
  }
  const bool readable = have_terrain && (wind_map_made_ || wind_map_this_);
  k.wind_map[0] = wind_map_at_[0], k.wind_map[1] = wind_map_at_[1], k.wind_map[2] = kWindMapCell;
  k.wind_map[3] = (readable ? 1.0f : 0.0f) + (ab > 0.0 ? 2.0f : 0.0f);
  // The wind here, as kWindRead's WindLocal works it out at the eye: from the copy read back (the ground) and the gusts.
  float mx = wx, mz = wz, stir = 0.0f, ground_here = -1e9f;
  const bool cpu_map = readable && !wind_cpu_.empty();
  if (cpu_map) {
    const float n = float(kWindMapSize);
    const float ux = (in.eye[0] / kWindMapCell - wind_read_at_[0]) / n, uz = (in.eye[2] / kWindMapCell - wind_read_at_[1]) / n;
    const float inside = Smooth(0.0f, 0.08f, std::min(std::min(ux, 1.0f - ux), std::min(uz, 1.0f - uz)));
    if (inside > 0.0f) {
      const float tx = std::clamp(ux, 0.0f, 1.0f) * n - 0.5f, tz = std::clamp(uz, 0.0f, 1.0f) * n - 0.5f;
      const int x0 = std::clamp(int(std::floor(tx)), 0, int(kWindMapSize) - 1), z0 = std::clamp(int(std::floor(tz)), 0, int(kWindMapSize) - 1);
      const int x1 = std::min(x0 + 1, int(kWindMapSize) - 1), z1 = std::min(z0 + 1, int(kWindMapSize) - 1);
      const float fx = std::clamp(tx - float(x0), 0.0f, 1.0f), fz = std::clamp(tz - float(z0), 0.0f, 1.0f);
      auto at = [&](int x, int z, int c) { return wind_cpu_[(size_t(z) * kWindMapSize + size_t(x)) * 4 + size_t(c)]; };
      auto bil = [&](int c) { return Lerp(Lerp(at(x0, z0, c), at(x1, z0, c), fx), Lerp(at(x0, z1, c), at(x1, z1, c), fx), fz); };
      const float t0 = bil(0), t1 = bil(1), t2 = bil(2), t3 = bil(3);
      const float close_by = inside * (1.0f - Smooth(30.0f, 150.0f, in.eye[1] - t3));  // (the ground's part near it)
      if (std::abs(t0) < 8.0f && std::abs(t1) < 8.0f && std::abs(t2) < 8.0f && std::abs(t3) < 1e6f) {
        mx = Lerp(mx, t0, close_by), mz = Lerp(mz, t1, close_by), stir = Lerp(0.0f, std::clamp(t2, 0.0f, 1.0f), close_by);
        ground_here = t3;
      }
    }
  }
  const float qx = in.eye[0] * wx + in.eye[2] * wz, qy = -in.eye[0] * wz + in.eye[2] * wx;
  const float g = (WindNoiseCpu(qx / 120.0f - k.wind_c[0], qy / 70.0f) - 0.5f) * 1.3f +
                  (WindNoiseCpu(qx / 45.0f - k.wind_c[1], qy / 30.0f + 17.0f) - 0.5f) * 0.7f;
  const float gust = std::max(1.0f + gust_amp * (1.0f + stir) * g, 0.15f);
  const float turn = stir * 2.8f * (WindNoiseCpu(qx / 25.0f - k.wind_c[2], qy / 25.0f + 41.0f) - 0.5f);
  const float vx = (std::cos(turn) * mx - std::sin(turn) * mz) * gust, vz = (std::sin(turn) * mx + std::cos(turn) * mz) * gust;
  const float a = std::clamp(amount, 0.0f, 4.0f);
  const float hx = Lerp(wx, vx, a), hz = Lerp(wz, vz, a);
  const float here = std::sqrt(hx * hx + hz * hz);
  if (std::isfinite(hx) && std::isfinite(hz)) wind_here_[0] = hx, wind_here_[1] = hz, wind_here_now_ = true;  // (D305)
  NoteWindHere(std::isfinite(here) ? here : 1.0f, stir);
  static auto said_at = now - std::chrono::hours(1);
  if (std::chrono::duration<double>(now - said_at).count() >= log_every) {
    said_at = now;
    float slow = 9.0f, fast = 0.0f, top = -1e9f, top_x = 0.0f, top_z = 0.0f, low = 1e9f;
    int sheltered = 0, stirred = 0, cells = 0;
    for (size_t i = 0; cpu_map && i + 3 < wind_cpu_.size(); i += 4) {
      const float s = std::sqrt(wind_cpu_[i] * wind_cpu_[i] + wind_cpu_[i + 1] * wind_cpu_[i + 1]);
      if (!std::isfinite(s)) continue;
      slow = std::min(slow, s), fast = std::max(fast, s), ++cells;
      sheltered += s < 0.8f ? 1 : 0, stirred += wind_cpu_[i + 2] > 0.3f ? 1 : 0;
      low = std::min(low, wind_cpu_[i + 3]);
      if (wind_cpu_[i + 3] > top) {
        const size_t t = i / 4;
        top = wind_cpu_[i + 3];
        top_x = (wind_read_at_[0] + float(t % kWindMapSize) + 0.5f) * kWindMapCell;
        top_z = (wind_read_at_[1] + float(t / kWindMapSize) + 0.5f) * kWindMapCell;
      }
    }
    REXLOG_INFO("[native_x_renderer] sky: the wind field (D299): here x{:.2f} of the match's {:.0f}% ({:.1f} m/s), way "
                "{:+.2f} {:+.2f} (the match's {:+.2f} {:+.2f}), the ground's x{:.2f}, gust x{:.2f}, stirred {:.2f}; the map "
                "{} ({} made): slowest x{:.2f}, fastest x{:.2f}, under x0.8 {:.0f}%, stirred {:.0f}%, ground {:.0f} to {:.0f} m "
                "(highest at {:.0f} {:.0f}); amount {:.2f}; eye {:.0f} {:.0f} {:.0f}, its ground {:.1f}",
                here, wind * 100.0f, speed, here > 1e-4f ? hx / here : 0.0f, here > 1e-4f ? hz / here : 0.0f, wx, wz,
                std::sqrt(mx * mx + mz * mz), gust, stir, cpu_map ? "read" : (readable ? "made" : "none"), wind_makes_,
                cells ? slow : 0.0f, fast, cells ? 100.0f * sheltered / cells : 0.0f,
                cells ? 100.0f * stirred / cells : 0.0f, cells ? low : 0.0f, cells ? top : 0.0f, top_x, top_z, amount,
                in.eye[0], in.eye[1], in.eye[2], ground_here);
  }
  return wind_map_this_;
}

// D495 (the owner, 13 Dec 2026, of the snow: "Interiors under destroyed roofs build up over time; intact ones stay
// clear"): the snow's shelter map, 512 x 512 texels of 0.5 m round the eye (kSnowShelterCS), made every 8th fog pass
// while snow may lie, from the blocker map (D304) and the terrain's heightmap; the fog pass holds the lying snow under
// where a cover stood to what has fallen since it went. Off (native_x_renderer_snow_shelter false) or without the
// blocker map or the terrain: none (snow_d.w 0), as before.
constexpr uint32_t kShelterSize = 512;
constexpr float kShelterCell = 0.5f;
void Sky::PrepareSnowShelter(const Inputs& in, SkyConstantBlock& k) {
  std::fill(k.snow_d, k.snow_d + 4, 0.0f);
  std::fill(k.snow_e, k.snow_e + 4, 0.0f);
  shelter_this_ = false;
  if (!in.snow_shelter || shelter_failed_ || !shelter_cs_ || !device_ || !in.terrain || k.snow_b[2] < 0.5f) {
    shelter_made_ = false;
    return;
  }
  if (!shelter_[0] || !shelter_[1]) {
    for (int i = 0; i < 2; ++i) {
      TextureDesc d;
      d.Name = "NativeXRenderer sky snow shelter map";
      d.Type = RESOURCE_DIM_TEX_2D;
      d.Width = d.Height = kShelterSize;
      // (D648: whole floats, as the rain map's: halves lost a light snowfall's steps over half a cover.)
      d.Format = SkyDefined("OLD_SHELTER_HALF") ? TEX_FORMAT_RGBA16_FLOAT : TEX_FORMAT_RGBA32_FLOAT;
      d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
      device_->CreateTexture(d, nullptr, &shelter_[i]);
    }
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky snow shelter map";
    info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    info.pCS = shelter_cs_;
    SamplerDesc point;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "heightTex", point},
                                       {SHADER_TYPE_COMPUTE, "blockTex", point},
                                       {SHADER_TYPE_COMPUTE, "shelterLastTex", point}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 3;
    if (shelter_[0] && shelter_[1]) device_->CreateComputePipelineState(info, &shelter_pso_);
    if (shelter_pso_) shelter_pso_->CreateShaderResourceBinding(&shelter_srb_, true);
    if (!shelter_srb_) {
      REXLOG_ERROR("[native_x_renderer] sky: no snow shelter map (D495)");
      shelter_failed_ = true;
      return;
    }
    shelter_made_ = false;
    REXLOG_INFO("[native_x_renderer] sky: the snow's shelter map (D495): {}x{} texels of {:.1f} m round the eye",
                kShelterSize, kShelterSize, kShelterCell);
  }
  const auto now = std::chrono::steady_clock::now();
  const bool due = !shelter_made_ || shelter_frames_ % 8 == 0;
  ++shelter_frames_;
  if (due) {
    const float ex = in.eye[0] / kShelterCell, ez = in.eye[2] / kShelterCell;
    if (!std::isfinite(ex) || !std::isfinite(ez) || std::abs(ex) > 1e7f || std::abs(ez) > 1e7f) return;
    double dt = shelter_made_ ? std::chrono::duration<double>(now - shelter_time_).count() : 0.0;
    dt = std::clamp(std::isfinite(dt) ? dt : 0.0, 0.0, 2.0);
    shelter_time_ = now;
    // (The snow that grew on open ground this step: the rain map's rate at the eye's snowfall.)
    const float falls = std::max(rain_here_, std::max(k.rain_map_b[1], 0.0f));
    const float grew = std::max(k.snow_b[0], 0.0f) * std::clamp(falls, 0.0f, 1.0f) * std::clamp(k.snow[0], 0.0f, 1.0f) * float(dt);
    k.snow_e[0] = shelter_at_[0], k.snow_e[1] = shelter_at_[1];
    k.snow_e[2] = std::isfinite(grew) ? grew : 0.0f;
    k.snow_e[3] = shelter_made_ ? std::max(float(dt), 1e-4f) : 0.0f;
    // NXR_SHELTER_TEST=<from>,<to> (a developer's, D495's check): every place in the map taken as under a roof 5 m up
    // from `from` to `to` seconds after the first map (+1000 on the step's seconds), so the snow rebuilds after it
    // everywhere, as under a roof destroyed at `to`.
    static const std::array<double, 2> test = [] {
      std::array<double, 2> s{-1.0, -1.0};
      if (const char* v = std::getenv("NXR_SHELTER_TEST"))
        if (std::sscanf(v, "%lf,%lf", &s[0], &s[1]) != 2) s = {-1.0, -1.0};
      return s;
    }();
    static const auto first = now;
    const double since = std::chrono::duration<double>(now - first).count();
    if (test[1] > test[0] && test[0] >= 0.0 && since >= test[0] && since < test[1] && shelter_made_) k.snow_e[3] += 1000.0f;
    // (Moved by whole texels, and only once the eye is a sixteenth of the map from its middle.)
    const float half = float(kShelterSize / 2);
    if (!shelter_made_ || std::abs(ex - (shelter_at_[0] + half)) > half / 8.0f || std::abs(ez - (shelter_at_[1] + half)) > half / 8.0f)
      shelter_at_[0] = std::floor(ex) - half, shelter_at_[1] = std::floor(ez) - half;
    shelter_this_ = true;
  }
  if (shelter_made_ || shelter_this_) {
    k.snow_d[0] = shelter_at_[0], k.snow_d[1] = shelter_at_[1], k.snow_d[2] = kShelterCell, k.snow_d[3] = float(kShelterSize);
  }
}

// D503 (the owner: "There's also a storm fog that's part of the measurements too", and "For the wind fog that gets
// blown, we could use our existing fluid fog system and tune it to look like blowing snow"): the original's wind fog
// (Post_Process_Wind_Fog; weather-spec-package.md, UPDATE 2026-12-13), its own effect on the ground fog's fluid (D267:
// the fog pass reads the fluid's field, fog_ps.glsl), alongside the ground fog. Its intensity the measured rule, the
// weather's largest term / 5 (our terms 0 to 1 are the original's 0 to 10 / 10: the rain or snow falling at the eye,
// the wind): light snow 0.845, rain 1.2, a blizzard 2. Its light the original's Ambient Fog Color x 1.3. D302's
// blowing snow gives way to it while it is switched on.
void Sky::PrepareWindFog(const Inputs& in, SkyConstantBlock& k) {
  std::fill(k.wind_fog, k.wind_fog + 4, 0.0f);
  std::fill(k.wind_fog_b, k.wind_fog_b + 3, 0.0f);  // (w: the aurora, D658)
  // D548: the dust's share of what the wind carries (the snow falling here against the dust in the air).
  const float carried_snow = std::clamp(k.fog_b[3], 0.0f, 1.0f) * (k.snow[2] > 0.5f ? snow_share_now_ : 0.0f);
  const float dust = std::clamp(in.dust, 0.0f, 1.0f);
  dust_share_now_ = dust > 0.0f ? dust / (dust + carried_snow) : 0.0f;
  if (!in.wind_fog) return;
  k.wind_fog[1] = 1.0f;
  if (!in.ground || !in.ground_amount || in.ground_size <= 0.0f) return;  // (the fluid not running: none)
  const float term = std::max(std::clamp(k.fog_b[3], 0.0f, 1.0f), std::clamp(k.ssr[1], 0.0f, 1.0f));
  k.wind_fog[0] = 10.0f * term / 5.0f;
  k.wind_fog[2] = in.wind_fog_shift[0], k.wind_fog[3] = in.wind_fog_shift[1];
  FogTintFor(k, dust_share_now_, k.view[2], 1.0f, k.wind_fog_b);
  for (int c = 0; c < 3; ++c) k.wind_fog_b[c] *= 1.3f;
}

bool Sky::WindNow(float out[3]) const {
  if (last_fog_.size() != sizeof(SkyConstantBlock)) return false;
  SkyConstantBlock k;
  std::memcpy(&k, last_fog_.data(), sizeof(k));
  const float speed = std::max(k.wind_b[2], 0.0f);
  out[0] = k.wind_b[0] * speed, out[1] = 0.0f, out[2] = k.wind_b[1] * speed;
  return std::isfinite(out[0]) && std::isfinite(out[2]);
}

void Sky::DrawSnowShelter(IDeviceContext* context, const Inputs& in) {
  if (!shelter_this_ || !shelter_srb_ || !in.terrain) return;
  ITextureView* block = blocker_made_ && blocker_depth_[blocker_now_]
                            ? blocker_depth_[blocker_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)
                            : (no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr);
  if (!block) return;
  const int next = shelter_made_ ? 1 - shelter_now_ : shelter_now_;
  auto set = [&](const char* name, IDeviceObject* object) {
    if (auto* v = shelter_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
  };
  set("SkyConstants", constants_);
  set("heightTex", in.terrain);
  set("blockTex", block);
  set("shelterLastTex", shelter_[1 - next]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("shelterOut", shelter_[next]->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  context->SetPipelineState(shelter_pso_);
  context->CommitShaderResources(shelter_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs(kShelterSize / 8, kShelterSize / 8, 1));
  shelter_now_ = next, shelter_made_ = true;
}

void Sky::DrawWindMap(IDeviceContext* context, const Inputs& in) {
  if (!wind_map_srb_) return;
  if (wind_map_this_ && in.terrain) {
    auto set = [&](const char* name, IDeviceObject* object) {
      if (auto* v = wind_map_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
    };
    set("SkyConstants", constants_);
    set("weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set("heightTex", in.terrain);
    set("windOut", wind_map_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
    context->SetPipelineState(wind_map_pso_);
    context->CommitShaderResources(wind_map_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->DispatchCompute(DispatchComputeAttribs(kWindMapSize / 8, kWindMapSize / 8, 1));
    wind_map_made_ = true, wind_copy_due_ = true;
    ++wind_makes_;
  }
  // The whole map copied out once made (PrepareWindMap reads it 4 fog passes later, when this is long done).
  if (wind_copy_due_ && wind_map_made_ && wind_map_wait_ == 0) {
    CopyTextureAttribs copy(wind_map_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, wind_map_read_,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(copy);
    wind_copy_at_[0] = wind_map_at_[0], wind_copy_at_[1] = wind_map_at_[1];
    wind_copy_due_ = false, wind_map_wait_ = 4;
  }
}

// D299: the wind map the fog pass reads (a texel of the match's way before one is made).
ITexture* Sky::WindMapForFog() {
  if (wind_map_made_ && wind_map_) return wind_map_;
  return wind_map_none_;
}

// D291: the sky-light cube (the upgrade list's fourth step, 2 Dec 2026: "sky-light cube for ambient and reflections"):
// a small cube map of the sky as the sky's pass draws it, its clouds in it, for what reflects the sky where the view
// holds none of it: the sea's reflection where the reflected way is out of the view, which took the palette greyed by
// the clouds' cover (a clear sky's blue, evenly greyed, under any clouds). The prefiltered environment map of image
// based lighting (Miller and Hoffman 1984; Debevec 1998; Karis 2013), its mips here made by GenerateMips (boxes, not a
// reflection lobe's filter; four levels). The faces lie side by side in two textures, the clouds' march's (RGBA16F) and the sky's
// over them (the view's format: the sky's pipeline), copied into the cube. 64 texels a face (NXR_SKY_CUBE_SIZE: 16 to
// 128); the clouds marched a face a frame (NXR_SKY_CUBE_FACES: 1 to 6), so each is at most six frames old; the sky
// over them composed every frame (the exposure in it, as the view's). NXR_SKY_DEFINES=OLD_SKY_CUBE: none of it made,
// the fog pass as before.
static uint32_t SkyCubeSize() {
  static const uint32_t n = [] {
    const char* v = std::getenv("NXR_SKY_CUBE_SIZE");
    const int s = v ? std::atoi(v) : 64;
    return uint32_t(s == 16 || s == 32 || s == 64 || s == 128 ? s : 64);
  }();
  return n;
}

void Sky::DrawSkyCubeClouds(IDeviceContext* context, const SkyConstantBlock& k) {
  static const bool old = SkyDefined("OLD_SKY_CUBE");
  static const uint32_t per_frame = [] {
    const char* v = std::getenv("NXR_SKY_CUBE_FACES");
    return uint32_t(std::clamp(v ? std::atoi(v) : 1, 1, 6));
  }();
  if (old || !cloud_pso_ || !cloud_srb_) return;
  const uint32_t n = SkyCubeSize();
  for (RefCntAutoPtr<ITexture>* t : {std::addressof(sky_cube_clouds_), std::addressof(sky_cube_aux_)}) {
    if (*t) continue;
    TextureDesc d;
    d.Name = t == std::addressof(sky_cube_clouds_) ? "NativeXRenderer sky cube, its clouds" : "NativeXRenderer sky cube, where";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = n * 6, d.Height = n, d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(d, nullptr, &(*t));
    if (!*t) return;
    // (Cleared as made, to no cloud: a face not marched yet shows the sky alone; and no texture is read unwritten.)
    const float none[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    context->ClearRenderTarget((*t)->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), none, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  }
  SkyConstantBlock cube = k;
  cube.bolt[3] = 0.0f;  // (none of the view's flags: no hidden rays, no checkerboard)
  cube.misc[0] = 0.0f;  // (each texel's start in its step the same every frame)
  cube.sky_cube[0] = 1.0f, cube.sky_cube[1] = float(n);
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &cube, sizeof(cube));
  context->UnmapBuffer(constants_, MAP_WRITE);
  ITextureView* both[2] = {sky_cube_clouds_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
                           sky_cube_aux_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET)};
  context->SetRenderTargets(2, both, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(cloud_pso_);
  context->CommitShaderResources(cloud_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  for (uint32_t i = 0; i < per_frame; ++i) {
    Viewport viewport;  // (the face's part of the textures)
    viewport.TopLeftX = float(sky_cube_face_ * n);
    viewport.Width = viewport.Height = float(n);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
    sky_cube_face_ = (sky_cube_face_ + 1) % 6;
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
}

void Sky::ComposeSkyCube(IDeviceContext* context, const SkyConstantBlock& k, TEXTURE_FORMAT format) {
  static const bool old = SkyDefined("OLD_SKY_CUBE");
  if (old || !sky_pso_ || !sky_srb_ || !sky_cube_clouds_) return;
  const uint32_t n = SkyCubeSize();
  if (sky_cube_atlas_ && sky_cube_atlas_->GetDesc().Format != format) {
    sky_cube_atlas_.Release(), sky_cube_.Release();
    sky_cube_ok_ = false;
  }
  if (!sky_cube_atlas_) {
    TextureDesc d;
    d.Name = "NativeXRenderer sky cube, its faces";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = n * 6, d.Height = n, d.Format = format;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(d, nullptr, &sky_cube_atlas_);
    if (!sky_cube_atlas_) return;
  }
  if (!sky_cube_) {
    // (Four levels, 64 to 8 texels a face: the fog pass reads at SKY_CUBE_LOD, 1; each level more is a blit and a
    // barrier a frame.)
    const uint32_t mips = 4;
    TextureDesc d;
    d.Name = "NativeXRenderer sky cube";
    d.Type = RESOURCE_DIM_TEX_CUBE;
    d.Width = d.Height = n, d.ArraySize = 6, d.MipLevels = mips, d.Format = format;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    d.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;
    device_->CreateTexture(d, nullptr, &sky_cube_);
    if (!sky_cube_) {
      REXLOG_ERROR("[native_x_renderer] sky: the sky-light cube could not be made (format {})", int(format));
      sky_cube_atlas_.Release();
      return;
    }
  }
  SkyConstantBlock cube = k;
  cube.sky_cube[0] = 1.0f, cube.sky_cube[1] = float(n);
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &cube, sizeof(cube));
  context->UnmapBuffer(constants_, MAP_WRITE);
  if (auto* v = sky_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "cloudTex"))
    v->Set(sky_cube_clouds_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  ITextureView* rt = sky_cube_atlas_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &rt, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(n * 6), viewport.Height = float(n);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(sky_pso_);
  context->CommitShaderResources(sky_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  for (uint32_t f = 0; f < 6; ++f) {
    Box box(f * n, (f + 1) * n, 0, n);
    CopyTextureAttribs copy(sky_cube_atlas_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, sky_cube_,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    copy.pSrcBox = &box;
    copy.DstSlice = f;
    context->CopyTexture(copy);
  }
  context->GenerateMips(sky_cube_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (!sky_cube_ok_) {
    static bool said = false;
    if (!said) {
      said = true;
      REXLOG_INFO("[native_x_renderer] sky: the sky-light cube (D291): {} texels a face, format {}, its clouds marched a "
                  "face a frame", n, int(format));
    }
  }
  sky_cube_ok_ = true;
  sky_cube_at_ = std::chrono::steady_clock::now();
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
}

// D277: the physical sky's table (kSkyPS, phys.z): 192 x 128 texels of the sky by direction, drawn by the sky's own
// shader each frame (24,576 texels of the march in place of every sky pixel's), two textures by turns as the clouds'
// shadow map is. Leaves `k` in the constants with phys.x 2 (the table is there to be read).
void Sky::DrawSkyTable(IDeviceContext* context, SkyConstantBlock& k, TEXTURE_FORMAT format) {
  if (k.phys[0] < 0.5f || !sky_srb_) return;
  // D288: the air's two tables with the sky's, each two by turns (one read while the other is drawn; the pass has
  // all three bound whichever it draws).
  struct Table {
    RefCntAutoPtr<ITexture>* pair;
    const char* name;
    const char* variable;
    uint32_t width, height;
  };
  const Table tables[] = {{air_through_, "NativeXRenderer sky air, through", "airThroughTex", 256, 64},
                          {air_many_, "NativeXRenderer sky air, scattered again", "airManyTex", 64, 32},
                          {sky_table_, "NativeXRenderer sky table", "skyTableTex", 192, 128}};
  for (const Table& t : tables)
    for (int i = 0; i < 2; ++i) {
      if (t.pair[i]) continue;
      TextureDesc d;
      d.Name = t.name;
      d.Type = RESOURCE_DIM_TEX_2D;
      d.Width = t.width, d.Height = t.height, d.Format = format;
      d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
      device_->CreateTexture(d, nullptr, &t.pair[i]);
      if (!t.pair[i]) return;
      // (Cleared as made: one is read, bound, before it is first drawn.)
      ITextureView* rt = t.pair[i]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
      const float zero[4] = {};
      context->SetRenderTargets(1, &rt, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->ClearRenderTarget(rt, zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
      air_haze_ = air_deep_ = 0.0f;  // (the air's drawn again)
    }
  // (The tables hold what a 16 bit float does: in another format, and with NXR_SKY_DEFINES=OLD_AIR, the march as
  // before and no air tables drawn.)
  static const bool old_air = SkyDefined("OLD_AIR");
  const bool airy = format == TEX_FORMAT_RGBA16_FLOAT && !old_air;
  auto bind = [&](const Table& t, int which) {
    if (auto* v = sky_srb_->GetVariableByName(SHADER_TYPE_PIXEL, t.variable))
      v->Set(t.pair[which]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  };
  auto draw = [&](int index, float mode) {
    const Table& t = tables[index];
    const int into = table_now_[index] ^ 1;
    for (int i = 0; i < 3; ++i) bind(tables[i], table_now_[i]);
    SkyConstantBlock table = k;
    table.phys[2] = mode;
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &table, sizeof(table));
    context->UnmapBuffer(constants_, MAP_WRITE);
    ITextureView* rt = t.pair[into]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    context->SetRenderTargets(1, &rt, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(t.width), viewport.Height = float(t.height);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(sky_pso_);
    context->CommitShaderResources(sky_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    table_now_[index] = into;
  };
  // D288: the air's tables hang on the haze (phys.y) and the air's depth toward a low sun (phys.w) alone, not on the
  // sun's place or the eye's: drawn again only when either has moved by a part in a thousand (the second table's 64
  // directions of 16 steps a texel are a long wait for the few texels there are: a third of a millisecond, run
  // cl_e_12new, where the sky's own table and the sky are under a tenth).
  if (airy && (std::abs(k.phys[1] - air_haze_) > 0.001f * k.phys[1] || std::abs(k.phys[3] - air_deep_) > 0.001f * k.phys[3])) {
    draw(0, 2.0f), draw(1, 3.0f);
    air_haze_ = k.phys[1], air_deep_ = k.phys[3];
    ++air_drawn_;
  }
  draw(2, airy ? 4.0f : 1.0f);
  for (int i = 0; i < 3; ++i) bind(tables[i], table_now_[i]);
  k.phys[2] = 0.0f, k.phys[0] = 2.0f;
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
  if (!airy) return;
  // D288: the palette's sky (Fill) from this table: its column a quarter turn round from the sun (95.5 of 0 to 191:
  // the two texels either side, averaged), copied out every fourth frame and read four frames later, as the cloud at
  // the eye is (ProbeCloudAtEye).
  if (!sky_side_read_) {
    TextureDesc d;
    d.Name = "NativeXRenderer sky table, a quarter turn from the sun, read";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = 2, d.Height = 128, d.Format = format;
    d.Usage = USAGE_STAGING, d.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(d, nullptr, &sky_side_read_);
    if (!sky_side_read_) return;
  }
  if (sky_side_wait_ > 0) {
    if (--sky_side_wait_ > 0) return;
    MappedTextureSubresource mapped;
    context->MapTextureSubresource(sky_side_read_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (!mapped.pData) {
      sky_side_wait_ = 1;  // (not there yet: the next frame)
      return;
    }
    auto half = [](uint16_t h) {
      const int e = (h >> 10) & 31, m = h & 1023;
      if (e == 31) return -1.0f;  // (no number, or none with an end: refused below)
      const float v = e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m + 1024), e - 25);
      return (h & 0x8000) ? -v : v;
    };
    float side[128][3];
    bool plain = true;
    for (int y = 0; y < 128 && plain; ++y) {
      const uint16_t* row = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.Stride);
      for (int c = 0; c < 3; ++c) {
        const float a = half(row[c]), b = half(row[4 + c]);
        plain = plain && a >= 0.0f && b >= 0.0f;
        side[y][c] = 0.5f * (a + b);
      }
    }
    context->UnmapTextureSubresource(sky_side_read_, 0, 0);
    if (plain) {
      std::memcpy(sky_side_, side, sizeof(side));
      sky_side_at_ = std::chrono::steady_clock::now();
    }
    // NXR_SKY_SIDE_LOG=1 (a developer's): what was read (linear: 70, 22, 6 and 1.5 degrees up), every 64th read.
    static const bool say = [] {
      const char* v = std::getenv("NXR_SKY_SIDE_LOG");
      return v && *v == '1';
    }();
    static uint64_t reads = 0;
    if (say && reads++ % 64 == 0)
      REXLOG_INFO("[native_x_renderer] sky: the table a quarter turn from the sun{}: row 123 {:.3f} {:.3f} {:.3f}, 78 "
                  "{:.3f} {:.3f} {:.3f}, 41 {:.3f} {:.3f} {:.3f}, 21 {:.3f} {:.3f} {:.3f} (the air's tables drawn {} times)",
                  plain ? "" : " (refused: not plain numbers)", side[123][0], side[123][1], side[123][2], side[78][0],
                  side[78][1], side[78][2], side[41][0], side[41][1], side[41][2], side[21][0], side[21][1], side[21][2],
                  air_drawn_);
    return;
  }
  if (sky_side_frames_++ % 4 != 0) return;
  Box box(95, 97, 0, 128);
  CopyTextureAttribs copy(sky_table_[table_now_[2]], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, sky_side_read_,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  copy.pSrcBox = &box;
  context->CopyTexture(copy);
  sky_side_wait_ = 4;
}

// D269: the cloud at the eye, for the buffeting of a plane in cloud. Every eighth frame the clouds' own shader draws
// one pixel with bolt.w's 8 set (the density at the eye and round it, as the march has it: the storm's cloud, the
// turbulence, the wakes' holes aside), copied out and read four frames later; `cloud_buffet_` follows it, a second to
// come and to go, while the player is seated in a vehicle (on foot nobody is in a cloud; a vehicle on the ground under
// a low deck is not in it either: the layer's foot is hundreds of metres up).
void Sky::ProbeCloudAtEye(IDeviceContext* context, const SkyConstantBlock& k) {
  const auto now = std::chrono::steady_clock::now();
  const float dt = cloud_probe_at_.time_since_epoch().count()
                       ? std::min(std::chrono::duration<float>(now - cloud_probe_at_).count(), 0.25f) : 0.0f;
  cloud_probe_at_ = now;
  if (!g_cloud_buffet_on.load(std::memory_order_relaxed)) {
    cloud_at_eye_ = cloud_buffet_ = 0.0f, cloud_probe_wait_ = 0;
    g_cloud_buffet.store(0.0f, std::memory_order_relaxed);
    return;
  }
  if (!cloud_probe_[0]) {
    TextureDesc d;
    d.Name = "NativeXRenderer clouds at the eye";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 1, d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(d, nullptr, &cloud_probe_[0]);
    device_->CreateTexture(d, nullptr, &cloud_probe_[1]);
    d.Name = "NativeXRenderer clouds at the eye, read";
    d.BindFlags = BIND_NONE, d.Usage = USAGE_STAGING, d.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(d, nullptr, &cloud_probe_read_);
  }
  if (!cloud_probe_[0] || !cloud_probe_[1] || !cloud_probe_read_) return;
  if (cloud_probe_wait_ > 0) {
    if (--cloud_probe_wait_ == 0) {
      MappedTextureSubresource mapped;
      context->MapTextureSubresource(cloud_probe_read_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
      if (mapped.pData) {
        // (A 16 bit float, 0 to 1.)
        const uint16_t half = *static_cast<const uint16_t*>(mapped.pData);
        const int e = (half >> 10) & 31, m = half & 1023;
        const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? 0.0f : std::ldexp(float(m + 1024), e - 25);
        cloud_at_eye_ = (half & 0x8000) ? 0.0f : std::clamp(v, 0.0f, 1.0f);
        context->UnmapTextureSubresource(cloud_probe_read_, 0, 0);
      }
    }
  } else if (cloud_probe_frames_ % 8 == 0) {
    SkyConstantBlock probe = k;
    probe.bolt[3] += 8.0f;
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &probe, sizeof(probe));
    context->UnmapBuffer(constants_, MAP_WRITE);
    ITextureView* both[2] = {cloud_probe_[0]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
                             cloud_probe_[1]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET)};
    context->SetRenderTargets(2, both, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = viewport.Height = 1.0f;
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(cloud_pso_);
    context->CommitShaderResources(cloud_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs copy(cloud_probe_[0], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_probe_read_,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(copy);
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    cloud_probe_wait_ = 4;
  }
  ++cloud_probe_frames_;
  // NXR_CLOUD_BUFFET_TEST=<0 to 1> (a developer's): the cloud at the eye taken as that, seated or not.
  static const float forced = [] {
    const char* v = std::getenv("NXR_CLOUD_BUFFET_TEST");
    return v && *v ? std::clamp(float(std::atof(v)), 0.0f, 1.0f) : -1.0f;
  }();
  // NXR_CLOUD_BUFFET_LOG=1 (a developer's): what was read, every 64th frame.
  static const bool say = [] {
    const char* v = std::getenv("NXR_CLOUD_BUFFET_LOG");
    return v && *v == '1';
  }();
  if (say && cloud_probe_frames_ % 64 == 0)
    REXLOG_INFO("[native_x_renderer] sky: the cloud at the eye {:.3f}, the buffeting {:.2f} (the eye {:.0f} m over the sea, the layer from {:.0f} m)",
                cloud_at_eye_, cloud_buffet_, k.eye[1], k.cloud[2] * k.misc[2]);
  const bool seated = !g_eye_on_foot.load(std::memory_order_relaxed) && g_eye_in_world.load(std::memory_order_relaxed);
  const float aim = forced >= 0.0f ? forced : seated ? Smooth(0.03f, 0.45f, cloud_at_eye_) : 0.0f;
  cloud_buffet_ += std::clamp(aim - cloud_buffet_, -dt / 1.0f, dt / 1.0f);
  g_cloud_buffet.store(cloud_buffet_, std::memory_order_relaxed);
  static bool said = false;
  if ((cloud_buffet_ > 0.3f) != said) {
    said = !said;
    REXLOG_INFO("[native_x_renderer] sky: the cloud's buffeting {} (the cloud at the eye {:.2f}, seated {})",
                said ? "on" : "off", cloud_at_eye_, seated);
  }
}

namespace {
float HalfToFloat(uint16_t h) {  // (-1 for no number or none with an end: refused by the callers)
  const int e = (h >> 10) & 31, m = h & 1023;
  if (e == 31) return -1.0f;
  const float v = e == 0 ? std::ldexp(float(m), -24) : std::ldexp(float(m + 1024), e - 25);
  return (h & 0x8000) ? -v : v;
}
}  // namespace

// D295: the world's light probe. Every eighth frame the clouds' own shader draws 8 x 8 texels with world_light.w set
// (kCloudPS: each a place on the sea round the eye, 500 m apart, and what the clouds let through to it of the direct
// light and from overhead), copied out and read four frames later (as ProbeCloudAtEye's pixel); weighed by a Gaussian
// of 1.2 km round the eye and followed over about a second and a half into g_world_sun and g_world_open.
void Sky::ProbeWorldLight(IDeviceContext* context, const SkyConstantBlock& k) {
  static const bool off = WorldLightOff();
  if (off) return;
  if (!light_probe_[0]) {
    TextureDesc d;
    d.Name = "NativeXRenderer the world's light probe";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 8, d.Format = TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(d, nullptr, &light_probe_[0]);
    device_->CreateTexture(d, nullptr, &light_probe_[1]);
    d.Name = "NativeXRenderer the world's light probe, read";
    d.BindFlags = BIND_NONE, d.Usage = USAGE_STAGING, d.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(d, nullptr, &light_probe_read_);
  }
  if (!light_probe_[0] || !light_probe_[1] || !light_probe_read_) return;
  if (light_probe_wait_ > 0) {
    if (--light_probe_wait_ > 0) return;
    MappedTextureSubresource mapped;
    context->MapTextureSubresource(light_probe_read_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (!mapped.pData) {
      light_probe_wait_ = 1;  // (not there yet: the next frame)
      return;
    }
    double sun = 0.0, open = 0.0, all = 0.0;
    bool plain = true;
    for (int y = 0; y < 8; ++y) {
      const uint16_t* row = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.Stride);
      for (int x = 0; x < 8; ++x) {
        const float a = HalfToFloat(row[x * 4]), b = HalfToFloat(row[x * 4 + 1]);
        plain = plain && a >= 0.0f && b >= 0.0f;
        const double dx = (x - 3.5) * 500.0, dz = (y - 3.5) * 500.0;
        const double w = std::exp(-(dx * dx + dz * dz) / (2.0 * 1200.0 * 1200.0));
        sun += w * std::min(a, 1.0f), open += w * std::min(b, 1.0f), all += w;
      }
    }
    context->UnmapTextureSubresource(light_probe_read_, 0, 0);
    if (!plain || !(all > 0.0)) return;
    const auto now = std::chrono::steady_clock::now();
    const bool first = !light_probe_at_.time_since_epoch().count() ||
                       WorldNow() - g_world_at.load(std::memory_order_relaxed) > 2.0;
    double dt = first ? 0.0 : std::chrono::duration<double>(now - light_probe_at_).count();
    light_probe_at_ = now;
    g_world_sun.store(Follow(g_world_sun.load(std::memory_order_relaxed), float(sun / all), dt, first), std::memory_order_relaxed);
    g_world_open.store(Follow(g_world_open.load(std::memory_order_relaxed), float(open / all), dt, first), std::memory_order_relaxed);
    g_world_at.store(WorldNow(), std::memory_order_relaxed);
    return;
  }
  if (light_probe_frames_++ % 8 != 0) return;
  SkyConstantBlock probe = k;
  probe.world_light[3] = 1.0f;
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &probe, sizeof(probe));
  context->UnmapBuffer(constants_, MAP_WRITE);
  ITextureView* both[2] = {light_probe_[0]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
                           light_probe_[1]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET)};
  context->SetRenderTargets(2, both, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = viewport.Height = 8.0f;
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(cloud_pso_);
  context->CommitShaderResources(cloud_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  CopyTextureAttribs copy(light_probe_[0], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, light_probe_read_,
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyTexture(copy);
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  std::memcpy(data, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
  light_probe_wait_ = 4;
}

// D295: the sky's own light as drawn. Every 16th time the sky-light cube is composed, its level of 8 texels a face is
// copied out (the six faces one above the other, D916) and read four frames later: the light it gives a level surface (each texel's
// radiance times its height's cosine and solid angle, the upper half), against the same of the palette's clear sky
// (horizon to zenith by the square root of the height, as the sea's fallback had it), as it was when copied. Followed
// over about a second and a half into g_world_sky (each colour, 0.4 to 1.6). Only a cube of 16 bit floats is read (the
// view's format; none other has been seen).
void Sky::ReadSkyCubeLight(IDeviceContext* context, const SkyConstantBlock& k) {
  static const bool off = WorldLightOff();
  if (off || !sky_cube_ok_ || !sky_cube_) return;
  const TextureDesc& cd = sky_cube_->GetDesc();
  if (cd.Format != TEX_FORMAT_RGBA16_FLOAT) {
    static bool said = false;
    if (!said) {
      said = true;
      REXLOG_INFO("[native_x_renderer] sky: the world's light: the sky-light cube's format {} is not read (16 bit floats only)", int(cd.Format));
    }
    return;
  }
  const uint32_t mip = std::min<uint32_t>(3, cd.MipLevels - 1), m = std::max<uint32_t>(cd.Width >> mip, 1);
  if (cube_light_read_ && cube_light_read_->GetDesc().Width != m) cube_light_read_.Release(), cube_light_wait_ = 0;
  if (!cube_light_read_) {
    TextureDesc d;
    d.Name = "NativeXRenderer sky cube's smallest level, read";
    d.Type = RESOURCE_DIM_TEX_2D;
    // D916: the faces one above the other, each a run of bytes of its own. Side by side their rows took turns, and
    // the validation layers' synchronisation check, which sees each copy as one span from its first byte to its last,
    // took the six copies for writes over each other (300 SYNC-HAZARD-WRITE-AFTER-WRITE in a Night Ops match: the
    // report's limit, which hid any real one).
    d.Width = m, d.Height = m * 6, d.Format = cd.Format;
    d.Usage = USAGE_STAGING, d.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(d, nullptr, &cube_light_read_);
    if (!cube_light_read_) return;
  }
  if (cube_light_wait_ > 0) {
    if (--cube_light_wait_ > 0) return;
    MappedTextureSubresource mapped;
    context->MapTextureSubresource(cube_light_read_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
    if (!mapped.pData) {
      cube_light_wait_ = 1;
      return;
    }
    double cube[3] = {}, pal[3] = {};
    bool plain = true;
    const float* ph = cube_light_palette_;
    const float* pz = cube_light_palette_ + 3;
    for (uint32_t fy = 0; fy < m * 6; ++fy) {
      const uint16_t* row = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mapped.pData) + size_t(fy) * mapped.Stride);
      const uint32_t f = fy / m, y = fy - f * m;
      for (uint32_t x = 0; x < m; ++x) {
        const float s = (float(x) + 0.5f) / float(m) * 2.0f - 1.0f, t = (float(y) + 0.5f) / float(m) * 2.0f - 1.0f;
        // (kCommon's CubeRay: the faces' order and turns.)
        float d[3];
        switch (f) {
          case 0: d[0] = 1.0f, d[1] = -t, d[2] = -s; break;
          case 1: d[0] = -1.0f, d[1] = -t, d[2] = s; break;
          case 2: d[0] = s, d[1] = 1.0f, d[2] = t; break;
          case 3: d[0] = s, d[1] = -1.0f, d[2] = -t; break;
          case 4: d[0] = s, d[1] = -t, d[2] = 1.0f; break;
          default: d[0] = -s, d[1] = -t, d[2] = -1.0f; break;
        }
        const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const float up = d[1] / len;
        if (up <= 0.0f) continue;
        const float q = 1.0f + s * s + t * t;
        const double w = up * (4.0 / (double(m) * m)) / (q * std::sqrt(q));
        const float h = std::sqrt(up);
        for (int c = 0; c < 3; ++c) {
          const float v = HalfToFloat(row[x * 4 + c]);
          plain = plain && v >= 0.0f;
          cube[c] += w * v;
          pal[c] += w * Lerp(ph[c], pz[c], h);
        }
      }
    }
    context->UnmapTextureSubresource(cube_light_read_, 0, 0);
    if (!plain) return;
    const auto now = std::chrono::steady_clock::now();
    const bool first = !cube_light_at_.time_since_epoch().count() ||
                       WorldNow() - g_world_sky_at.load(std::memory_order_relaxed) > 2.0;
    double dt = first ? 0.0 : std::chrono::duration<double>(now - cube_light_at_).count();
    cube_light_at_ = now;
    for (int c = 0; c < 3; ++c) {
      const float ratio = pal[c] > 1e-6 ? std::clamp(float(cube[c] / pal[c]), 0.4f, 1.6f) : 1.0f;
      g_world_sky[c].store(Follow(g_world_sky[c].load(std::memory_order_relaxed), ratio, dt, first), std::memory_order_relaxed);
    }
    g_world_sky_at.store(WorldNow(), std::memory_order_relaxed);
    return;
  }
  if (cube_light_frames_++ % 16 != 0) return;
  if (WorldLightOld()) return;  // (the A/B's "before" turn: its sky is the old one's; not read)
  for (uint32_t f = 0; f < 6; ++f) {
    CopyTextureAttribs copy(sky_cube_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cube_light_read_,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    copy.SrcMipLevel = mip, copy.SrcSlice = f;
    copy.DstY = f * m;
    context->CopyTexture(copy);
  }
  for (int c = 0; c < 3; ++c)
    cube_light_palette_[c] = clear_palette_[c] * k.view[2], cube_light_palette_[3 + c] = clear_palette_[3 + c] * k.view[2];
  cube_light_wait_ = 4;
}

void Sky::ReadSea(IDeviceContext* context) {
  MappedTextureSubresource mapped;
  context->MapTextureSubresource(sea_staging_, 0, 0, MAP_READ, MAP_FLAG_DO_NOT_WAIT, nullptr, mapped);
  static int said = 0;
  if (!mapped.pData) {
    if (said++ < 3) REXLOG_INFO("[native_x_renderer] sky: the sea's heights could not be read");
    return;
  }
  std::vector<float> seen;
  for (uint32_t y = 0; y < 18; ++y) {
    const float* row = reinterpret_cast<const float*>(static_cast<const uint8_t*>(mapped.pData) + y * mapped.Stride);
    if (y == 17 && row[31] > 1.5e9f) {
      const bool was_open = eye_open_;
      eye_open_ = row[31] < 2.5e9f;
      NoteEyeCovered(!eye_open_);  // (the weather's sounds: rain muffled under cover)
      if (eye_open_ != was_open)  // D304 (the eye's cover, for the tests)
        REXLOG_INFO("[native_x_renderer] sky: the eye {} (the lens's water {:.2f})", eye_open_ ? "in the open" : "under cover",
                    lens_wet_);
    }
    for (uint32_t x = 0; x < 32; ++x)
      if (std::isfinite(row[x]) && row[x] < 1e8f) seen.push_back(row[x]);
  }
  context->UnmapTextureSubresource(sea_staging_, 0, 0);
  // D242: the level's own water height (its water mesh, read when the level loads) when it is known: the lowest flat
  // ground in sight was the sea only where the sea is in sight (Wake Island's flag C: 233.4 m, the airfield, for a sea
  // at 213.7), and on Iwo Jima 4.4 m for the game's water drawn at 5.3, which kept the horizon's fade off the sea.
  if (const double water = REXCVAR_GET(native_x_renderer_water_level); water > -10000.0) {
    if (!sea_known_ || std::abs(float(water) - sea_) > 0.01f)
      REXLOG_INFO("[native_x_renderer] sky: the sea's height is the level's water, {:.2f} m (D242)", water);
    sea_ = float(water), sea_known_ = true;
    return;
  }
  std::sort(seen.begin(), seen.end());
  if (seen.size() < 40) return;
  const float low = seen[seen.size() / 20], more = seen[seen.size() / 5];
  if (more - low > 1.0f) return;
  sea_seen_.push_back(low);
  if (sea_seen_.size() > 240) sea_seen_.pop_front();
  const float sea = *std::min_element(sea_seen_.begin(), sea_seen_.end());
  if (!sea_known_ || std::abs(sea - sea_) > 0.5f)
    REXLOG_INFO("[native_x_renderer] sky: the sea's height taken as {:.1f} (the lowest flat ground in sight now {:.1f})", sea, low);
  sea_ = sea, sea_known_ = true;
}

// NXR_RAIN_TRACE=1 (tests): how fast the rain's streaks fall past the eye in each fog pass, worked out as kFogPS does,
// both ways: as now (the rain's own clock, rain.z, its speed of 8 to 11 m/s alone) and as before 0.4.8.6 (the world's
// clock, eye.w, plus the eye's own speed along the way the rain falls). A line a second with each way's clock steps
// and the slowest and the fastest drops' fall (m/s, above 0: down); the passes where the slowest went up or all but
// stood (under 1 m/s) are counted, and the first ones logged as they come.
static void TraceRain(const SkyConstantBlock& k) {
  static const bool on = [] {
    const char* v = std::getenv("NXR_RAIN_TRACE");
    return v && *v == '1';
  }();
  if (!on) return;
  struct Way {
    int up = 0, held = 0;
    double step_min = 1e9, step_max = -1e9, slow_min = 1e9, fast_max = -1e9;
  };
  static Way ways[2];  // 0 now, 1 before
  static int passes = 0, told = 0;
  static double eye_min = 1e9, eye_max = -1e9;
  static bool have = false;
  static double last_t[2] = {}, last_along = 0.0;
  static auto said = std::chrono::steady_clock::now();
  static auto last_at = said;
  const auto now = std::chrono::steady_clock::now();
  const double lean = k.rain[0];
  float way_x = 0.0f, way_z = 0.0f;
  MatchWindWay(way_x, way_z);  // (D300)
  const double wx = way_x * lean, wz = way_z * lean;
  const double norm = std::sqrt(wx * wx + 1.0 + wz * wz);
  const double along = (-wx * k.eye_world[0] + k.eye_world[1] - wz * k.eye_world[2]) / norm;
  const double t[2] = {k.rain[2], k.eye[3]};
  const double wall = std::chrono::duration<double>(now - last_at).count();
  if (have && wall > 1e-4) {  // (a second pass in the same frame moves nothing)
    ++passes;
    const double eye_speed = (along - last_along) / wall;
    eye_min = std::min(eye_min, eye_speed), eye_max = std::max(eye_max, eye_speed);
    for (int w = 0; w < 2; ++w) {
      double dt = t[w] - last_t[w];
      if (dt < -1800.0) dt += 3600.0;  // the clocks' hourly wrap
      const double d_along = w == 1 ? along - last_along : 0.0;
      const double slow = (d_along + dt * 8.0) / wall, fast = (d_along + dt * 11.0) / wall;
      Way& s = ways[w];
      s.step_min = std::min(s.step_min, dt), s.step_max = std::max(s.step_max, dt);
      s.slow_min = std::min(s.slow_min, slow), s.fast_max = std::max(s.fast_max, fast);
      if (slow < 0.0) ++s.up;
      else if (slow < 1.0) ++s.held;
      if (w == 1) {  // NXR_FRAME_DUMP's "rain" start: the old way's streaks going up for a second and a half
        static int up_run = 0;
        up_run = slow < 0.0 ? up_run + 1 : 0;
        if (up_run == 90 && !g_frame_dump_now.exchange(true))
          REXLOG_INFO("[native_x_renderer] rain trace: the streaks as before would have gone up for 90 passes in a "
                      "row: a frame dump starts now (if NXR_FRAME_DUMP says rain)");
      }
      if (slow < 1.0 && told < 60) {
        ++told;
        REXLOG_INFO("[native_x_renderer] rain trace: {}: the slowest streak {} this pass ({:+.2f} m/s, the fastest "
                    "{:+.2f}): its clock {:+.4f} s in {:.4f} s, the eye {:+.2f} m/s along the rain's way (lean {:.2f})",
                    w == 0 ? "now" : "before", slow < 0.0 ? "went UP" : "all but stood still", slow, fast, dt, wall,
                    eye_speed, lean);
      }
    }
  }
  have = true, last_t[0] = t[0], last_t[1] = t[1], last_along = along, last_at = now;
  if (std::chrono::duration<double>(now - said).count() >= 1.0 && passes) {
    REXLOG_INFO("[native_x_renderer] rain trace: {} passes, the eye {:+.2f} to {:+.2f} m/s along the rain's way (lean "
                "{:.2f}, the rain here {:.2f}, eye {:.0f} {:.0f} {:.0f}); now: clock steps {:.4f} to {:.4f} s, the "
                "streaks fall {:+.2f} to {:+.2f} m/s, up in {}, held in {}; before: clock steps {:.4f} to {:.4f} s, "
                "they fell {:+.2f} to {:+.2f} m/s, up in {}, held in {}",
                passes, eye_min, eye_max, lean, k.fog_b[3], k.eye_world[0], k.eye_world[1], k.eye_world[2],
                ways[0].step_min, ways[0].step_max, ways[0].slow_min, ways[0].fast_max, ways[0].up, ways[0].held,
                ways[1].step_min, ways[1].step_max, ways[1].slow_min, ways[1].fast_max, ways[1].up, ways[1].held);
    ways[0] = ways[1] = Way{};
    passes = 0, eye_min = 1e9, eye_max = -1e9;
    said = now;
  }
}

bool Sky::Fog(IDeviceContext* context, const Inputs& in) {
  const bool clouds_over = clouds_over_;  // D221
  clouds_over_ = false;
  if (!in.color || !in.depth_srv || !in.width || !in.height || !Ready()) return false;
  const TextureDesc& color = in.color->GetDesc();
  SamplerDesc repeat, point;
  repeat.MinFilter = repeat.MagFilter = repeat.MipFilter = FILTER_TYPE_LINEAR;
  repeat.AddressU = repeat.AddressV = repeat.AddressW = TEXTURE_ADDRESS_WRAP;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  // (By value: D623's fog variants are made with it on a worker thread.)
  auto pipeline = [this, repeat, point](const char* name, IShader* ps, TEXTURE_FORMAT format, bool blend, RefCntAutoPtr<IPipelineState>& pso,
                                       RefCntAutoPtr<IShaderResourceBinding>& srb, bool snow_targets = false) {
    SamplerDesc clamp_linear;
    clamp_linear.MinFilter = clamp_linear.MagFilter = clamp_linear.MipFilter = FILTER_TYPE_LINEAR;
    clamp_linear.AddressU = clamp_linear.AddressV = clamp_linear.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                       {SHADER_TYPE_PIXEL, "depthTex", point},
                                       {SHADER_TYPE_PIXEL, "coverTex", point},
                                       {SHADER_TYPE_PIXEL, "sceneTex", clamp_linear},
                                       {SHADER_TYPE_PIXEL, "seaMaskTex", point},
                                       {SHADER_TYPE_PIXEL, "seaAfterTex", point},
                                       {SHADER_TYPE_PIXEL, "seaFloorTex", point},
                                       {SHADER_TYPE_PIXEL, "shapeTex", repeat},   // D214
                                       {SHADER_TYPE_PIXEL, "detailTex", repeat},
                                       {SHADER_TYPE_PIXEL, "overCloudTex", clamp_linear},  // D221
                                       {SHADER_TYPE_PIXEL, "overWhereTex", clamp_linear},
                                       {SHADER_TYPE_PIXEL, "stormCloudTex", clamp_linear},  // D229
                                       {SHADER_TYPE_PIXEL, "stormConvTex", clamp_linear},
                                       {SHADER_TYPE_PIXEL, "groundTex", clamp_linear},  // D231
                                       {SHADER_TYPE_PIXEL, "worldDepthTex", point},  // D267, fourth step
                                       {SHADER_TYPE_PIXEL, "heightTex", point},
                                       // Past the first 16: patch 0012's fallback sampler,
                                       // linear and clamped as they ask (planar's depth aside).
                                       {SHADER_TYPE_PIXEL, "groundAmountTex", clamp_linear},  // D267
                                       {SHADER_TYPE_PIXEL, "cloudMassTex", clamp_linear},  // D232
                                       {SHADER_TYPE_PIXEL, "planarTex", clamp_linear},  // D252
                                       {SHADER_TYPE_PIXEL, "planarDepthTex", point}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = name;
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = format;
    if (snow_targets)  // D637: the lying snow's own pass: its two targets (kSnowOutFormat), nothing blended
      info.GraphicsPipeline.NumRenderTargets = 2, info.GraphicsPipeline.RTVFormats[0] = info.GraphicsPipeline.RTVFormats[1] = kSnowOutFormat;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    if (blend && !snow_targets) {  // the fog's light added, what is there kept by what shows through; its alpha left alone
      auto& rt = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
      rt.BlendEnable = True;
      rt.SrcBlend = BLEND_FACTOR_ONE, rt.DestBlend = BLEND_FACTOR_SRC_ALPHA, rt.BlendOp = BLEND_OPERATION_ADD;
      rt.SrcBlendAlpha = BLEND_FACTOR_ZERO, rt.DestBlendAlpha = BLEND_FACTOR_ONE, rt.BlendOpAlpha = BLEND_OPERATION_ADD;
    }
    info.pVS = vs_;
    info.pPS = ps;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    // 0.4.8.4: back to 0.4.8.2's 16 (the black textures of 0.4.8.3, planar for everyone). 4931cf39 gave the list's own
    // length (D252's two planar samplers, which patch 0012's fallback stands in for); bring that back with planar.
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 16;
    device_->CreateGraphicsPipelineState(info, &pso);
    if (pso) pso->CreateShaderResourceBinding(&srb, true);
  };
  if (!no_cover_) {  // what the cover's place holds without a shadow map: three layers of nothing
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky no cover";
    desc.Type = RESOURCE_DIM_TEX_2D_ARRAY;
    desc.Width = desc.Height = 1;
    desc.ArraySize = 3;
    desc.Format = TEX_FORMAT_R32_FLOAT;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    const float far_away = 1e9f;
    TextureSubResData layers[3];
    for (auto& l : layers) l.pData = &far_away, l.Stride = 4;
    TextureData data(layers, 3);
    device_->CreateTexture(desc, &data, &no_cover_);
    if (!no_cover_) return false;
  }
  if (!no_scene_) {  // D190: the scene's place before it is copied: one black texel
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky no scene";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = desc.Height = 1;
    desc.Format = TEX_FORMAT_RGBA8_UNORM;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    const uint32_t black = 0;
    TextureSubResData texel{&black, 4};
    TextureData data(&texel, 1);
    device_->CreateTexture(desc, &data, &no_scene_);
  }
  if (!fog_pso_ || fog_format_ != color.Format) {
    fog_variants_.clear();  // D623 (for the format they were made for)
    fog_pso_.Release(), fog_srb_.Release();
    pipeline("NativeXRenderer sky fog", fog_ps_, color.Format, true, fog_pso_, fog_srb_);
    fog_ref_pso_.Release(), fog_ref_srb_.Release();
    if (fog_ref_ps_) pipeline("NativeXRenderer sky fog (reference)", fog_ref_ps_, color.Format, true, fog_ref_pso_, fog_ref_srb_);
    fog_format_ = color.Format;
  }
  if (!sea_pso_) {
    pipeline("NativeXRenderer sky sea", sea_ps_, TEX_FORMAT_R32_FLOAT, false, sea_pso_, sea_srb_);
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky sea heights";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = 32, desc.Height = 18;
    desc.Format = TEX_FORMAT_R32_FLOAT;
    desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(desc, nullptr, &sea_target_);
    desc.Name = "NativeXRenderer sky sea heights, read";
    desc.BindFlags = BIND_NONE;
    desc.Usage = USAGE_STAGING;
    desc.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateTexture(desc, nullptr, &sea_staging_);
  }
  if (!fog_srb_ || !sea_srb_ || !sea_target_ || !sea_staging_) {
    REXLOG_ERROR("[native_x_renderer] sky: no fog pipeline (the view's format {})", int(color.Format));
    failed_ = true;
    return false;
  }
  DryForNewRound(in);  // D221
  SkyConstantBlock k{};
  Fill(in, k);
  k.bolt[3] = (in.old_rain_order ? 4.0f : 0.0f) + float(in.fog_parts_off);  // BF_FOG_AB, BF_FOG_PARTS (tests)
  if (!HorizonHaze() && (in.fog_parts_off & 128) == 0) k.bolt[3] += 128.0f;  // D238 off
  if (in.curtains_off && (int(k.bolt[3] + 0.5f) & 16) == 0) k.bolt[3] += 16.0f;  // D639: no far shafts (curtains)
  if (in.checker_clouds) k.bolt[3] += 8192.0f;  // Fast clouds: the rain shafts' march halved too (ally-0486)
  if (in.wet_gloss) k.bolt[3] += 1024.0f;  // D433: the wet ground's gloss
  if (in.particles_drawn & 1) k.bolt[3] += 2048.0f;   // D434: the near rain drawn as particles
  if (in.particles_drawn & 2) k.bolt[3] += 4096.0f;   // D437: the near snow drawn as particles
  if (in.wall_runoff) k.bolt[3] += 32768.0f;          // D436: the walls' run-off
  if (in.snow_buildup) k.bolt[3] += 65536.0f;         // D438: the snow's build-up
  if (in.smooth_ground) k.bolt[3] += 262144.0f;     // D442: the ground's maps read smoothly
  if (in.soft_cover) k.bolt[3] += 524288.0f;        // D445: the cover's edges soft on walls and under the snow
  if (in.surface_mask) {                             // D447 to D450: what reads the surface weather's mask
    if (in.grass_neutral) k.bolt[3] += 1048576.0f;
    if (in.grass_match) k.bolt[3] += 2097152.0f;
    if (in.foliage_dust) k.bolt[3] += 4194304.0f;
    if (in.snow_roads) k.bolt[3] += 8388608.0f;
  }
  if (in.rain_rings) k.bolt[3] += 131072.0f;          // D435: the rain's rings on wet ground
  if (planar && planar_depth) {  // D252
    k.bolt[3] += 256.0f;
    static const bool shown = [] {
      const char* v = std::getenv("NXR_PLANAR_DEBUG");
      return v && *v && *v != '0';
    }();
    if (shown) k.bolt[3] += 512.0f;
  }
  // D221: 2 when the clouds were laid over the view this frame (their textures bound below).
  // (D229: laid this frame, the textures it laid still the clouds' own.)
  ITexture* over_c = nullptr;
  ITexture* over_w = nullptr;
  if (clouds_over && clouds_over_frame_ == frames_ && over_laid_ >= 0) {  // D2213b
    if (over_copied_) over_c = over_tex_[0], over_w = over_tex_[1];
    else over_c = history_[over_laid_], over_w = where_history_[over_laid_];
  }
  const bool over_known = over_c && over_w;
  if (k.layers[2] > 0.5f && over_known) k.layers[2] = 2.0f;
  {
    // D222 and the other extensions' part of the fog pass's constants (layout plan step 7): the night rooms
    // (night_rooms.cpp).
    ws::FillContext ctx = ExtensionContext(in, k.eye_world[3], 0.0f);
    ctx.pass = fog_frames_;
    ws::Extensions().Fill(ws::FillPoint::kFogPass, ctx, &k, sizeof(k));
  }
  // D278: the clouds' shadow map as the clouds' pass last drew it (within the last half second: not a stale one when
  // the clouds are not drawn), for the ground's shade and the shafts.
  // (D289: the soft copy of it, unless NXR_SKY_DEFINES=OLD_SHADOW_EDGE: none read if it could not be made.)
  static const bool old_edge = SkyDefined("OLD_SHADOW_EDGE");
  if (cloud_shadow_drawn_ && (old_edge || cloud_shadow_soft_ok_) &&
      std::chrono::steady_clock::now() - cloud_shadow_time_ < std::chrono::milliseconds(500)) {
    k.shadow_map[0] = cloud_shadow_at_[0], k.shadow_map[1] = cloud_shadow_at_[1];
    k.shadow_map[2] = kCloudShadowAcross, k.shadow_map[3] = 1.0f;
  }
  {
    // 0.4.8.6: the rain's own clock (rain.z, the streaks', rings' and splashes'). The world's clock (in.seconds) is the
    // server's, eased toward each of its answers and set anew when it is more than five seconds off (renderer.cpp
    // World), which in a full storm happens every 10 to 11 seconds (the forming clock runs up to three times the
    // host's rate there, storm::RateFactor; NXR_RAIN_TRACE, runs rain_b1 and rain_b2): each set jumped every drop
    // back by up to a hundredth of a second. This one is only ever this game's own time going on, a
    // thirtieth of a second a pass at the most: across a hitch the rain goes on where it was, and in a frame rate
    // under 30 it falls a little slower instead of a step a frame long enough to be seen going the wrong way (the
    // streaks repeat every 0.8 to 2.5 m along their columns).
    const auto now = std::chrono::steady_clock::now();
    precip_step_ = 0.0;  // (D305: this pass's step, for Sky::PrecipClocks)
    if (rain_clock_at_.time_since_epoch().count()) {
      const double step = std::chrono::duration<double>(now - rain_clock_at_).count();
      if (step > 0.0) rain_clock_ += precip_step_ = std::min(step, 1.0 / 30.0);
    } else {
      rain_clock_ = RainClockStart();  // D303: NXR_RAIN_CLOCK_AT (tests), the clock as after a long session
    }
    rain_clock_at_ = now;
    if (!(rain_clock_ >= 0.0 && rain_clock_ < 3600.0))
      rain_clock_ = std::isfinite(rain_clock_) && rain_clock_ > 0.0 ? std::fmod(rain_clock_, 3600.0) : 0.0;
    k.rain[2] = float(rain_clock_);
    static const bool old_rain = [] {  // NXR_RAIN_OLD=1 (tests): the streaks as before 0.4.8.6, for comparisons
      const char* v = std::getenv("NXR_RAIN_OLD");
      return v && *v == '1';
    }();
    k.rain[3] = old_rain ? 1.0f : 0.0f;
  }
  TraceRain(k);
  PrepareRainMap(context, in, k);  // D298 (before the lens's: the rain here, fog_b.w, from the map)
  PrepareWindMap(context, in, k);  // D299
  PrecipClocks(in, k);             // D305 (after the rain map's, the snow's and the wind's: the rain here, the wind here)
  k.precip_b[1] = std::clamp(in.grass_white, 0.0f, 1.0f);  // D447, D448: the grass's white now (after PrecipClocks)
  // D446: the particles' clock (their p_eye.w, the same world.cloud_seconds) for the drops' rings, and whether to draw them.
  k.precip_b[2] = float(std::fmod(std::max(in.seconds, 0.0), 4096.0));
  k.precip_b[3] = in.impact_rings && in.ring_cells ? 1.0f : 0.0f;
  k.precip_c[0] = (in.wall_beads && puddles_.Lens(0) ? 1.0f : 0.0f) + (in.roads_smooth ? 2.0f : 0.0f) +
                   (lens_sparse_ ? 4.0f : 0.0f) + (in.opening_runoff ? 8.0f : 0.0f) +
                   (in.runoff_keep_out ? 16.0f : 0.0f) + (in.kit_only ? 32.0f : 0.0f) +
                   (in.puddle_ground_only ? 64.0f : 0.0f) +
                   (in.darken_only_cloth ? 128.0f : 0.0f) +
                   (in.snow_kit_textures && puddles_.SnowNormal(0) ? 256.0f : 0.0f) +
                   (in.snow_shelter_soft ? 512.0f : 0.0f) + (in.snow_brighter ? 1024.0f : 0.0f) +
                   (in.snow_even ? 2048.0f : 0.0f) + (in.snow_march ? 4096.0f : 0.0f) +
                   (in.snow_off_vehicles && in.surface_mask ? 8192.0f : 0.0f) +
                   (in.snow_tops_soft ? 16384.0f : 0.0f) +
                   (in.grass_blades && in.surface_mask ? 32768.0f : 0.0f) +
                   (in.grass_lift ? 131072.0f : 0.0f) + (in.ground_haze ? 262144.0f : 0.0f) +
                   (in.snow_one_look ? 65536.0f : 0.0f) +
                   (in.snow_deck_light && in.surface_mask ? 1048576.0f : 0.0f) +  // D642
                   (in.snow_edges_soft ? 2097152.0f : 0.0f) + (in.snow_open_above ? 4194304.0f : 0.0f) +  // D646, D647
                   (in.ground_haze && in.ground_haze_white ? 524288.0f : 0.0f);  // D543, D538, D534, D535, D526; D453, D456, D458, D467, D475, D479, D481, D485, D494, D498, D499, D500, D501, D504, D508 (after PrecipClocks)
  BlockerConstants(in, k);         // D304 (after the rain map's and the snow's: the rain here, the snow's share)
  PrepareSnowShelter(in, k);       // D495 (after the blocker map's constants: it reads the map as the fog pass does)
  PrepareWindFog(in, k);           // D503 (likewise)
  {
    // D501: the snow's trail field: made once snow may lie, moved with the eye, its prints stamped and faded; the fog
    // pass marches through it only while a print is in it (snow_f.w 0 otherwise: no cost on untouched snow).
    std::fill(k.snow_f, k.snow_f + 4, 0.0f);
    if (in.snow_march && k.snow_b[2] > 0.5f && trail_.Init(device_, trail_cs_)) {
      trail_.Update(context, in.eye, SnowFallingHere(), k.snow_b[2] > 0.5f);
      if (trail_.Touched()) {
        const auto place = trail_.Place();
        std::copy(place.begin(), place.end(), k.snow_f);
      }
    }
  }
  {
    // How wet the lens is: it builds up in two seconds of rain on the eye, and dries in four under cover or once
    // the rain stops.
    const auto now = std::chrono::steady_clock::now();
    const float dt = lens_at_.time_since_epoch().count() ? std::min(std::chrono::duration<float>(now - lens_at_).count(), 0.25f) : 0.0f;
    lens_at_ = now;
    // (D302: the rain's share of what falls: snow leaves no running drops on the lens and does not wet what is held.)
    lens_rain_ = k.fog_b[3] * (1.0f - snow_share_now_);
    lens_seconds_ = in.seconds;
    const float aim = eye_open_ ? lens_rain_ : 0.0f;
    // D189: a strong storm's blurred edges (the user, 17 Nov 2026: "a minor screen wobble/lean and slight vignette blur
    // on edges of player camera that sells the effect of a strong storm"): from 80% of the weather and a fresh wind up.
    // D515 (the user, 14 Dec 2026: "the camera shake from atmospherekit is intended to also replace our old camera shake
    // during storm, but following the atmospherekit measured states and values. no 1st-person camera shake for tanks
    // though", and "no camera shake for 3rd-person cameras"): the shake is the reference data's (AtmosphereKit
    // docs/runtime.md section 13), shared by every storm that blows (rain, snow, dust): amount = max(0, (W - 8) / 2) x
    // exposure x 1.5 (the measured level's scale), W the wind on its 0 to 10 scale ((speed - 0.5) / 1.6, the speed in
    // m/s where the eye is, with its gusts), exposure 1 - shelter (faded over 0.55 s, so it tapers under a roof). Only
    // in the soldier's own first-person view on foot: none in any vehicle (a tank's first-person view included; the
    // jeeps', boats' and planes' were not measured), none in a third-person camera (a vehicle's chase camera, the kill
    // camera, the deploy screen's and the spectator's). D193's jitter and its 80% weather threshold are gone; the edges
    // keep D189's rule under native_x_renderer_storm_sway.
    {
      const float storm = Smooth(0.8f, 1.0f, in.weather) * Smooth(0.35f, 1.0f, in.wind);
      const float wind01 = std::isfinite(in.wind) ? std::clamp(in.wind, 0.0f, 1.0f) : 0.0f;
      const float here = wind_here_now_ ? std::sqrt(wind_here_[0] * wind_here_[0] + wind_here_[1] * wind_here_[1]) : 1.0f;
      const float w10 = ((1.0f + 19.0f * wind01) * (std::isfinite(here) ? here : 1.0f) - 0.5f) / 1.6f;
      shake_exposure_ += std::clamp((eye_open_ ? 1.0f : 0.0f) - shake_exposure_, -dt / 0.55f, dt / 0.55f);
      const bool first_person_on_foot = g_eye_on_foot.load(std::memory_order_relaxed) &&
                                        g_eye_in_world.load(std::memory_order_relaxed);
      const float amount = g_wind_shake.load(std::memory_order_relaxed) && first_person_on_foot
                               ? std::max(0.0f, (w10 - 8.0f) / 2.0f) * shake_exposure_ * 1.5f
                               : 0.0f;
      // (Eased over a quarter second, so a step into a vehicle or out of the world does not jump the picture.)
      sway_ += std::clamp(amount - sway_, -dt / 0.25f, dt / 0.25f);
      // D194: the blurred edges in the open whether on foot or in a vehicle; none under a roof.
      const float edge_aim = g_storm_sway.load(std::memory_order_relaxed) && eye_open_ ? storm : 0.0f;
      edge_ += std::clamp(edge_aim - edge_, -dt / 0.5f, dt / 2.0f);
      static bool shaking = false;
      WatchShove(in);  // D222
      if ((sway_ > 0.5f) != shaking) {
        shaking = !shaking;
        REXLOG_INFO("[native_x_renderer] sky: the wind's shake {} (D515: amount {:.2f}, the wind {:.1f} of 10; on foot {}, "
                    "in the open {})", shaking ? "on" : "off", amount, w10, g_eye_on_foot.load(std::memory_order_relaxed),
                    eye_open_);
      }
    }
    lens_wet_ = aim > lens_wet_ ? std::min(aim, lens_wet_ + dt / 2.0f) : std::max(aim, lens_wet_ - dt / 4.0f);
    // D451: how much the lens faces into the rain (AtmosphereKit's measured rule, the rain from overhead): toward
    // ((dot(up, forward) + 1) / 2)^2 under the open sky (0 under cover), rising at 3 a second, clearing at 0.035 (some
    // 28 s); the runs toward clamp(exposure x 5 x (1 - |forward's up|)), at 0.6 a second.
    {
      const float* f = in.forward[2];
      const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
      const float fy = fl > 1e-6f ? std::clamp(f[1] / fl, -1.0f, 1.0f) : 0.0f;
      const float face = eye_open_ ? (fy + 1.0f) * 0.5f * (fy + 1.0f) * 0.5f : 0.0f;
      lens_exposure_ += std::clamp(face - lens_exposure_, -dt * 0.035f, dt * 3.0f);
      const float drips_aim = std::clamp(lens_exposure_ * 5.0f * (1.0f - std::abs(fy)), 0.0f, 1.0f);
      lens_drips_ += std::clamp(drips_aim - lens_drips_, -dt * 0.6f, dt * 0.6f);
    }
    // D452: frost on the lens (AtmosphereKit's measured rule, its snow on a 0 to 10 scale): toward clamp((snow - 1) / 4)
    // of the snow falling on the eye, none under cover; it forms over 8 s and clears over 12.
    {
      const float snow10 = 10.0f * k.fog_b[3] * snow_share_now_;
      float frost_aim = lens_frost_on_ && eye_open_ ? std::clamp((snow10 - 1.0f) / 4.0f, 0.0f, 1.0f) : 0.0f;
      // D455 (the owner: "The edges of the screen being frosted during a full snow storm/blizzard would look nice"):
      // only in heavy snow, from 45% of the snow falling on the eye to all of it at 85%, and more in wind (55% of it
      // with none, all from 80% of the wind up): none in light snow, its full in a blizzard.
      if (frost_layer_ && frost_aim > 0.0f) {
        const float wind = std::isfinite(in.wind) ? std::clamp(in.wind, 0.0f, 1.0f) : 0.0f;
        frost_aim = Smooth(0.45f, 0.85f, snow10 / 10.0f) * (0.55f + 0.45f * Smooth(0.2f, 0.8f, wind));
      }
      frost_ = std::clamp(frost_ + std::clamp(frost_aim - frost_, -dt / 12.0f, dt / 8.0f), 0.0f, 1.0f);
      if (!lens_frost_on_) frost_ = 0.0f;
    }
    // (While it gets wetter the drops come one by one; drying, all there are fade together.)
    if (lens_wet_ >= lens_peak_ || lens_wet_ <= 0.0f || (aim > 0.0f && lens_wet_ == aim)) lens_peak_ = lens_wet_;
    // Water splashed on it (sky.h): by the eye's height over the sea and how fast it moves along the ground.
    splash_wet_ = std::max(0.0f, splash_wet_ - dt / splash_dry_);
    if (splash_wet_ <= 0.0f) splash_peak_ = 0.0f;
    // Only the player's own eye, alive in the world, and not on the frames round a cut of the camera (the user, 22 Nov
    // 2026: "Why does it show the water splash on screen and wetness on gun when you die to respawn": the camera of
    // a death, of the deploy screen or of a change of team is not an eye in the sea, wherever it is put). The view
    // must have been the player's for three quarters of a second, and not have jumped (3 m in a frame, or 80 m/s).
    static float steady = 0.0f;
    {
      const float jx = in.eye[0] - last_eye_[0], jy = in.eye[1] - last_eye_[1], jz = in.eye[2] - last_eye_[2];
      const float jump = last_eye_valid_ ? std::sqrt(jx * jx + jy * jy + jz * jz) : 1e9f;
      const bool cut = jump > std::max(3.0f, 80.0f * dt);
      steady = g_eye_in_world.load(std::memory_order_relaxed) && !cut ? steady + dt : 0.0f;
      if (sea_known_ && steady < 0.75f && in.eye[1] - sea_ < 0.3f && in.eye[1] - sea_ > -30.0f) {
        static auto said_at = std::chrono::steady_clock::now() - std::chrono::seconds(60);
        if (std::chrono::steady_clock::now() - said_at > std::chrono::seconds(2)) {
          said_at = std::chrono::steady_clock::now();
          REXLOG_INFO("[native_x_renderer] sky: no splash from a camera that is not the player's eye in the world (in the world {}, "
                      "moved {:.1f} m this frame, {:.1f} m over the sea)",
                      g_eye_in_world.load(std::memory_order_relaxed), std::min(jump, 99999.0f), in.eye[1] - sea_);
        }
      }
    }
    // NXR_SPLASH_ANY_CAMERA=1 (a developer's check): as it was, any camera's place taken for the eye's.
    static const bool any_camera = [] {
      const char* v = std::getenv("NXR_SPLASH_ANY_CAMERA");
      return v && *v == '1';
    }();
    // And on foot, only an eye that holds a weapon: run skin48_old, the splash came 1.4 s after a death on the American
    // airfield, the game still calling the player on foot and the view steady: the dying camera lies on the ground,
    // and with no sea in sight the "sea" is the lowest flat ground seen, the airfield itself.
    const double since_weapon =
        double(std::chrono::steady_clock::now().time_since_epoch().count() - g_first_person_weapon_at.load(std::memory_order_relaxed)) *
        double(std::chrono::steady_clock::period::num) / double(std::chrono::steady_clock::period::den);
    const bool living = !g_eye_on_foot.load(std::memory_order_relaxed) || since_weapon < 0.5;
    if (sea_known_ && steady >= 0.75f && !living && in.eye[1] - sea_ < 0.3f && in.eye[1] - sea_ > -30.0f) {
      static auto said_at = std::chrono::steady_clock::now() - std::chrono::seconds(60);
      if (std::chrono::steady_clock::now() - said_at > std::chrono::seconds(2)) {
        said_at = std::chrono::steady_clock::now();
        REXLOG_INFO("[native_x_renderer] sky: no splash on a view that holds no weapon ({:.1f} m over the sea at {:.1f}; a weapon was "
                    "last drawn {:.1f} s ago)",
                    in.eye[1] - sea_, sea_, std::min(since_weapon, 9999.0));
      }
    }
    if (sea_known_ && last_eye_valid_ && dt > 0.0f && ((steady >= 0.75f && living) || any_camera)) {
      const float over = in.eye[1] - sea_;
      const float dx = in.eye[0] - last_eye_[0], dz = in.eye[2] - last_eye_[2];
      const float speed = std::sqrt(dx * dx + dz * dz) / dt;
      if (over < 0.3f && over > -30.0f) {
        if (splash_wet_ < 0.9f)
          REXLOG_INFO("[native_x_renderer] sky: the sea splashes on the view ({:.1f} m over the sea at {:.1f}; in the world {}, the view "
                      "steady for {:.2f} s)",
                      over, sea_, g_eye_in_world.load(std::memory_order_relaxed), steady);
        splash_wet_ = splash_peak_ = 1.0f, splash_dry_ = 5.0f;
      } else if (over < 1.1f && speed > 1.5f && speed < 40.0f && splash_wet_ < 0.6f) {
        splash_wet_ = splash_peak_ = 0.6f, splash_dry_ = 3.0f / 0.6f;
      }
    }
    std::memcpy(last_eye_, in.eye, sizeof(last_eye_));
    last_eye_valid_ = true;
    // What is held in the hand (sky.h): wet in twelve seconds of rain, at once under the sea; dry in thirty.
    if (splash_wet_ >= 1.0f) weapon_wet_ = 1.0f;
    weapon_wet_ = aim > weapon_wet_ ? std::min(aim, weapon_wet_ + dt / 12.0f) : std::max(aim, weapon_wet_ - dt / 30.0f);
    if (weapon_wet_ >= weapon_peak_ || weapon_wet_ <= 0.0f) weapon_peak_ = weapon_wet_;
    // NXR_LENS_SPLASH=1 (a developer's check): soaked again every six seconds.
    static const bool test = [] {
      const char* v = std::getenv("NXR_LENS_SPLASH");
      return v && *v == '1';
    }();
    if (test && std::fmod(in.seconds, 6.0) < 0.1) splash_wet_ = splash_peak_ = 1.0f, splash_dry_ = 5.0f;
  }
  if (!FogWanted(in) || !PrepareFroxels(in, k)) froxel_this_ = froxel_drawn_ = false;  // D290
  PrepareGlow(in, k);  // D301
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  last_fog_.assign(reinterpret_cast<const uint8_t*>(&k), reinterpret_cast<const uint8_t*>(&k) + sizeof(k));  // D434
  ++fog_constants_made_;  // D1951
  DrawRainMap(context, in);  // D298 (made whether the fog is drawn or not: the wetness goes on)
  DrawWindMap(context, in);  // D299 (before the fog's draw reads it)
  DrawSnowShelter(context, in);  // D495 (likewise)
  auto draw = [&](ITextureView* target, uint32_t width, uint32_t height, IPipelineState* pso, IShaderResourceBinding* srb,
                  ITextureView* second = nullptr) {
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "SkyConstants")) v->Set(constants_);
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "weatherTex")) v->Set(weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "depthTex")) v->Set(in.depth_srv);
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "coverTex"))
      v->Set(in.cover ? in.cover : no_cover_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "blockTex")) {  // D304 (a black texel without one: not read then)
      ITexture* t = blocker_made_ && blocker_depth_[blocker_now_] ? blocker_depth_[blocker_now_].RawPtr() : no_scene_.RawPtr();
      if (t) v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    }
    ITextureView* targets[2] = {target, second};  // (D637: the snow pass's two)
    context->SetRenderTargets(second ? 2 : 1, targets, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(width);
    viewport.Height = float(height);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(pso);
    context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
  };
  // The sea's height: the lowest heights drawn and copied out every half second or so, read four frames later.
  if (sea_wait_ > 0) {
    if (--sea_wait_ == 0) ReadSea(context);
  } else if (fog_frames_ % 30 == 0) {
    draw(sea_target_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), 32, 18, sea_pso_, sea_srb_);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs copy(sea_target_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, sea_staging_,
                            RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(copy);
    sea_wait_ = 4;
  }
  const bool probed = sea_wait_ == 4;
  ++fog_frames_;
  // Without fog, weather or rain the pass only keeps the sea's height and the lens (D222: and lights no rooms: an
  // extension may want it drawn, night_rooms.cpp).
  if (!FogWanted(in) && !ws::Extensions().WantsPass(ws::Pass::kFog, &k, sizeof(k))) return probed;
  ITextureView* target = in.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  if (!target) return probed;
  // D190: the scene as it is, for the sea's reflection; D238: and for the sea carried on past its draws to the horizon.
  {
    const TextureDesc& cd = in.color->GetDesc();
    if (!fog_scene_ || fog_scene_->GetDesc().Width != cd.Width || fog_scene_->GetDesc().Height != cd.Height ||
        fog_scene_->GetDesc().Format != cd.Format) {
      fog_scene_.Release();
      TextureDesc copy;
      copy.Name = "NativeXRenderer sky fog, the scene for the sea's reflection";
      copy.Type = RESOURCE_DIM_TEX_2D;
      copy.Width = cd.Width, copy.Height = cd.Height;
      copy.Format = cd.Format;
      copy.BindFlags = BIND_SHADER_RESOURCE;
      device_->CreateTexture(copy, nullptr, &fog_scene_);
    }
    if (fog_scene_) {
      context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
      CopyTextureAttribs copy(in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, fog_scene_,
                              RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->CopyTexture(copy);
    }
  }
  // D301: the fog's glow, from that copy (the scene before the fog). Not made: the fog pass reads none (glow.x 0).
  if (glow_this_ && !(fog_scene_ && DrawGlow(context, in, k, fog_scene_))) {
    glow_this_ = false;
    std::fill(k.glow, k.glow + 4, 0.0f);
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "glowTex")) {  // (a black texel without it: not read then)
    ITexture* t = glow_this_ && glow_ ? glow_.RawPtr() : no_scene_.RawPtr();
    if (t) v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "seaFloorTex")) {
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (sea_floor) v->Set(sea_floor);
    else if (none) v->Set(none);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "seaAfterTex")) {
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (sea_after) v->Set(sea_after);
    else if (none) v->Set(none);
  }
  // D252: the planar reflection (a black texel without one: the pass then marches as before).
  for (const auto& [name, view] : {std::pair<const char*, ITextureView*>{"planarTex", planar},
                                   std::pair<const char*, ITextureView*>{"planarDepthTex", planar_depth}}) {
    if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, name)) {
      ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
      if (view && planar && planar_depth) v->Set(view);
      else if (none) v->Set(none);
    }
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "seaMaskTex")) {
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (sea_mask) v->Set(sea_mask);
    else if (none) v->Set(none);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "RainRings")) {  // D446 (zeros without them)
    if (!in.ring_cells && !no_rings_) {
      BufferDesc d;
      d.Name = "NativeXRenderer no rain rings";
      d.Size = 256 * 256 * 16;
      d.BindFlags = BIND_SHADER_RESOURCE;
      d.Mode = BUFFER_MODE_STRUCTURED;
      d.ElementByteStride = 16;
      d.Usage = USAGE_IMMUTABLE;
      std::vector<float> zeros(256 * 256 * 4, 0.0f);
      BufferData data(zeros.data(), d.Size);
      device_->CreateBuffer(d, &data, &no_rings_);
    }
    if (in.ring_cells) v->Set(in.ring_cells);
    else if (no_rings_) v->Set(no_rings_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "beadTex")) {  // D453 (black without it)
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (puddles_.Lens(0)) v->Set(puddles_.Lens(0));
    else if (none) v->Set(none);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "surfaceMaskTex")) {  // D447 to D450 (black without it)
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (in.surface_mask) v->Set(in.surface_mask);
    else if (none) v->Set(none);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "roadMapTex")) {  // D668 (black without it: no roads)
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    if (in.road_map) v->Set(in.road_map);
    else if (none) v->Set(none);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "sceneTex")) {
    ITexture* scene = fog_scene_ ? fog_scene_.RawPtr() : no_scene_.RawPtr();
    if (scene) v->Set(scene->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "shapeTex")) v->Set(shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));  // D214
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "detailTex")) v->Set(detail_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "stormCloudTex")) v->Set(StormCloudView(in));  // D229
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "stormConvTex")) v->Set(StormCloudView(in, true));
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "cloudShadowTex"))  // D278 (the weather map without one: not read then)
    v->Set(CloudShadowForFog()->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));  // (D289: the soft copy)
  // D290: the air's volume, drawn now for this pass (a texel of nothing without it: not read then).
  DrawFroxels(context);
  if (!froxel_none_) {
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky no froxels";
    desc.Type = RESOURCE_DIM_TEX_3D;
    desc.Width = desc.Height = desc.Depth = 1;
    desc.Format = TEX_FORMAT_RGBA16_FLOAT;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    const uint16_t nothing[4] = {0, 0, 0x3C00, 0x3C00};  // (0, 0, 1, 1 as halves: no shade, all the sun)
    TextureSubResData texel{nothing, sizeof(nothing), sizeof(nothing)};
    TextureData data(&texel, 1);
    device_->CreateTexture(desc, &data, &froxel_none_);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "froxelTex")) {
    ITexture* t = froxel_this_ && froxel_[froxel_now_] ? froxel_[froxel_now_].RawPtr() : froxel_none_.RawPtr();
    if (t) v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  // D296: the air in the world (the texel of nothing, and the scene's black texel, without it: not read then).
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "airTex")) {
    ITexture* t = froxel_this_ && air_this_ && air_volume_ ? air_volume_.RawPtr() : froxel_none_.RawPtr();
    if (t) v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "airColTex")) {
    ITexture* t = froxel_this_ && air_this_ && air_columns_ ? air_columns_.RawPtr() : no_scene_.RawPtr();
    if (t) v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  // D291: the sky-light cube (a cube of one black texel a face without it: not read then, k.sky_cube.z says so).
  if (!sky_cube_none_) {
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky no cube";
    desc.Type = RESOURCE_DIM_TEX_CUBE;
    desc.Width = desc.Height = 1;
    desc.ArraySize = 6;
    desc.Format = TEX_FORMAT_RGBA16_FLOAT;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    const uint16_t nothing[4] = {0, 0, 0, 0x3C00};
    TextureSubResData faces[6];
    for (auto& f : faces) f = TextureSubResData{nothing, sizeof(nothing), sizeof(nothing)};
    TextureData data(faces, 6);
    device_->CreateTexture(desc, &data, &sky_cube_none_);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "skyCubeTex")) {
    ITexture* t = sky_cube_ok_ && sky_cube_ ? sky_cube_.RawPtr() : sky_cube_none_.RawPtr();
    if (t) v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  // D433, D436, D438, D494, D495: the fog pass's data textures (their own samplers, linear and repeated, on their
  // views), held to WeatherSphere's shaders/texture_spec.txt (D498): one missing or not of the spec's format gets the
  // spec's neutral 1 x 1 texel (the shader leaves a 1 x 1 texture's effect out; flat normals, never a debug colour),
  // and one bound wrong is logged as an error, once.
  puddles_.Load(device_);
  for (const auto& f : kFogTextureSpec) {
    auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, f.name);
    if (!v) continue;
    const std::string_view n = f.name;
    ITextureView* t = n == "puddleNoiseTex"    ? puddles_.Noise()
                      : n == "puddleRippleTex" ? puddles_.Ripples()
                      : n == "dripTex"         ? puddles_.Drips()
                      : n == "snowScatterTex"  ? puddles_.SnowScatter()
                      : n == "snowNormalTex"   ? puddles_.SnowNormal(0)
                      : n == "snowSweptTex"    ? puddles_.SnowNormal(1)
                      : n == "snowShelterTex" && shelter_made_ && shelter_[shelter_now_]
                          ? shelter_[shelter_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)
                      : n == "snowTrailTex" ? trail_.View()  // D501
                          : nullptr;
    const TEXTURE_FORMAT got = t && t->GetTexture() ? t->GetTexture()->GetDesc().Format : TEX_FORMAT_UNKNOWN;
    // (D648's switch OLD_SHELTER_HALF makes the shelter map of halves again.)
    const bool old_half = n == "snowShelterTex" && got == TEX_FORMAT_RGBA16_FLOAT && SkyDefined("OLD_SHELTER_HALF");
    if (t && got != f.format && !old_half) {
      if (!fog_texture_warned_) REXLOG_ERROR("[native_x_renderer] D498: the fog pass's {} is format {}, the spec's (texture_spec.txt) {}: its neutral texel bound instead",
                                             f.name, int(got), int(f.format));
      fog_texture_warned_ = true;
      t = nullptr;
    }
    if (!t) t = puddles_.Neutral(f.name);
    if (!t && no_scene_) t = no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);  // (the shelter's: not read then, snow_d.w 0)
    if (t) v->Set(t);
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "windMapTex")) {  // D299 (a texel of the match's way without one)
    ITexture* t = WindMapForFog();
    if (!t) t = no_scene_.RawPtr();
    if (t) v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "rainMapTex")) {  // D298 (a texel of nothing without one)
    ITexture* t = RainMapForFog();
    if (!t) t = no_scene_.RawPtr();
    if (t) v->Set(t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "cloudMassTex"))  // D232
    v->Set(in.cloud_mass && in.cloud_mass_size > 0.0f ? in.cloud_mass : StormCloudView(in));
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "heightTex"))  // D231 (the cover's empty layers without one)
    v->Set(in.terrain && in.terrain_size > 0.0f ? in.terrain : no_cover_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "groundTex")) {  // D231 (a black texel without one)
    if (in.ground && in.ground_amount && in.ground_size > 0.0f) v->Set(in.ground);
    else if (no_scene_) v->Set(no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "worldDepthTex")) {  // D267, fourth step (0 without one)
    if (in.world_depth) v->Set(in.world_depth);
    else if (no_scene_) v->Set(no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "groundAmountTex")) {  // D267 (likewise)
    if (in.ground && in.ground_amount && in.ground_size > 0.0f) v->Set(in.ground_amount);
    else if (no_scene_) v->Set(no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  {  // D221: the clouds as laid over the view (a black texel when they were not)
    ITextureView* none = no_scene_ ? no_scene_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    ITextureView* oc = over_known ? over_c->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : none;
    ITextureView* ow = over_known ? over_w->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : none;
    if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "overCloudTex"); v && oc) v->Set(oc);
    if (auto* v = fog_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "overWhereTex"); v && ow) v->Set(ow);
  }
  // BF_FOG_CHECK=1 (tests): every 60th fog pass drawn twice from the same picture, this way and the old way (bolt.w's
  // 4: the rain's cover, the shafts' streaks and the ground fog's patches looked up for every pixel and step), the
  // two read back and compared: the pixels that differ and by how much.
  // D622: BF_FOG_CHECK=2 (with BF_FOG_CHECK_REF): drawn this way and then by the reference shader (the pass as it
  // was), the same constants and inputs, compared as floats (max and mean of each channel's difference, the pixels
  // over 1e-3 and over 1/255 of it); BF_FOG_CHECK_EVERY=<passes> (60); BF_FOG_CHECK_DIR=<folder>: the first 8 checks'
  // two pictures as raw floats (fogchk_<n>_new.f32, _ref.f32: width, height, then RGBA floats a pixel).
  static const int fog_check = [] {
    const char* v = std::getenv("BF_FOG_CHECK");
    return v && *v == '1' ? 1 : v && *v == '2' ? 2 : 0;
  }();
  static const uint64_t fog_check_every = [] {
    const char* v = std::getenv("BF_FOG_CHECK_EVERY");
    const long n = v ? std::strtol(v, nullptr, 10) : 0;
    return uint64_t(n > 0 ? n : 60);
  }();
  const TextureDesc& cd = in.color->GetDesc();
  const bool ref_mode = fog_check == 2 && fog_ref_pso_ && fog_ref_srb_;
  bool check = (fog_check == 1 || ref_mode) && (fog_check_count_++ % fog_check_every) == 0;
  if (check) {
    for (RefCntAutoPtr<ITexture>* t : {std::addressof(fog_before_), std::addressof(fog_staging_[0]), std::addressof(fog_staging_[1])}) {
      if (*t && (*t)->GetDesc().Width == cd.Width && (*t)->GetDesc().Height == cd.Height && (*t)->GetDesc().Format == cd.Format)
        continue;
      t->Release();
      TextureDesc d;
      d.Name = "NativeXRenderer fog check";
      d.Type = RESOURCE_DIM_TEX_2D;
      d.Width = cd.Width, d.Height = cd.Height, d.Format = cd.Format;
      if (t == std::addressof(fog_before_)) {
        d.BindFlags = BIND_SHADER_RESOURCE;
      } else {
        d.Usage = USAGE_STAGING, d.CPUAccessFlags = CPU_ACCESS_READ;
      }
      device_->CreateTexture(d, nullptr, &(*t));
      if (!*t) check = false;
    }
  }
  if (check) {
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs keep(in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, fog_before_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(keep);
  }
  // D622 (tests): the reference's own binding, each of this one's resources set on it by name (the constants as they are).
  auto sync_ref = [&] { CopyBindings(fog_srb_, fog_ref_srb_); };
  // D623: the pass's variant for this frame's constants (FogVariantKey), once made; the whole pass until then, with
  // NXR_FOG_VARIANTS=0, with NXR_SKY_DEFINES (a developer's: the variants would not know its switches) and in
  // BF_FOG_VARIANT_AB's other turns. Made on a worker thread, at most 32 of them (a map and its weathers make a few).
  static const bool variants_on = [] {
    const char* v = std::getenv("NXR_FOG_VARIANTS");
    const char* d = std::getenv("NXR_SKY_DEFINES");
    return !(v && *v == '0') && !(d && *d);
  }();
  // The variant for a key, made (on a worker thread) the first time it is asked for: null until it is made.
  const uint64_t flags_key = FogVariantFlagsKey(k);  // D2212
  auto variant = [&](uint32_t parts, bool snow_targets) -> FogVariant* {
    const uint64_t key = parts | flags_key;
    auto it = fog_variants_.find(key);
    if (it == fog_variants_.end()) {
      // D2212: with the flags in the key a changed setting makes new variants: at the limit, the finished ones made for
      // other flags go (one being made is kept: its future would be waited for here).
      if (fog_variants_.size() >= 32)
        for (auto e = fog_variants_.begin(); e != fog_variants_.end();)
          e = (e->first >> 32) != (flags_key >> 32) && e->second.done ? fog_variants_.erase(e) : std::next(e);
      if (fog_variants_.size() < 32) {
        FogVariant& fv = fog_variants_[key];
        fv.started = std::chrono::steady_clock::now();
        std::string src = fog_src_;
        const size_t eol = src.rfind("#version", 0) == 0 ? src.find('\n') : std::string::npos;
        if (eol != std::string::npos) {
          src.insert(eol + 1, FogVariantDefines(key));
          const TEXTURE_FORMAT format = color.Format;
          fv.making = std::async(std::launch::async, [this, pipeline, src = std::move(src), format, snow_targets] {
            std::pair<RefCntAutoPtr<IPipelineState>, RefCntAutoPtr<IShaderResourceBinding>> out;
            RefCntAutoPtr<IShader> ps = MakeShader(device_, SHADER_TYPE_PIXEL, src, "NativeXRenderer sky fog PS (variant)");
            if (ps) pipeline("NativeXRenderer sky fog (variant)", ps, format, true, out.first, out.second, snow_targets);
            return out;
          });
        } else {
          fv.done = true;  // (no #version line to put the switches after: never)
        }
      }
      return nullptr;
    }
    FogVariant& fv = it->second;
    if (!fv.done && fv.making.valid() && fv.making.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
      auto made = fv.making.get();
      fv.pso = made.first, fv.srb = made.second, fv.done = true;
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - fv.started).count();
      REXLOG_INFO("[native_x_renderer] sky: the fog pass's variant {:#x} ({}) {} in {:.0f} ms (D2213: frames drawn meanwhile "
                  "by a variant leaving out fewer parts {}, by the whole pass {}, so far)",
                  key, FogVariantNames(key), fv.pso && fv.srb ? "made" : "NOT made", ms, fog_wider_frames_, fog_whole_frames_);
    }
    return fv.pso && fv.srb ? &fv : nullptr;
  };
  IPipelineState* fog_pso = fog_pso_;
  IShaderResourceBinding* fog_srb = fog_srb_;
  FogVariant* snow_pass = nullptr;  // D637
  if (variants_on && !in.fog_full && !fog_src_.empty()) {
    if (const uint32_t key = FogVariantKey(k)) {
      FogVariant* main_v = nullptr;
      // D637: with the lying snow in this frame's variant, the snow in its own pass (kFvSnowOut) and this pass's variant
      // reading it (kFvSnowRead), once both are made; the variant as before until then.
      if (in.snow_split && !(key & kFvSnowLying)) {
        FogVariant* s = variant((key | kFvAllButSnow | kFvSnowOut) & ~kFvSnowRead, true);
        FogVariant* m = variant(key | kFvSnowLying | kFvSnowRead, false);
        if (s && m && SnowOutTargets(in.width, in.height)) snow_pass = s, main_v = m;
      }
      if (!main_v) main_v = variant(key, false);
      // D2213 (perf-ally-1219): until this frame's variant is made (seconds with a cold shader cache: after every
      // update), a finished variant that leaves out only parts this one leaves out too draws the same picture (the
      // parts it keeps are off for every pixel by the same constants, as the whole pass's are): the nearest such
      // one (the most parts left out), with the same flags, in place of the whole pass. Not the lying snow's two
      // programs (D637).
      if (!main_v) {
        int best = -1;
        for (auto& [k2, fv2] : fog_variants_) {
          const uint32_t parts2 = uint32_t(k2);
          if ((k2 >> 32) != (flags_key >> 32) || !fv2.done || !fv2.pso || !fv2.srb || (parts2 & (kFvSnowOut | kFvSnowRead)) ||
              (parts2 & ~key) != 0)
            continue;
          if (const int n = std::popcount(parts2); n > best) best = n, main_v = &fv2;
        }
        ++(main_v ? fog_wider_frames_ : fog_whole_frames_);
      }
      if (main_v) {
        CopyBindings(fog_srb_, main_v->srb);
        fog_pso = main_v->pso, fog_srb = main_v->srb;
      }
    }
  }
  if (snow_pass) {  // D637: the lying snow first, into its two targets; the pass then reads them
    CopyBindings(fog_srb_, snow_pass->srb);
    draw(snow_out_[0]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), in.width, in.height, snow_pass->pso, snow_pass->srb,
         snow_out_[1]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET));
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    if (auto* v = fog_srb->GetVariableByName(SHADER_TYPE_PIXEL, "snowOut0Tex")) v->Set(snow_out_[0]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (auto* v = fog_srb->GetVariableByName(SHADER_TYPE_PIXEL, "snowOut1Tex")) v->Set(snow_out_[1]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (!snow_split_said_) {
      snow_split_said_ = true;
      REXLOG_INFO("[native_x_renderer] sky: the lying snow drawn in its own pass (D637), {}x{}", in.width, in.height);
    }
  }
  if (in.fog_ref && fog_ref_pso_ && fog_ref_srb_ && !check) {
    sync_ref();
    draw(target, in.width, in.height, fog_ref_pso_, fog_ref_srb_);
  } else {
    draw(target, in.width, in.height, fog_pso, fog_srb);
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  if (check) {
    CopyTextureAttribs first(in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, fog_staging_[0], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(first);
    CopyTextureAttribs back(fog_before_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(back);
    if (ref_mode) {
      sync_ref();
      draw(target, in.width, in.height, fog_ref_pso_, fog_ref_srb_);
    } else {
      SkyConstantBlock old = k;
      old.bolt[3] = 4.0f + float(in.fog_parts_off);
      void* data = nullptr;
      context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
      std::memcpy(data, &old, sizeof(old));
      context->UnmapBuffer(constants_, MAP_WRITE);
      draw(target, in.width, in.height, fog_pso_, fog_srb_);
    }
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    CopyTextureAttribs second(in.color, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, fog_staging_[1], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->CopyTexture(second);
    context->WaitForIdle();
    MappedTextureSubresource ma, mb;
    context->MapTextureSubresource(fog_staging_[0], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, ma);
    context->MapTextureSubresource(fog_staging_[1], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, mb);
    uint64_t differ = 0;
    int most = 0;
    if (ma.pData && mb.pData && !ref_mode) {
      const uint32_t bytes = uint32_t(std::min<uint64_t>(std::min<uint64_t>(ma.Stride, mb.Stride), uint64_t(in.width) * 4));
      for (uint32_t y = 0; y < in.height; ++y) {
        const uint8_t* pa = static_cast<const uint8_t*>(ma.pData) + size_t(y) * ma.Stride;
        const uint8_t* pb = static_cast<const uint8_t*>(mb.pData) + size_t(y) * mb.Stride;
        if (std::memcmp(pa, pb, bytes) == 0) continue;
        for (uint32_t x = 0; x + 4 <= bytes; x += 4) {
          int d = 0;
          for (int c = 0; c < 4; ++c) d = std::max(d, std::abs(int(pa[x + c]) - int(pb[x + c])));
          if (d) ++differ, most = std::max(most, d);
        }
      }
    }
    if (ma.pData && mb.pData && ref_mode) {
      // A texel as four floats, from the formats the view is drawn in.
      auto half = [](uint16_t h) {
        const uint32_t e = (h >> 10) & 31u, m = h & 1023u;
        const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? 65504.0f : std::ldexp(float(m | 1024u), int(e) - 25);
        return (h & 0x8000u) ? -v : v;
      };
      auto small = [](uint32_t bits, int mbits) {  // an unsigned float of 5 exponent bits and mbits of mantissa
        const uint32_t e = bits >> mbits, m = bits & ((1u << mbits) - 1u);
        return e == 0 ? std::ldexp(float(m), -14 - mbits) : e == 31 ? 65000.0f : std::ldexp(float(m | (1u << mbits)), int(e) - 15 - mbits);
      };
      const TEXTURE_FORMAT fmt = cd.Format;
      const uint32_t px_bytes = fmt == TEX_FORMAT_RGBA16_FLOAT ? 8 : fmt == TEX_FORMAT_RGBA32_FLOAT ? 16 : 4;
      auto texel = [&](const uint8_t* p, float o[4]) {
        if (fmt == TEX_FORMAT_RGBA16_FLOAT) {
          uint16_t h[4];
          std::memcpy(h, p, 8);
          for (int c = 0; c < 4; ++c) o[c] = half(h[c]);
        } else if (fmt == TEX_FORMAT_RGBA32_FLOAT) {
          std::memcpy(o, p, 16);
        } else if (fmt == TEX_FORMAT_R11G11B10_FLOAT) {
          uint32_t w;
          std::memcpy(&w, p, 4);
          o[0] = small(w & 0x7FFu, 6), o[1] = small((w >> 11) & 0x7FFu, 6), o[2] = small(w >> 22, 5), o[3] = 1.0f;
        } else {
          for (int c = 0; c < 4; ++c) o[c] = float(p[c]) / 255.0f;
        }
      };
      static const std::string dir = [] {
        const char* v = std::getenv("BF_FOG_CHECK_DIR");
        return std::string(v ? v : "");
      }();
      static int dumped = 0;
      FILE* fa = nullptr;
      FILE* fb = nullptr;
      if (!dir.empty() && dumped < 8) {
        const std::string base = dir + "/fogchk_" + std::to_string(dumped);
        fa = std::fopen((base + "_new.f32").c_str(), "wb"), fb = std::fopen((base + "_ref.f32").c_str(), "wb");
        const uint32_t wh[2] = {in.width, in.height};
        if (FILE* fk = std::fopen((base + "_k.bin").c_str(), "wb")) {  // (the pass's constants, as filled)
          std::fwrite(&k, 1, sizeof(k), fk);
          std::fclose(fk);
        }
        if (fa) std::fwrite(wh, 4, 2, fa);
        if (fb) std::fwrite(wh, 4, 2, fb);
        ++dumped;
      }
      double sum = 0.0, sum_rel = 0.0;
      float max_d = 0.0f, max_rel = 0.0f;
      uint64_t over3 = 0, over255 = 0, nan_new = 0;
      std::vector<float> row_a(size_t(in.width) * 4), row_b(size_t(in.width) * 4);
      for (uint32_t y = 0; y < in.height; ++y) {
        const uint8_t* pa = static_cast<const uint8_t*>(ma.pData) + size_t(y) * ma.Stride;
        const uint8_t* pb = static_cast<const uint8_t*>(mb.pData) + size_t(y) * mb.Stride;
        for (uint32_t x = 0; x < in.width; ++x) {
          float* A = &row_a[size_t(x) * 4];
          float* B = &row_b[size_t(x) * 4];
          texel(pa + size_t(x) * px_bytes, A), texel(pb + size_t(x) * px_bytes, B);
          float d = 0.0f, rel = 0.0f;
          for (int c = 0; c < 3; ++c) {
            if (std::isnan(A[c]) && !std::isnan(B[c])) ++nan_new;
            const float dc = std::fabs(A[c] - B[c]);
            d = std::max(d, dc);
            rel = std::max(rel, dc / std::max(std::fabs(B[c]), 1e-2f));
          }
          sum += d, sum_rel += rel;
          max_d = std::max(max_d, d), max_rel = std::max(max_rel, rel);
          if (d > 1e-3f) ++over3;
          if (d > 1.0f / 255.0f) ++over255, ++differ;
        }
        if (fa) std::fwrite(row_a.data(), 4, row_a.size(), fa);
        if (fb) std::fwrite(row_b.data(), 4, row_b.size(), fb);
      }
      if (fa) std::fclose(fa);
      if (fb) std::fclose(fb);
      const double n = double(in.width) * double(in.height);
      REXLOG_INFO("[native_x_renderer] sky: fog ref check {}: {}x{} format {}, rain {:.2f}: max {:.6f} mean {:.8f} (relative max {:.5f} "
                  "mean {:.8f}), {} pixels over 1e-3, {} over 1/255, {} new NaNs",
                  fog_check_count_ - 1, in.width, in.height, int(cd.Format), k.fog_b[3], max_d, sum / n, max_rel, sum_rel / n, over3,
                  over255, nan_new);
    }
    if (ma.pData) context->UnmapTextureSubresource(fog_staging_[0], 0, 0);
    if (mb.pData) context->UnmapTextureSubresource(fog_staging_[1], 0, 0);
    if (!ref_mode)
      REXLOG_INFO("[native_x_renderer] sky: fog check: {}x{} format {}, rain {:.2f}: {} pixels differ, by {} at most (a byte)",
                  in.width, in.height, int(cd.Format), k.fog_b[3], differ, most);
  }
  return true;
}

// D229: the storm's clouds from the fluid, or a texel of nothing while there are none (storm_c.x then says off).
ITextureView* Sky::StormCloudView(const Inputs& in, bool conv) {
  if (in.storm_cloud && in.storm_conv) return conv ? in.storm_conv : in.storm_cloud;
  if (!no_storm_cloud_) {
    TextureDesc d;
    d.Name = "NativeXRenderer sky no storm cloud";
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 1;
    d.Format = TEX_FORMAT_RGBA8_UNORM;
    d.Usage = USAGE_IMMUTABLE;
    d.BindFlags = BIND_SHADER_RESOURCE;
    const uint8_t zero[4] = {};
    TextureSubResData sub{zero, 4};
    TextureData data(&sub, 1);
    device_->CreateTexture(d, &data, &no_storm_cloud_);
  }
  return no_storm_cloud_ ? no_storm_cloud_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

bool Sky::CloudMap(ITextureView** weather, float drift[2], float* scale) const {
  if (!cloud_known_ || !weather_) return false;
  *weather = weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  drift[0] = cloud_drift_[0], drift[1] = cloud_drift_[1];
  *scale = cloud_scale_;
  return true;
}
bool Sky::CloudShape(ITextureView** shape, float* coverage, float* evolve) const {
  if (!cloud_known_ || !shape_) return false;
  *shape = shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  *coverage = cloud_coverage_, *evolve = cloud_evolve_;
  return true;
}

bool Sky::CloudsOver(IDeviceContext* context, const Inputs& in) {
  if (!clouds_fresh_) return false;
  clouds_fresh_ = false;
  if (!in.color || !in.depth_srv || !in.width || !in.height || !Ready() || !history_[history_now_] ||
      !where_history_[history_now_]) {
    return false;
  }
  const TextureDesc& color = in.color->GetDesc();
  if (!over_pso_ || over_format_ != color.Format) {
    over_pso_.Release(), over_srb_.Release();
    SamplerDesc clamp, point;
    clamp.MinFilter = clamp.MagFilter = clamp.MipFilter = FILTER_TYPE_LINEAR;
    clamp.AddressU = clamp.AddressV = clamp.AddressW = TEXTURE_ADDRESS_CLAMP;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "weatherTex", clamp},
                                       {SHADER_TYPE_PIXEL, "depthTex", point},
                                       {SHADER_TYPE_PIXEL, "cloudTex", clamp},
                                       {SHADER_TYPE_PIXEL, "whereTex", clamp}};
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer sky clouds over";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = color.Format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    auto& rt = info.GraphicsPipeline.BlendDesc.RenderTargets[0];  // the cloud's light added, the rest kept by what shows through
    rt.BlendEnable = True;
    rt.SrcBlend = BLEND_FACTOR_ONE, rt.DestBlend = BLEND_FACTOR_SRC_ALPHA, rt.BlendOp = BLEND_OPERATION_ADD;
    rt.SrcBlendAlpha = BLEND_FACTOR_ZERO, rt.DestBlendAlpha = BLEND_FACTOR_ONE, rt.BlendOpAlpha = BLEND_OPERATION_ADD;
    info.pVS = vs_;
    info.pPS = over_ps_;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 4;
    device_->CreateGraphicsPipelineState(info, &over_pso_);
    if (over_pso_) over_pso_->CreateShaderResourceBinding(&over_srb_, true);
    over_format_ = color.Format;
    if (!over_srb_) {
      REXLOG_ERROR("[native_x_renderer] sky: no pipeline for the clouds over the view (its format {})", int(color.Format));
      return false;
    }
  }
  if (!over_srb_) return false;
  ITextureView* target = in.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  if (!target) return false;
  SkyConstantBlock k{};
  Fill(in, k);
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  auto set = [&](const char* name, IDeviceObject* object) {
    if (auto* v = over_srb_->GetVariableByName(SHADER_TYPE_PIXEL, name)) v->Set(object);
  };
  set("SkyConstants", constants_);
  set("weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("depthTex", in.depth_srv);
  set("cloudTex", history_[history_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set("whereTex", where_history_[history_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(in.width);
  viewport.Height = float(in.height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(over_pso_);
  context->CommitShaderResources(over_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  clouds_over_ = true;  // D221
  // D229: the two copied for the fog (sampled only: never a target).
  clouds_over_frame_ = frames_;
  // D2213b (perf-ally-1219): the fog reads the laid pair where it is (history_[over_laid_]): nothing writes it before
  // the fog in this frame (a later march writes the other of the two). Only if a march would write it, or the pair be
  // made again at a new size, first (KeepLaidClouds) it is copied as before (D229), which keeps the fog's input
  // exactly what was laid in every case. Saves two 1/4-view RGBA16F copies a frame.
  over_laid_ = history_now_;
  over_copied_ = false;
  return true;
}

void Sky::KeepLaidClouds(IDeviceContext* context, int written) {
  if (over_laid_ < 0 || over_copied_ || clouds_over_frame_ != frames_ || (written >= 0 && written != over_laid_)) return;
  over_copied_ = true;
  ITexture* laid[2] = {history_[over_laid_], where_history_[over_laid_]};
  for (int i = 0; i < 2; ++i) {
    if (!laid[i]) {
      over_laid_ = -1;  // (no pair to keep: the fog then reads none, as when the clouds were not laid)
      return;
    }
    const TextureDesc& ld = laid[i]->GetDesc();
    if (!over_tex_[i] || over_tex_[i]->GetDesc().Width != ld.Width || over_tex_[i]->GetDesc().Height != ld.Height ||
        over_tex_[i]->GetDesc().Format != ld.Format) {
      over_tex_[i].Release();
      TextureDesc cd = ld;
      cd.Name = i == 0 ? "NativeXRenderer sky clouds over, the fog's" : "NativeXRenderer sky clouds over, where, the fog's";
      cd.BindFlags = BIND_SHADER_RESOURCE;
      device_->CreateTexture(cd, nullptr, &over_tex_[i]);
    }
    if (over_tex_[i]) {
      CopyTextureAttribs copy(laid[i], RESOURCE_STATE_TRANSITION_MODE_TRANSITION, over_tex_[i],
                              RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->CopyTexture(copy);
    } else {
      over_laid_ = -1;
      return;
    }
  }
}

bool Sky::Apply(IDeviceContext* context, const Inputs& in) {
  if (!in.color || !in.depth_srv || !in.width || !in.height || !Ready()) return false;
  DryForNewRound(in);  // D221
  const TextureDesc& color = in.color->GetDesc();
  SamplerDesc repeat, clamp, point;
  repeat.MinFilter = repeat.MagFilter = repeat.MipFilter = FILTER_TYPE_LINEAR;
  repeat.AddressU = repeat.AddressV = repeat.AddressW = TEXTURE_ADDRESS_WRAP;
  clamp.MinFilter = clamp.MagFilter = clamp.MipFilter = FILTER_TYPE_LINEAR;
  clamp.AddressU = clamp.AddressV = clamp.AddressW = TEXTURE_ADDRESS_CLAMP;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  SamplerDesc across = repeat;  // D292: the clouds' light cache, round across (its columns held modulo its size), not up
  across.AddressW = TEXTURE_ADDRESS_CLAMP;
  uint32_t targets = 1;  // the clouds' passes draw two: the clouds, and where they lie along the ray
  auto pipeline = [&](const char* name, IShader* ps, TEXTURE_FORMAT format, const ImmutableSamplerDesc* samplers,
                      uint32_t count, RefCntAutoPtr<IPipelineState>& pso, RefCntAutoPtr<IShaderResourceBinding>& srb) {
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = name;
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = uint8_t(targets);
    for (uint32_t i = 0; i < targets; ++i) info.GraphicsPipeline.RTVFormats[i] = format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs_;
    info.pPS = ps;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = count;
    device_->CreateGraphicsPipelineState(info, &pso);
    if (pso) pso->CreateShaderResourceBinding(&srb, true);
  };
  if (!cloud_pso_) {
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "shapeTex", repeat},
                                       {SHADER_TYPE_PIXEL, "detailTex", repeat},
                                       {SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                       {SHADER_TYPE_PIXEL, "cloudDepthTex", point},
                                       {SHADER_TYPE_PIXEL, "stormCloudTex", clamp},  // D229
                                       {SHADER_TYPE_PIXEL, "stormConvTex", clamp},
                                       {SHADER_TYPE_PIXEL, "cloudMassTex", clamp},  // D232
                                       {SHADER_TYPE_PIXEL, "cloudShadowTex", clamp},  // D275
                                       {SHADER_TYPE_PIXEL, "cloudLightTex", across},  // D292
                                       {SHADER_TYPE_PIXEL, "cloudLightFarTex", across}};
    targets = 2;
    pipeline("NativeXRenderer sky clouds", cloud_ps_, TEX_FORMAT_RGBA16_FLOAT, samplers, 10, cloud_pso_, cloud_srb_);
    if (cloud_ref_ps_)  // D622 (tests)
      pipeline("NativeXRenderer sky clouds (reference)", cloud_ref_ps_, TEX_FORMAT_RGBA16_FLOAT, samplers, 10, cloud_ref_pso_, cloud_ref_srb_);
  }
  if (!resolve_pso_) {
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                       {SHADER_TYPE_PIXEL, "cloudTex", clamp},
                                       {SHADER_TYPE_PIXEL, "historyTex", clamp},
                                       {SHADER_TYPE_PIXEL, "whereTex", clamp},
                                       {SHADER_TYPE_PIXEL, "whereHistoryTex", clamp},
                                       {SHADER_TYPE_PIXEL, "cloudPrevTex", clamp},  // D913
                                       {SHADER_TYPE_PIXEL, "wherePrevTex", clamp}};
    targets = 2;
    pipeline("NativeXRenderer sky clouds resolve", resolve_ps_, TEX_FORMAT_RGBA16_FLOAT, samplers, 7, resolve_pso_, resolve_srb_);
  }
  targets = 1;
  if (!sky_pso_ || format_ != color.Format) {
    sky_pso_.Release(), sky_srb_.Release();
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                       {SHADER_TYPE_PIXEL, "depthTex", point},
                                       {SHADER_TYPE_PIXEL, "cloudTex", clamp},
                                       {SHADER_TYPE_PIXEL, "shapeDebugTex", repeat},
                                       {SHADER_TYPE_PIXEL, "detailDebugTex", repeat},
                                       {SHADER_TYPE_PIXEL, "skyTableTex", clamp},   // D277
                                       {SHADER_TYPE_PIXEL, "airThroughTex", clamp},  // D288
                                       {SHADER_TYPE_PIXEL, "airManyTex", clamp}};
    pipeline("NativeXRenderer sky", sky_ps_, color.Format, samplers, 8, sky_pso_, sky_srb_);
    format_ = color.Format;
    sky_table_[0].Release(), sky_table_[1].Release();  // (theirs is the view's format)
    air_through_[0].Release(), air_through_[1].Release(), air_many_[0].Release(), air_many_[1].Release();
    sky_side_read_.Release(), sky_side_wait_ = 0;
  }
  if (!cloud_srb_ || !resolve_srb_ || !sky_srb_) {
    REXLOG_ERROR("[native_x_renderer] sky: no pipeline (the view's format {})", int(color.Format));
    failed_ = true;
    return false;
  }
  // The clouds at half the view's size.
  const uint32_t cw = std::max(in.width / 2, 1u), ch = std::max(in.height / 2, 1u);
  if (!clouds_ || clouds_->GetDesc().Width != cw || clouds_->GetDesc().Height != ch) {
    KeepLaidClouds(context, -1);  // D2213b
    clouds_.Release();
    TextureDesc desc;
    desc.Name = "NativeXRenderer sky clouds";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = cw;
    desc.Height = ch;
    desc.Format = TEX_FORMAT_RGBA16_FLOAT;
    desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device_->CreateTexture(desc, nullptr, &clouds_);
    for (auto& h : history_) {
      h.Release();
      desc.Name = "NativeXRenderer sky clouds over frames";
      device_->CreateTexture(desc, nullptr, &h);
    }
    where_.Release();
    desc.Name = "NativeXRenderer sky clouds, where";
    device_->CreateTexture(desc, nullptr, &where_);
    clouds_prev_.Release(), where_prev_.Release();  // D913
    desc.Name = "NativeXRenderer sky clouds, the last march";
    device_->CreateTexture(desc, nullptr, &clouds_prev_);
    desc.Name = "NativeXRenderer sky clouds, where, the last march";
    device_->CreateTexture(desc, nullptr, &where_prev_);
    prev_march_ = false;
    for (auto& h : where_history_) {
      h.Release();
      desc.Name = "NativeXRenderer sky clouds, where, over frames";
      device_->CreateTexture(desc, nullptr, &h);
    }
    history_valid_ = false;
    if (!clouds_ || !history_[0] || !history_[1] || !where_ || !where_history_[0] || !where_history_[1] ||
        !clouds_prev_ || !where_prev_) {
      failed_ = true;
      return false;
    }
    // D229: cleared as they are made, so no pass ever reads one never written (on the AMD driver an unwritten target's
    // compression data is undefined).
    for (ITexture* t : {clouds_.RawPtr(), history_[0].RawPtr(), history_[1].RawPtr(), where_.RawPtr(),
                        where_history_[0].RawPtr(), where_history_[1].RawPtr(), clouds_prev_.RawPtr(),
                        where_prev_.RawPtr()}) {
      const float zero[4] = {};
      context->ClearRenderTarget(t->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), zero, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    }
  }

  SkyConstantBlock k{};
  Fill(in, k);
  k.bolt[3] = (in.skip_hidden_clouds ? 1.0f : 0.0f) + (in.checker_clouds ? 2.0f : 0.0f);  // the clouds' march's flags
  {
    // D275: the shadow map: 32 km of the layer round the eye, its middle moved by whole texels (so its texels do not
    // swim under the clouds as the eye moves).
    const float scale = std::max(k.misc[2], 1e-3f), texel = kCloudShadowAcross / float(kCloudShadowSize);
    k.shadow_map[0] = std::floor(k.eye[0] / scale / texel) * texel;
    k.shadow_map[1] = std::floor(k.eye[2] / scale / texel) * texel;
    k.shadow_map[2] = kCloudShadowAcross;
    k.shadow_map[3] = 0.0f;  // (1 once the map is drawn: DrawCloudShadow)
  }
  k.gale[1] = in.old_cloud_density ? 1.0f : 0.0f;
  k.gale[2] = in.old_cloud_reach ? 1.0f : 0.0f;
  k.gale[3] = in.old_cloud_bands ? 1.0f : 0.0f;  // BF_CLOUD_BANDS_AB (tests): the bands' noises for every sample  // BF_CLOUD_REACH_AB (tests): the column's depth looked up for every sample  // BF_CLOUD_DENSITY_AB (tests): the shape looked up for every sample
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) k.last[r][c] = last_forward_[r][c];
  std::memcpy(k.last_to_ndc, last_to_ndc_, sizeof(k.last_to_ndc));
  k.misc[0] = float(frames_++ % 1024), k.misc[1] = history_valid_ ? 1.0f : 0.0f;
  // D913: the checkerboard's last march is there for the resolve (bolt.w's 4) when it was the frame just before's.
  // (NXR_CLOUD_LAST_OFF=1, tests: as before D913, the last march never used.)
  static const bool last_off = [] { const char* v = std::getenv("NXR_CLOUD_LAST_OFF"); return v && *v == '1'; }();
  if (in.checker_clouds && prev_march_ && !last_off && (prev_march_frame_ + 1) % 1024 == uint32_t(k.misc[0]))
    k.bolt[3] += 4.0f;
  if (in.debug != 1) PrepareCloudLight(in, k);  // D292
  {
    // How far the eye went through the layer since the last frame (at the layer's own scale): the blend's share of
    // this frame, a tenth standing still, more the faster it flies.
    float moved = 0.0f;
    if (cloud_eye_valid_) {
      const float dx = in.eye[0] - cloud_eye_[0], dy = in.eye[1] - cloud_eye_[1], dz = in.eye[2] - cloud_eye_[2];
      moved = std::sqrt(dx * dx + dy * dy + dz * dz) / std::max(k.misc[2], 1e-3f);
    }
    // D651: where a cloud was beside the last frame's eye: the eye's own way and the clouds' drift (they go toward
    // -drift; its wrap, every few hours, leaves one frame without). The history is looked up there (resolve_ps).
    if (in.cloud_history_depth && cloud_eye_valid_) {
      const float gx = (k.drift[0] - cloud_drift_then_[0]) * k.misc[2], gz = (k.drift[1] - cloud_drift_then_[1]) * k.misc[2];
      if (std::fabs(gx) < 100.0f && std::fabs(gz) < 100.0f) {
        k.cloud_move[0] = in.eye[0] - cloud_eye_[0] + gx;
        k.cloud_move[1] = in.eye[1] - cloud_eye_[1];
        k.cloud_move[2] = in.eye[2] - cloud_eye_[2] + gz;
        k.cloud_move[3] = 1.0f;
      }
    }
    std::memcpy(cloud_eye_, in.eye, sizeof(cloud_eye_));
    cloud_drift_then_[0] = k.drift[0], cloud_drift_then_[1] = k.drift[1];
    cloud_eye_valid_ = true;
    // (D651: looked up by distance, the history is good in flight too: a quarter of that rise, so the march's grain is
    // blended away on near clouds' edges. Chosen, not measured.)
    k.misc[3] = std::clamp(0.1f + moved / (k.cloud_move[3] > 0.5f ? 80.0f : 20.0f), 0.1f, 0.6f);
    // D223: while lightning lights the clouds and for a little after, most of this frame (with a tenth, a flash of a
    // fifth of a second hardly showed in them before it was gone).
    if (k.flash[3] > 0.003f) cloud_flash_at_ = in.seconds;
    if (in.seconds >= cloud_flash_at_ && in.seconds - cloud_flash_at_ < 0.6) k.misc[3] = std::max(k.misc[3], 0.8f);
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  auto draw = [&](ITextureView* target, uint32_t width, uint32_t height, IPipelineState* pso, IShaderResourceBinding* srb) {
    context->SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(width);
    viewport.Height = float(height);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(pso);
    context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
  };
  auto draw2 = [&](ITextureView* first, ITextureView* second, uint32_t width, uint32_t height, IPipelineState* pso,
                   IShaderResourceBinding* srb) {
    ITextureView* both[2] = {first, second};
    context->SetRenderTargets(2, both, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(width);
    viewport.Height = float(height);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(pso);
    context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs attribs;
    attribs.NumVertices = 3;
    context->Draw(attribs);
  };
  auto set = [](IShaderResourceBinding* srb, const char* name, IDeviceObject* object) {
    if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, name)) v->Set(object);
  };
  if (in.debug != 1) {
    set(cloud_srb_, "SkyConstants", constants_);
    set(cloud_srb_, "shapeTex", shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(cloud_srb_, "detailTex", detail_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(cloud_srb_, "weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(cloud_srb_, "cloudDepthTex", in.depth_srv);
    set(cloud_srb_, "stormCloudTex", StormCloudView(in));  // D229
    set(cloud_srb_, "stormConvTex", StormCloudView(in, true));
    set(cloud_srb_, "cloudMassTex", in.cloud_mass && in.cloud_mass_size > 0.0f ? in.cloud_mass : StormCloudView(in));  // D232
    // D292: the clouds' light cache, a few rows of it made again (its own section), then read by the march; a texel of
    // nothing when there is none (the march does not read it then, but the pipeline wants a texture).
    if (!cloud_light_none_) {
      TextureDesc desc;
      desc.Name = "NativeXRenderer sky no clouds' light";
      desc.Type = RESOURCE_DIM_TEX_3D;
      desc.Width = desc.Height = desc.Depth = 1;
      desc.Format = TEX_FORMAT_R16_FLOAT;
      desc.BindFlags = BIND_SHADER_RESOURCE;
      desc.Usage = USAGE_IMMUTABLE;
      const uint16_t zero = 0;
      TextureSubResData sub;
      sub.pData = &zero, sub.Stride = 2, sub.DepthStride = 2;
      TextureData data;
      data.pSubResources = &sub, data.NumSubresources = 1;
      device_->CreateTexture(desc, &data, &cloud_light_none_);
    }
    if (cloud_light_this_) {
      renderer::SkySectionBegin(12);
      DrawCloudLight(context, in);
      renderer::SkySectionEnd(12);
    }
    ITexture* light = cloud_light_this_ && cloud_light_ ? cloud_light_.RawPtr() : cloud_light_none_.RawPtr();
    ITexture* light_far = cloud_light_this_ && cloud_light_far_ ? cloud_light_far_.RawPtr() : cloud_light_none_.RawPtr();
    if (light) set(cloud_srb_, "cloudLightTex", light->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (light_far) set(cloud_srb_, "cloudLightFarTex", light_far->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    const int march_section = in.cloud_ref && cloud_ref_pso_ && cloud_ref_srb_ ? 13 : 0;  // D622 (tests: the reference's turns timed apart)
    renderer::SkySectionBegin(march_section);
    renderer::SkySectionBegin(14);  // D625: the shadow map's own time too (still within the march's)
    DrawCloudShadow(context, k);  // D275 (inside the march's section: its time is the clouds')
    renderer::SkySectionEnd(14);
    ProbeWorldLight(context, k);  // D295 (so too)
    static const int cloud_check = [] {
      const char* v = std::getenv("BF_CLOUD_CHECK");
      return v && *v == '1' ? 1 : v && *v == '2' ? 2 : 0;
    }();
    const bool cloud_ref_ok = cloud_ref_pso_ && cloud_ref_srb_;
    const bool cloud_checking = (cloud_check == 1 || (cloud_check == 2 && cloud_ref_ok)) && (cloud_check_count_++ % 60) == 0;
    if (in.cloud_ref && cloud_ref_ok && !cloud_checking) {  // D622 (tests, BF_CLOUD_REF_AB)
      CopyBindings(cloud_srb_, cloud_ref_srb_);
      draw2(clouds_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), where_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
            in.checker_clouds ? (cw + 1) / 2 : cw, ch, cloud_ref_pso_, cloud_ref_srb_);
    } else {
      // D624: the march's variant for these constants (CloudVariantKey), once made; the whole march until then, with
      // NXR_CLOUD_VARIANTS=0, with NXR_SKY_DEFINES and in BF_CLOUD_VARIANT_AB's other turns. Made on a worker thread,
      // at most 32.
      static const bool variants_on = [] {
        const char* v = std::getenv("NXR_CLOUD_VARIANTS");
        const char* d = std::getenv("NXR_SKY_DEFINES");
        return !(v && *v == '0') && !(d && *d);
      }();
      IPipelineState* march_pso = cloud_pso_;
      IShaderResourceBinding* march_srb = cloud_srb_;
      if (variants_on && !in.cloud_full && !cloud_src_.empty()) {
        if (const uint32_t key = CloudVariantKey(k)) {
          auto it = cloud_variants_.find(key);
          if (it == cloud_variants_.end()) {
            if (cloud_variants_.size() < 32) {
              FogVariant& cv = cloud_variants_[key];
              cv.started = std::chrono::steady_clock::now();
              std::string src = cloud_src_;
              const size_t eol = src.rfind("#version", 0) == 0 ? src.find('\n') : std::string::npos;
              if (eol != std::string::npos) {
                src.insert(eol + 1, CloudVariantDefines(key));
                ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "shapeTex", repeat},
                                                   {SHADER_TYPE_PIXEL, "detailTex", repeat},
                                                   {SHADER_TYPE_PIXEL, "weatherTex", repeat},
                                                   {SHADER_TYPE_PIXEL, "cloudDepthTex", point},
                                                   {SHADER_TYPE_PIXEL, "stormCloudTex", clamp},
                                                   {SHADER_TYPE_PIXEL, "stormConvTex", clamp},
                                                   {SHADER_TYPE_PIXEL, "cloudMassTex", clamp},
                                                   {SHADER_TYPE_PIXEL, "cloudShadowTex", clamp},
                                                   {SHADER_TYPE_PIXEL, "cloudLightTex", across},
                                                   {SHADER_TYPE_PIXEL, "cloudLightFarTex", across}};
                std::vector<ImmutableSamplerDesc> kept(std::begin(samplers), std::end(samplers));
                cv.making = std::async(std::launch::async, [this, kept, src = std::move(src)] {
                  std::pair<RefCntAutoPtr<IPipelineState>, RefCntAutoPtr<IShaderResourceBinding>> out;
                  RefCntAutoPtr<IShader> ps = MakeShader(device_, SHADER_TYPE_PIXEL, src, "NativeXRenderer sky clouds PS (variant)");
                  if (!ps) return out;
                  GraphicsPipelineStateCreateInfo info;  // (as Apply's pipeline makes the march's: two targets)
                  info.PSODesc.Name = "NativeXRenderer sky clouds (variant)";
                  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
                  info.GraphicsPipeline.NumRenderTargets = 2;
                  info.GraphicsPipeline.RTVFormats[0] = info.GraphicsPipeline.RTVFormats[1] = TEX_FORMAT_RGBA16_FLOAT;
                  info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
                  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
                  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
                  info.pVS = vs_;
                  info.pPS = ps;
                  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
                  info.PSODesc.ResourceLayout.ImmutableSamplers = kept.data();
                  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(kept.size());
                  device_->CreateGraphicsPipelineState(info, &out.first);
                  if (out.first) out.first->CreateShaderResourceBinding(&out.second, true);
                  return out;
                });
              } else {
                cv.done = true;  // (no #version line to put the switches after: never)
              }
            }
          } else {
            FogVariant& cv = it->second;
            if (!cv.done && cv.making.valid() && cv.making.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
              auto made = cv.making.get();
              cv.pso = made.first, cv.srb = made.second, cv.done = true;
              const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cv.started).count();
              REXLOG_INFO("[native_x_renderer] sky: the clouds' march's variant {:#x} ({}) {} in {:.0f} ms", key,
                          CloudVariantNames(key), cv.pso && cv.srb ? "made" : "NOT made", ms);
            }
            if (cv.pso && cv.srb) {
              CopyBindings(cloud_srb_, cv.srb);
              march_pso = cv.pso, march_srb = cv.srb;
            }
          }
        }
      }
      draw2(clouds_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), where_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
            in.checker_clouds ? (cw + 1) / 2 : cw, ch, march_pso, march_srb);
    }
    renderer::SkySectionEnd(march_section);
    // BF_CLOUD_CHECK=1 (tests): every 60th march made again the old way (gale.y, z and w 1: the shape, the column's depth and the bands' noises for every
    // sample) from the same constants, both read back and compared (the march's two outputs, 16 bit floats).
    // BF_CLOUD_CHECK=2 (D622): made again by the reference shader (BF_CLOUD_CHECK_REF), the same constants; compared as
    // floats (each output's largest and mean difference).
    if (cloud_checking) {
      const bool ref_mode = cloud_check == 2;
      bool ok = true;
      for (RefCntAutoPtr<ITexture>* t : {std::addressof(cloud_staging_[0]), std::addressof(cloud_staging_[1]),
                                          std::addressof(cloud_staging_[2]), std::addressof(cloud_staging_[3])}) {
        if (*t && (*t)->GetDesc().Width == cw && (*t)->GetDesc().Height == ch) continue;
        t->Release();
        TextureDesc d;
        d.Name = "NativeXRenderer clouds check";
        d.Type = RESOURCE_DIM_TEX_2D;
        d.Width = cw, d.Height = ch, d.Format = TEX_FORMAT_RGBA16_FLOAT;
        d.Usage = USAGE_STAGING, d.CPUAccessFlags = CPU_ACCESS_READ;
        device_->CreateTexture(d, nullptr, &(*t));
        if (!*t) ok = false;
      }
      if (ok) {
        context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        CopyTextureAttribs c0(clouds_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_staging_[0], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        CopyTextureAttribs w0(where_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_staging_[1], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->CopyTexture(c0), context->CopyTexture(w0);
        SkyConstantBlock old = k;
        if (!ref_mode) old.gale[1] = 1.0f, old.gale[2] = 1.0f, old.gale[3] = 1.0f;
        void* data = nullptr;
        context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
        std::memcpy(data, &old, sizeof(old));
        context->UnmapBuffer(constants_, MAP_WRITE);
        if (ref_mode) {
          CopyBindings(cloud_srb_, cloud_ref_srb_);
          set(cloud_ref_srb_, "SkyConstants", constants_);
        }
        draw2(clouds_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), where_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
              in.checker_clouds ? (cw + 1) / 2 : cw, ch, ref_mode ? cloud_ref_pso_.RawPtr() : cloud_pso_.RawPtr(),
              ref_mode ? cloud_ref_srb_.RawPtr() : cloud_srb_.RawPtr());
        context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
        CopyTextureAttribs c1(clouds_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_staging_[2], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        CopyTextureAttribs w1(where_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, cloud_staging_[3], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        context->CopyTexture(c1), context->CopyTexture(w1);
        context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
        std::memcpy(data, &k, sizeof(k));
        context->UnmapBuffer(constants_, MAP_WRITE);
        context->WaitForIdle();
        uint64_t differ[2] = {0, 0};
        float most[2] = {0.0f, 0.0f};
        double mean[2] = {0.0, 0.0};
        auto half = [](uint16_t h) {
          const uint32_t e = (h >> 10) & 31u, m = h & 1023u;
          const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? 65504.0f : std::ldexp(float(m | 1024u), int(e) - 25);
          return (h & 0x8000u) ? -v : v;
        };
        for (int pair = 0; pair < 2; ++pair) {
          MappedTextureSubresource ma, mb;
          context->MapTextureSubresource(cloud_staging_[pair], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, ma);
          context->MapTextureSubresource(cloud_staging_[pair + 2], 0, 0, MAP_READ, MAP_FLAG_NONE, nullptr, mb);
          if (ma.pData && mb.pData && ref_mode) {
            const uint32_t w = in.checker_clouds ? (cw + 1) / 2 : cw;
            for (uint32_t y = 0; y < ch; ++y) {
              const uint16_t* pa = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(ma.pData) + size_t(y) * ma.Stride);
              const uint16_t* pb = reinterpret_cast<const uint16_t*>(static_cast<const uint8_t*>(mb.pData) + size_t(y) * mb.Stride);
              for (uint32_t x = 0; x < w; ++x) {
                float d = 0.0f;
                for (int c = 0; c < 4; ++c) d = std::max(d, std::fabs(half(pa[x * 4 + c]) - half(pb[x * 4 + c])));
                if (std::isnan(d)) d = 1e9f;
                most[pair] = std::max(most[pair], d), mean[pair] += d;
                if (d > 0.0f) ++differ[pair];
              }
            }
            mean[pair] /= double(w) * double(ch);
          } else if (ma.pData && mb.pData) {
            const uint32_t bytes = std::min<uint32_t>(uint32_t(std::min<uint64_t>(ma.Stride, mb.Stride)), cw * 8);
            for (uint32_t y = 0; y < ch; ++y) {
              const uint8_t* pa = static_cast<const uint8_t*>(ma.pData) + size_t(y) * ma.Stride;
              const uint8_t* pb = static_cast<const uint8_t*>(mb.pData) + size_t(y) * mb.Stride;
              if (std::memcmp(pa, pb, bytes) == 0) continue;
              for (uint32_t x = 0; x + 8 <= bytes; x += 8) differ[pair] += std::memcmp(pa + x, pb + x, 8) != 0 ? 1 : 0;
            }
          }
          if (ma.pData) context->UnmapTextureSubresource(cloud_staging_[pair], 0, 0);
          if (mb.pData) context->UnmapTextureSubresource(cloud_staging_[pair + 2], 0, 0);
        }
        if (ref_mode)
          REXLOG_INFO("[native_x_renderer] sky: clouds ref check {}: {}x{}, coverage {:.2f}: the clouds differ in {} texels, by "
                      "{:.6f} at most, {:.8f} on average; where they are in {}, by {:.6f} at most, {:.8f} on average",
                      cloud_check_count_ - 1, cw, ch, k.cloud[0], differ[0], most[0], mean[0], differ[1], most[1], mean[1]);
        else
          REXLOG_INFO("[native_x_renderer] sky: clouds check: {}x{}, coverage {:.2f}: {} texels of the clouds and {} of "
                      "where they are differ",
                      cw, ch, k.cloud[0], differ[0], differ[1]);
      }
    }
    ProbeCloudAtEye(context, k);  // D269
    // Blended with the frames before, into the other of the two kept textures.
    KeepLaidClouds(context, history_now_ ^ 1);  // D2213b: before it is written, if the fog is still to read it
    history_now_ ^= 1;
    set(resolve_srb_, "SkyConstants", constants_);
    set(resolve_srb_, "cloudTex", clouds_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(resolve_srb_, "historyTex", history_[history_now_ ^ 1]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(resolve_srb_, "whereTex", where_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(resolve_srb_, "whereHistoryTex", where_history_[history_now_ ^ 1]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set(resolve_srb_, "cloudPrevTex", clouds_prev_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));  // D913
    set(resolve_srb_, "wherePrevTex", where_prev_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    renderer::SkySectionBegin(1);
    draw2(history_[history_now_]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET),
          where_history_[history_now_]->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), cw, ch, resolve_pso_, resolve_srb_);
    renderer::SkySectionEnd(1);
    // D913: this march kept for the next frame's resolve (its texels are the ones that frame will not march).
    if (in.checker_clouds) {
      std::swap(clouds_, clouds_prev_), std::swap(where_, where_prev_);
      prev_march_ = true, prev_march_frame_ = uint32_t(k.misc[0]);
    } else {
      prev_march_ = false;
    }
    history_valid_ = true;
    clouds_fresh_ = in.debug == 0;
    std::memcpy(last_forward_, in.forward, sizeof(last_forward_));
    std::memcpy(last_to_ndc_, in.to_ndc, sizeof(last_to_ndc_));
  }
  ITextureView* target = in.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  if (!target) return false;
  set(sky_srb_, "SkyConstants", constants_);
  set(sky_srb_, "weatherTex", weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set(sky_srb_, "depthTex", in.depth_srv);
  if (night_.Load(device_))  // D662
    set(sky_srb_, "starTex", night_.Stars()), set(sky_srb_, "moonTex", night_.Moon());
  set(sky_srb_, "cloudTex", history_[history_now_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set(sky_srb_, "shapeDebugTex", shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set(sky_srb_, "detailDebugTex", detail_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  // The view's part of the colour only (its texture may be larger).
  renderer::SkySectionBegin(2);
  DrawSkyTable(context, k, color.Format);  // D277 (inside the sky's section: its time is the sky's)
  draw(target, in.width, in.height, sky_pso_, sky_srb_);
  renderer::SkySectionEnd(2);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  if (in.debug != 1) {  // D291: the sky-light cube's clouds, then the sky over them (`k` as the sky's pass had it)
    renderer::SkySectionBegin(11);  // (its own section: "the sky-light cube")
    DrawSkyCubeClouds(context, k);
    ComposeSkyCube(context, k, color.Format);
    ReadSkyCubeLight(context, k);  // D295
    renderer::SkySectionEnd(11);
  }
  return true;
}

}  // namespace native_x_renderer
