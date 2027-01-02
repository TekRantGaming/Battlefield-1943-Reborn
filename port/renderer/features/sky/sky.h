// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)): the author's parts of this file are under
// the MIT License or Apache 2.0 (LICENSE-WeatherSphere, with its NOTICE); the parts by TekRantGaming and contributors (among them
// the Community Night show) stay under LICENSE.
//
// A sky of its own: time of day, sun, moon, stars and volumetric clouds, the fog, the rain, the snow and their marks.
// 0.4.8.14's sky.h, changed to draw with our own GPU layer (../weather/gfx) in place of DiligentCore; the developer's
// switches are taken out.
//
// Battlefield 1943 Reborn, stage 1 of "day/night with ... sky, volumetric clouds, and new lighting system ... similar or
// better than how it's implemented in Beachhead": the sky and the clouds of the user's own Beachhead project
// (its game/world: sky_color.gdshaderinc, cloud_core.gdshaderinc, atmosphere_view.gd's
// time of day; crates/sim/src/cloudnoise.rs's noise), brought over as passes on the view's colour:
//   - where the view's depth holds nothing (the game's own sky), the sky is drawn anew: a gradient from the haze at the
//     horizon to the zenith, the sun's glow and disc, at night the stars and the moon, and thin cirrus;
//   - the clouds are a layer between two altitudes, marched along each pixel's ray through a density made of tiling
//     noise volumes, lit toward the sun or the moon. They are marched at half the view's size and laid over the sky;
//   - the time of day turns the sun and the moon and blends the sky's colours from day through dusk to night.
// The pass runs at the end of the view's opaque draws (the ambient occlusion's moment), so the game's water, smoke and
// the first person weapon are drawn over it. What the game lights itself (the ground, the buildings) is not changed
// here.
//
// The fog (14 Nov 2026: "let's do the ground fog, distance fog, rain shafts, storm mist, and lightning in clouds"), a
// second pass (Fog) laid over the view once the game's water is drawn, by the view's depth:
//   - the distance fog: a haze that thins with the height above the sea, from the eye to what is seen;
//   - the ground fog: a low layer over the sea and the shore in drifting patches, marched;
//   - the storm's mist: under heavy weather the haze thickens and a taller low layer comes in;
//   - the rain shafts: far curtains of rain from the cloud base down, under the thicker cloud, slanted by the wind;
//   - the rain: under heavy weather, streaks falling around the eye (hidden by what is nearer), what is rained on a
//     little darker, and rings and small splashes where drops land on what lies flat. Not under cover: what the
//     game's shadow map shadows (Inputs::cover) gets none;
//   - the lightning: under a storm, flashes inside the cloud layer (the clouds' march takes their light; the fog
//     glows toward them). When and where is told by the world's clock alone, so every player sees the same ones.
// The sea's height is found from the view itself (the lowest flat thing seen: a small pass read back now and then).
//
// Clouds in the world ("our volumetric clouds are outside of the world, so you can't fly through them in the map",
// 15 Nov 2026): the layer is a model of itself at the game's scale, its base at Inputs::cloud_height over the sea
// (everything about it, its depth and its patterns, smaller by the same measure, so from the ground it looks as it
// did), low enough for the planes. The march also tells where along each ray its cloud lies, and a third pass
// (CloudsOver, with the fog's) lays the cloud over what the view's depth holds as far as that is inside or behind it:
// a plane in a cloud fades into it, the ground under a cloud seen from above is hidden by it.

#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <string>
#include <utility>
#include <thread>
#include <vector>

#include "../api/api.h"
#include "../weather/gfx/gfx.h"
#include "weathersphere.h"

#include "../weather/snow_trail.h"  // D501: the snow's trail field
#include "../weather/night_textures.h"   // D662: the stars and the moon's face
#include "../weather/puddle_textures.h"  // D433: the puddles' textures (WeatherSphere's Diligent backend)
#include "cloud_reach.h"
#include "storm.h"
#include "strikes.h"

namespace bf::render::weather {

class Sky {
 public:
  struct Inputs {
    gfx::ITexture* color = nullptr;      // the view's colour: its sky pixels are drawn anew
    gfx::ITextureView* depth_srv = nullptr;
    // D267, fourth step: the world's depth before the first person weapon cleared it (pixel for pixel with depth_srv; the
    // fog pass takes the nearer of the two); null: not known.
    gfx::ITextureView* world_depth = nullptr;
    bool fog_full = false;  // (tests, D623) the whole fog pass this frame, not its variant
    bool curtains_off = false;  // D639: the rain's far shafts (the snow's far curtains) left out (the Christmas event)
    bool snow_split = true;  // D637: the lying snow in its own pass (false: in the fog pass itself)
    bool sea_far = false;         // ours, with sea_calm: the sea goes on to the horizon, and clouds lie over its mirror
    float sea_light = 1.0f;       // ours, with sea_far: how bright the game's own water is at this hour (0 to 1)
    float hour_sun[3] = {};       // ours (sea_gleam.h): the sea's glitter goes out as this light stands away from the map's sun; zeros: it does not
    float sea_glitter = 1.0f;     // ours, with sea_far: and the sun's glitter on it
    bool sea_calm = false;        // ours: the sea without lines, without rows of flecks and without an edge (docs/r2d/sky.md)
    bool sea_mirror_fog = false;  // ours: the fog on what the sea mirrors (docs/r2d/sky.md, "The brown wall in the sea")
    bool haze_half = false;  // ours: the haze in half of the pixels (docs/r2d/reborn-ops-speed.md, "The haze in half of the pixels")
    bool snow_half = false;  // ours: that pass in half of the pixels (docs/r2d/sky.md, "The lying snow in half of the pixels")
    // Ours: the fog works out what the scene becomes and writes it into another image, so the scene is not copied
    // first.
    bool fog_beside = false;
    bool fog_lean = true;  // ours: the fog's variants leave out more than the original's (docs/r2d/sky.md, "What the fog costs")
    bool cloud_full = false;  // (tests, D624) the whole clouds' march this frame, not its variant
    bool variants_wait = false;  // ours, for the tests: a variant is waited for, so no picture hangs on how fast it is made
    bool air_lean = true;  // ours: the air's volume holds what is read of it, the glow has a copy less (the picture is the same)
    // The march asks the map of where the clouds can be (cloud_reach.h), and works out less for a sample (CV_SHORT in
    // weather/shaders.py). The picture is the same.
    bool cloud_reach = true;
    bool cloud_tiles = false;  // ours: and leaves out the empty steps before and behind all cloud, by tiles (cloud_reach.h)
    bool cloud_long = false;  // (tests) the map and yet all of a sample
    bool clear_sky = true;  // under a sky without any cloud the clouds are not marched. The picture is the same
    // Ours: the clouds' shadow map is made by the clock, a tenth of a second for each, and in even shares of its rows a
    // frame. The original makes all of it in every third frame (docs/r2d/sky.md, "The clouds' shadow map, evenly").
    bool cloud_shadow_even = false;
    bool cloud_shadow_slow = false;  // and a fifth of a second for each, unless the light turns fast (reborn-ops-speed.md)
    bool cloud_light_slow = false;   // with small_by_clock: the clouds' light store 15 times a second in heavy weather
    bool cloud_light_lean = false;   // no looks toward a low light in a storm once the sun is down (LEAN_LOW_SUN)
    double cloud_shadow_clock = -1.0;  // (tests) the clock for it, seconds; under 0 the PC's
    // Ours: the clouds' light store, the sky's table and what is read back at the eye are made 30 times a second,
    // not in every frame (docs/r2d/reborn-ops-speed.md, "By the clock").
    bool small_by_clock = false;
    // (tests) Ours drawn wrong on purpose, so that a comparison shows that it has ours on one side and not on the other:
    // 1 the leaner fog, 2 the lying snow's own pass, 4 the march with the map, 8 every sky called one without clouds.
    uint32_t spoiled = 0;
    bool cloud_storm_kept = false;  // ours, and the original's way: the storm's part stays in the march without a storm
    bool cloud_history_depth = true;  // D651 (native_x_renderer_cloud_history_depth)
    bool checker_clouds = false;  // half the cloud texels marched a frame (native_x_renderer_cloud_checkerboard)
    bool cloud_haze_steps = false;  // ours: fewer steps of the clouds' march behind thick haze (HAZE_STEPS in shaders.py)
    bool shafts_in_haze = false;    // ours: no far rain behind haze that hides it (LEAN_FOG in shaders.py)
    bool checker_storm = false;   // ours: only the clouds, for a closed storm; the rain's far shafts keep all their steps
    bool wet_gloss = true;  // D433: the wet ground's gloss (native_x_renderer_wet_gloss; kFogPS's flag 1024)
    // D434, D437: what the weather's particles drew last frame (1 the near rain, 2 the near snow): kFogPS's flags 2048
    // and 4096, its own near streaks and flakes left out.
    int particles_drawn = 0;
    bool wall_runoff = true;   // D436: the walls' run-off (native_x_renderer_wall_runoff; kFogPS's flag 32768)
    bool snow_buildup = true;  // D438: the snow's build-up (native_x_renderer_snow_buildup; kFogPS's flag 65536)
    bool smooth_ground = true;  // D442: the ground's maps read smoothly (native_x_renderer_smooth_ground; flag 262144)
    // D447 to D450: the surface weather's mask (DrawPath::DrawSurfaceMask, the scene's size; null: none this frame):
    // r foliage the snow dusts, g roads it keeps off, b the grass drawn white; and the switches that read it.
    gfx::ITextureView* surface_mask = nullptr;
    bool grass_neutral = true;  // D447 (native_x_renderer_snow_grass_neutral; flag 1048576)
    bool grass_match = true;    // D448 (native_x_renderer_snow_grass_match; flag 2097152)
    bool foliage_dust = true;   // D449 (native_x_renderer_snow_foliage; flag 4194304)
    bool snow_roads = true;     // D450 (native_x_renderer_snow_roads; flag 8388608)
    bool roads_smooth = true;   // D456 (native_x_renderer_snow_roads_smooth; precip_c.x's 2): the mask's mips made, read smoothly
    float grass_white = 0.0f;   // D428's white on the grass now (0 to 1), for D447 and D448
    bool grass_blades = true;   // D526 (native_x_renderer_snow_grass_blades; precip_c.x's 32768): the mask's white grass
                                // kept at any height over the ground (not taken for the ground seen through a card)
    bool snow_one_look = true;  // D538 (native_x_renderer_snow_one_look; precip_c.x's 65536): no flakes of the fog pass's own beside the particles
    bool ground_haze = true;    // D535 (native_x_renderer_snow_ground_haze; precip_c.x's 262144): yellow ground greyed
    bool ground_haze_white = false;  // D543 (native_x_renderer_snow_ground_haze_white; precip_c.x's 524288): D535 toward the snow's white
    bool grass_lift = true;     // D534 (native_x_renderer_snow_grass_lift; precip_c.x's 131072): D448 two ways
    // D446: the drops' rings where the puddles' splashes were born (WeatherParticles::RingsView; null: none), and
    // whether the fog pass draws them in place of the ripple flipbook near the eye.
    gfx::IBufferView* ring_cells = nullptr;
    bool impact_rings = false;
    bool wall_beads = true;  // D453: rain's beads on wet walls, windows and the sides of things (native_x_renderer_window_rain)
    bool runoff_keep_out = true;  // D475: none of the walls' film or beads where the surface mask's alpha is set
    bool kit_only = true;  // D479: one implementation per effect: the older rain rings off where the kit's draw
    bool puddle_ground_only = true;  // D481: no puddles where the surface mask's alpha is set (vehicles, fences, foliage)
    bool darken_only_cloth = true;  // D485: where the surface mask's alpha is a half (the sandbags), the darkening only
    bool snow_kit_textures = true;  // D494: the lying snow from the kit's CC0 snow textures (native_x_renderer_snow_kit_textures)
    bool snow_brighter = false;  // D499 (off: not yet an improvement looking down): full cover lit by the sky's hemisphere, its cap with the sky's light; the kit's tiles without repeats (native_x_renderer_snow_brighter)
    bool snow_even = true;  // D500: full cover lit by its sky through the snowfall's veil, none of the ground's texture; the kit's cover alone (native_x_renderer_snow_even)
    bool wind_fog = false;   // D503: the original's wind fog (native_x_renderer_wind_fog), from the ground fog's fluid
    float wind_fog_shift[2] = {};  // D503: its billows' shift beyond the fluid's drift (m; the real wind's, wrapped)
    float dust = 0.0f;  // D548: the dust in the air, 0 to 1 (the match's climate: native_x_renderer_dust)
    bool snow_deck_light = false;  // D642: the snow only a speckle where the surface mask's alpha is 0.2 (carriers' decks)
    bool snow_off_vehicles = false;  // D504: no lying snow where the surface mask's alpha marks a vehicle (0.8)
    bool snow_edges_soft = false;   // D646: the snow's edge on coarse models blended over the faces within 0.45 m
    bool snow_in_world = false;   // D668: the lying snow from maps of the world (block_c.w's 1)
    bool grass_speckle = false;   // D669: the grass speckled, not white (block_c.w's 2)
    gfx::ITextureView* road_map = nullptr;  // D668: the roads seen from above (null: none)
    bool snow_open_above = false;   // D647: no snow on a face with something close over it
    bool snow_tops_soft = false;     // D508: the snow on what stands found from the blocker map's four texels, blended
    bool snow_march = false;  // D501: the lying snow's parallax through the trail field, its trodden normal and rims (native_x_renderer_snow_march)
    bool snow_shelter_soft = true;  // D498: the shelter map read softly, open-now left to the fog pass (native_x_renderer_snow_shelter_soft)
    bool snow_shelter = true;  // D495: the snow's shelter map: it builds up again where a roof went (native_x_renderer_snow_shelter)
    bool opening_runoff = true;  // D467: more run-off down a wet wall under an opening (native_x_renderer_opening_runoff)
    bool soft_cover = true;  // D445: the cover's edges soft on walls and under the snow (native_x_renderer_soft_cover; flag 524288)
    bool rain_rings = true;    // D435: the rain's rings on the puddles and the sea (D446) (native_x_renderer_rain_rings; kFogPS's flag 131072)
    bool skip_hidden_clouds = true;  // the clouds' march passes over the rays the scene hides (false: all, for comparisons)
    uint32_t width = 0, height = 0;           // the view's part of the colour, in its pixels
    // The camera, as night.h's: the view's 0 to 1 coordinate to NDC (uv * xy + zw), the world from clip x, y and w
    // (world = inverse x ((x, y, w) - t), rows), and the eye.
    float to_ndc[4] = {};
    float inverse[3][3] = {};
    float inverse_t[3] = {};
    float eye[3] = {};
    // Clip x, y and w from a world direction (the camera's matrix, its rows for x, y and w): where this frame's
    // clouds are in the next frame's view.
    float forward[3][3] = {};
    double hour = 13.0;         // the time of day, 0 to 24
    float sun_azimuth = 135.0f; // where the sun stands at noon, degrees from the world's +z toward +x
    float coverage = 0.45f;     // how much of the sky the clouds take, 0 to 1
    float exposure = 1.0f;      // the sky's light in the view's own units
    double seconds = 0.0;       // the world's time: the clouds drift with it
    double evolve = 0.0;        // the clouds' forming clock: Beachhead's, 1 a second at its full generation speed
    float weather = 0.0f;       // 0 fair to 1 heavy overcast: more and denser cloud, a greyer sky, less sun
    // D208: the hurricane (storm.h): the weather outside it (the clouds' cover away from it), and its two vectors for
    // the clouds (storm::kGlsl's a and b). `weather` is the weather where the eye is.
    float weather_outside = 0.0f;
    float match_weather = 0.0f;  // the match's own weather (the hurricane's stage): the lightning
    uint32_t ground_clears = 0;  // D640: counts ClearGroundWeather: each wipes the rain map's wetness and lying snow
    uint32_t world_snaps = 0;    // D221: counts the world's jumps to a new round (SnapWorld): each dries the last one's rain
    float storm_a[4] = {}, storm_b[4] = {};
    // D229: the storm made of the sky's clouds by the fluid: x 1 while it is, y the flow map's phase a's share (b's
    // the rest), z the fields' width in rain shields (round the storm's centre), w how open the eye is (0 to 1); the
    // flow map (FluidSim::Clouds: two phases' offsets, the domain's units, a rain shield 1,000) and the convection
    // (FluidSim::Convection, r; null: none).
    float storm_c[4] = {};
    gfx::ITextureView* storm_cloud = nullptr;
    // D232: the clouds' mass as particles (cloud_mass.h: how much cloud is where, as the weather map's cover; null:
    // none) and its place: the world's x and z of its first cell's corner, and its size in metres.
    gfx::ITextureView* cloud_mass = nullptr;
    float cloud_mass_origin[2] = {}, cloud_mass_size = 0.0f;
    gfx::ITextureView* storm_conv = nullptr;
    // D234: the planes' wakes through the clouds: up to kWakeSegments pieces of their paths, each its two ends in the
    // world (x, y, z) and how long ago the plane was at each (seconds): a, age a, b, age b.
    static constexpr int kWakeSegments = 24;
    float wake[kWakeSegments][8] = {};
    int wake_count = 0;
    float fog = 0.0f;           // the distance fog, 0 to 1
    float map_area[3] = {0.0f, 0.0f, 1200.0f};  // the level's middle (x, z) and reach (renderer SetMapArea): Wake Island's show
    float ground_fog = 0.0f;    // the ground fog, 0 to 1
    float ground_fog_height = 0.5f;  // D231: the surface fog's depth, metres
    float ground_fog_sparse = 0.7f;  // D231: how sparse its patches are, 0 everywhere to 1 a few
    float ground_fog_reach = 14.0f;  // D231: how high over the sea it reaches, metres (low ground only)
    // D231: the level's terrain (terrain.h's TerrainFrame: its heightmap, how the world lies on it, its size and how
    // its texels are read), for the ground under what is seen; null: not known, no surface fog.
    gfx::ITextureView* terrain = nullptr;
    float terrain_scale[4] = {}, terrain_offset[4] = {}, terrain_uv[4] = {};
    float terrain_size = 0.0f, terrain_decode = 0.0f;
    // D231: the ground fog pushed about (ground_fog.h's field: b how much of the fog is there, 1 at rest; null: none)
    // and its place: the world's x and z of its first texel's corner, and its size in metres.
    gfx::ITextureView* ground = nullptr;
    float ground_origin[2] = {}, ground_size = 0.0f;
    // D267, third step: the field's other half (how much fog, how stirred, inside a room), and its billows' two carried
    // layers (GroundFog::Flow): their ages (s), layer 0's weight, their shifts in the noise (m), the wind (m/s); 1 to
    // read the billows through them (0: one drifting read, for a comparison).
    gfx::ITextureView* ground_amount = nullptr;
    float ground_flow[10] = {0.0f, 4.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    float wind = 0.3f;          // 0 calm to 1 a gale: how far the rain leans
    float depth_near = 0.1f;    // the view's stored depth is this over the distance along the view
    float cloud_height = 250.0f;  // the cloud base over the sea, metres (D293: 450 before)
    float cloud_lift = 0.0f;      // a developer's check: the clouds seen as from this much higher
    // The rain's cover ("Make it so rain is blocked when indoors or under cover", 14 Nov 2026): the game's shadow map
    // (DrawPath::ShadowMap: a layer for each of three cascades, each with its transform from the world). What it
    // shadows is under something along the light, and gets no rain. Null: no cover known.
    gfx::ITextureView* cover = nullptr;
    float cover_m[3][3][4] = {};
    // D222: the buildings' rooms (NightRoom) drawn brighter at night in the fog pass, their lifts times `room_amount`
    // (0: none; the cycle's dark times the player's setting). The nearest kMaxRooms in view are taken.
    const api::NightRoom* rooms = nullptr;
    uint32_t room_count = 0;
    float room_amount = 0.0f;
    bool room_debug = false;
    // The world's farthest depth partition, where its stored depth is not 0.1 / distance: there (stored depth from [2]
    // down) it is [0] / distance + [1]. [2] 0: none known (0.1 / distance everywhere).
    float room_depth[3] = {};
    int debug = 0;              // 1: the sky's pixels in one flat colour (which pixels are taken)
  };
  ~Sky();
  // Starts making the noise volumes (on a thread of its own: a few seconds).
  bool Load(gfx::IRenderDevice* device);
  // False until the noise is made, and when the pass could not be set up.
  bool Apply(gfx::IDeviceContext* context, const Inputs& in);
  // The fog over the view's colour by its depth (debug 4: the distance in bands, 5: the height over the sea).
  // D284: how bright the sun's disc is drawn in the view (its luminance in the scene's own units, the exposure in
  // it), from the last view's constants; 0 at night or before any.
  float SunDiscLight() const;
  // Ours: `other` gives another image of color's size and format, or null. With fog_beside the scene is in it
  // afterwards, as fog_moved says; without one the fog is drawn into an image of its own and copied back.
  bool Fog(gfx::IDeviceContext* context, const Inputs& in, const std::function<gfx::ITexture*()>& other = {});
  bool fog_moved() const { return fog_moved_; }
  // The pass's flags (fog_ps.glsl's FOG_FLAGS, D2212), but for the planar reflection's: most of them stand in the
  // settings, so the pass's variants can be made before it draws. `mask`: there is a surface mask.
  static uint32_t FogFlags(const Inputs& in, bool mask, bool horizon_haze);
  // This frame's clouds (Apply's) over what the view's depth holds, where that is inside or behind them.
  bool CloudsOver(gfx::IDeviceContext* context, const Inputs& in);
  // Rain on the lens ("a quality camera or glass droplet effect", 14 Nov 2026), over the finished view: beads that
  // come and go and drops that run down, each bending the picture behind it. How wet the lens is builds up while the
  // eye stands in the rain and dries under cover (Fog keeps it). Written for this project: the well-known Shadertoy
  // ones are CC BY-NC-SA, not ours to take.
  // D191: the window glass's reflection, drawn with the lens: the panes' depth (DrawPath::DrawGlassMask), the world's
  // depth from before the first person weapon and the view's depth at its end, each with its share of its texture.
  struct GlassInputs {
    gfx::ITextureView* mask = nullptr;
    gfx::ITextureView* world_depth = nullptr;
    gfx::ITextureView* view_depth = nullptr;
    float world_uv[2] = {1.0f, 1.0f}, view_uv[2] = {1.0f, 1.0f};
    bool cockpit = false;  // D195: the player sits in a vehicle: the drops on its glass only (the depths, no mask)
  };
  // D480: a copy of the view's colour as it is now (the lens pass's own copy, reused: the lens copies again after), for
  // the weather particles' clear water to bend; null when it cannot be made.
  gfx::ITextureView* SceneCopyNow(gfx::IDeviceContext* context, gfx::ITexture* color);
  // Ours: `other` gives another image of color's size and format, or null. The lens is drawn into that one then, from
  // `color`, without a copy of the view before it, and lens_moved says that the view is in it now.
  bool Lens(gfx::IDeviceContext* context, gfx::ITexture* color, uint32_t width, uint32_t height, bool drops = true,
            const GlassInputs* glass = nullptr, const std::function<gfx::ITexture*()>& other = {});
  bool lens_moved() const { return lens_moved_; }
  // Waits for what Load left to its threads: before the device goes.
  void FinishLoading() {
    puddles_.Load(device_);
    if (noise_thread_.joinable()) noise_thread_.join();
  }
  // Water on the lens without rain too ("when running across or jumping into the water", 14 Nov 2026): running with
  // the eye under 1.1 m over the sea (wading) splashes it, drying in 3 seconds; the eye at the water (jumped in, gone
  // under) soaks it, drying in 5.
  float lens_wet() const { return std::max(lens_wet_, splash_wet_); }
  float sway() const { return sway_; }
  // D451: the drops and runs on the lens from its CC0 textures (native_x_renderer_lens_textured); D452: frost on the
  // lens in snow (native_x_renderer_lens_frost). frost(): how frosted it is now (0 to 1).
  // D455: the frost as a frosted layer, unbent, only in heavy snow and more in wind (native_x_renderer_lens_frost_layer).
  // D458: the lens's drops sparse and larger (native_x_renderer_lens_sparse).
  void SetWeaponWetPlain(bool on) { weapon_plain_ = on; }
  void SetStormEdgeSoft(bool on) { edge_soft_ = on; }
  void SetFrostSpec(bool on) { frost_spec_ = on; }
  void SetFrostMeasured(bool on, bool bend) { frost_measured_ = on, frost_bend_ = bend; }  // D505
  void SetLensLooks(bool textured, bool frost, bool frost_layer, bool sparse) {
    lens_textured_ = textured, lens_frost_on_ = frost, frost_layer_ = frost_layer, lens_sparse_ = sparse;
  }
  // Ours: false works every drop on the lens out to its end, as the original does, also where there is none. The picture
  // is the same. To be said before the lens is drawn for the first time, or when the card is done with it.
  void SetLensLean(bool on) {
    if (on != lens_lean_) lens_pso_.Release(), lens_srb_.Release();
    lens_lean_ = on;
  }
  float frost() const { return frost_; }
  // D222: a close strike's shove on the view, from its thunder's arrival for about a second and a half.
  bool shoving() const;
  // D190: the sky's zenith and horizon as the view shows them (exposure in), greyed by the clouds' cover, from the
  // last frame's constants; false before there are any.
  bool SeaSkyColours(float zenith[3], float horizon[3]) const;  // D189: a strong storm's sway now (0 to 1)
  // D205: the sea's height as read from the view (ReadSea); false before it is known.
  bool SeaLevel(float* sea) const {
    if (sea_known_) *sea = sea_;
    return sea_known_;
  }
  // A wet copy of a texture of the first person weapon's (DrawPath::WetRequest), into `to` (RGBA8, the same size; RGBA16F
  // over the player's weapon skin, weapon_skin.h):
  // darker, with beads of water, `count` of them showing by `show`; tint: drawn red instead (a developer's check).
  // D470: the weather on the weapon's or a vehicle's surface in its mesh's own space (native_x_renderer_wet_surface_model):
  // the mesh's frame baked into the texture's space (wet_bake.h; null views: none, beads only), the world's down in it,
  // the texture's coordinates a metre of the mesh, a weapon's or a vehicle's, and the layers' amounts (wet, frost,
  // dust, snow: only the wet one drawn now).
  struct WetSurface {
    gfx::ITextureView* a = nullptr;
    gfx::ITextureView* b = nullptr;
    float down[3] = {0.0f, -1.0f, 0.0f};
    float uv_per_metre = 1.0f;
    bool weapon = true;
    float layers[4] = {};
    float eye[4] = {0.0f, 0.0f, 0.0f, 0.0f};  // D482: the eye in the mesh's frame, w the reach kept clear (0: none)
    int mode = 3;  // misc.x: 1 D470's flat layer, 2 D473's raised one, 3 D477's (D217's beads and runs in metres)
    uint32_t version = 0;  // of the two views' maps
  };
  // Ours: with what a copy was drawn last. Only the runs move in it: while all of this but the clock, the rain and the
  // mesh's down stays, just the texels are drawn that a run is on now or was on then. {}: all of it is drawn.
  // Ours: a copy's first levels one by one (WetLevels).
  struct WetLevelViews {
    gfx::ITexture* of = nullptr;
    gfx::RefCntAutoPtr<gfx::ITextureView> read[4], write[3];  // (the last to read is all from the fourth level on)
  };
  struct WetKept {
    bool whole = false, skin = false, vehicle = false, relief_only = false, plain = false;
    float count = 0.0f, show = 0.0f, rain = 0.0f, clock = 0.0f;
    WetSurface surface;
    WetLevelViews views;
  };
  // D2203: relief, the shader's relief of `from` once read back (WetRelief; null: not known yet); timeless (if not null)
  // set to 1 when this copy is the same at any time (it does not read the clock: the shader's branches that pass the
  // texture through, and its beadless hands' darkening), 0 when it moves with the clock, -1 when it depends on the
  // relief and that is not known yet.
  // Ours: `levels`: the smaller levels are not made here, the caller makes those of all copies of a frame together.
  bool WetCopy(gfx::IDeviceContext* context, gfx::ITextureView* from, gfx::ITexture* to, float count,
               float show, bool tint, double seconds, bool skin, bool vehicle = false, bool relief_only = false,
               const WetSurface* surface = nullptr, const float* relief = nullptr, int* timeless = nullptr,
               WetKept* kept = nullptr, std::vector<gfx::ITextureView*>* levels = nullptr);
  // Ours: false draws a wet copy with the original's program, and all of it each time. As SetLensLean.
  void SetWetLean(bool on) {
    if (on != wet_lean_) wet_pso_.Release(), wet_srb_.Release(), wet_hdr_pso_.Release(), wet_hdr_srb_.Release();
    wet_lean_ = on;
  }
  bool wet_levels_lean() const { return wet_levels_lean_; }
  void SetWetLevelsLean(bool on) { wet_levels_lean_ = on; }  // (off: all small levels made anew for each run)
  gfx::ITexture* wet_squares() const { return wet_squares_.picture; }  // (for the test)
  // How many programs of the clouds and the haze are being made on other threads; until one is there, a wider one draws in
  // its place, and rounds otherwise. (For the test.)
  int programs_being_made() const;
  // D2203: the wet copy shader's relief of `from` (textureLod(srcTex, vec2(0.5), 16.0) with its sampler) drawn into
  // a 1x1 float target and copied into `staging` (made when null), for the CPU to read once the GPU is past it.
  bool WetRelief(gfx::IDeviceContext* context, gfx::ITextureView* from, gfx::RefCntAutoPtr<gfx::ITexture>& staging);
  // How wet what is held in the hand is: it builds up in twelve seconds of rain on the eye (at once when the eye
  // goes under the sea) and dries in thirty. How many beads (the most there were), and how strongly they show.
  float weapon_wet_count() const { return weapon_peak_; }
  void SetLensRain(float rain) { lens_rain_ = rain; }  // (for the test of the wet copies, which has no frames of the sky)
  // D302: how much snow lies where the eye is (0 to 1, the rain map's cover read back; 0 before any).
  float SnowHere() const { return snow_here_; }
  // D428: whether it snows on this map (0 to 1: the snow's share of what falls, from the temperature, times whether
  // anything falls on the map: the rain set, the rain cells' state, a storm, or the rain at the eye), as the last fog
  // pass found it, and when (the renderer fades the grass's white to it, and to none when it is old).
  float SnowGrassTarget() const { return snow_grass_; }
  std::chrono::steady_clock::time_point SnowGrassAt() const { return snow_grass_at_; }
  // D302: how hard snow falls where the eye is (0 to 1: the rain map's at the eye read back, times the snow's share).
  float SnowFallingHere() const { return rain_here_ * snow_share_now_; }
  float RainOrWetHere() const { return std::max(rain_here_, wet_here_); }  // D475
  float weapon_wet_show() const { return weapon_peak_ > 0.0f ? std::clamp(weapon_wet_ / weapon_peak_, 0.0f, 1.0f) : 0.0f; }
  // D229: the clouds' weather map and where it was last drawn: its view, the sky's drift (its units) and the world's
  // metres a unit of the sky's (the clouds' scale); false before the clouds have been drawn.
  bool CloudMap(gfx::ITextureView** weather, float drift[2], float* scale) const;
  const CloudReach& cloud_reach() const { return reach_; }  // ours, for the tests
  // Likewise: what the last frame took the ground for, and what the sky keeps from one frame to the next.
  bool dry_world() const { return dry_world_; }
  bool rainless_world() const { return rainless_world_; }
  float wet_most() const { return wet_most_; }
  gfx::ITexture* rain_map() { return rain_map_made_ ? rain_map_[rain_map_now_].RawPtr() : nullptr; }
  gfx::ITexture* cloud_shadow_map() { return cloud_shadow_[cloud_shadow_now_]; }
  uint64_t half_hazes() const { return half_hazes_; }  // ours, for the tests: hazes drawn in half of the pixels
  uint64_t light_shares() const { return light_shares_; }  // ours, for the tests: how often a share of the clouds' light was made
  uint32_t cloud_shadow_share() const { return cloud_shadow_share_; }  // ours, for the tests: the rows of it that the last frame made
  gfx::ITexture* cube_faces() { return sky_cube_atlas_; }
  // D293: the cloud layer's top over the sea, metres, as last drawn (its size is apart from its base's height now);
  // false before the clouds have been drawn.
  bool CloudTop(float* top) const {
    if (cloud_known_) *top = cloud_top_;
    return cloud_known_;
  }
  // D234: the clouds' shape volume (its view), their cover and forming clock as last drawn; false before then.
  bool CloudShape(gfx::ITextureView** shape, float* coverage, float* evolve) const;
  // Whether these inputs give the fog anything to draw.
  static bool FogWanted(const Inputs& in);
  // D304: the rain's and the snow's blocker map: what stands over each place round the eye, seen from above along the
  // way the rain or the snow falls, the world's draws drawn again (DrawPath::DrawBlockers). The fog pass's cover from it
  // (Covered, CoverHeight: the streaks, flakes, rings, kick-up, the wet look and the snow lying, and the eye's cover for
  // the lens, the rain's sound and what is held) where it reaches; the game's shadow map as before past it.
  // BlockerDue: whether this frame's draws are to be kept for it (it rains or snows, or the ground is wet or snowy, and
  // it is made this frame: every few). BlockerTarget: its targets (the depth cleared to 0 by the caller), the matrix
  // the draws are drawn through (rows) and its size; false: none made now. BlockerDrawn: how many were drawn into it (0:
  // the last one kept).
  // D306: made a slice of its draws a frame over BlockerSlices() frames (BlockerSlice(): this frame's), into the map not
  // read, read once whole: BlockerTarget's `fresh` true on a map's first slice (the caller clears it then), the same
  // place and targets for the rest; BlockerDrawn after each slice (even of none).
  // D434: what the weather's GPU particles read of the world round the eye, from the fog pass's last constants: the
  // blocker map's place (block_a to block_c) and its depth (null: none), the rain and the snow falling at the eye,
  // the ground's soaking there, the wind (its way, its speed), the light for drops and flakes (the haze's, the sun's:
  // exposed as the scene is). False before the fog pass has run.
  struct ParticleWorldNow {
    float block[3][4] = {};
    gfx::ITextureView* blocker = nullptr;
    float rain = 0.0f, snow = 0.0f, wet = 0.0f;
    float wind_way[2] = {}, wind_speed = 0.0f;
    float ambient[3] = {}, sun[3] = {}, fog[4] = {};
    float snow_fog[3] = {};  // D502: the original's Ambient Fog Color (AmbientFogColor), exposed as the scene is
    gfx::ITextureView* puddle_noise = nullptr;  // D433's puddles' noise (null: none)
    bool puddles = false;                            // the fog pass draws D433's puddles
  };
  bool ParticleWorld(ParticleWorldNow& out) const;
  // D1951: how many times the fog pass has set its constants (ParticleWorld's), so a caller can tell whether they are
  // this frame's: once the fog pass stops (the sky and the weather system off, as on a Classic server) they are the last
  // world's, its snow or rain still falling in them.
  uint64_t FogConstantsMade() const { return fog_constants_made_; }
  // D503: the wind at the eye as the fog pass last had it (m/s, x y z); false before the first pass.
  bool WindNow(float out[3]) const;
  bool BlockerDue(uint64_t frame) const;
  uint32_t BlockerSlice() const { return blocker_slice_; }
  uint32_t BlockerSlices() const;
  bool BlockerTarget(const Inputs& in, gfx::ITextureView** color, gfx::ITextureView** depth, double to_map[16],
                     uint32_t* size, bool* fresh);
  // (D643: `missing` the draws it should have had whose pipelines were not ready: such a map is not read, the last one
  // kept, for a second at most.)
  void BlockerDrawn(uint32_t drawn, uint32_t missing = 0, gfx::IDeviceContext* context = nullptr, const Inputs* in = nullptr);
  // D668: no slice this frame (the view shows no terrain to place its draws by): the last map stays.
  void BlockerHold();

 private:
  bool MakeTextures();
  bool Ready();
  void Fill(const Inputs& in, struct SkyConstantBlock& k);
  void FillBolt(const Inputs& in, struct SkyConstantBlock& k, float weather, float sea, float scale);  // D192
  uint64_t said_bolt_ = 0;
  void ReadSea(gfx::IDeviceContext* context);
  void ProbeCloudAtEye(gfx::IDeviceContext* context, const struct SkyConstantBlock& k, bool due);  // D269
  void DrawCloudShadow(gfx::IDeviceContext* context, struct SkyConstantBlock& k, const Inputs& in);  // D275
  uint32_t CloudShadowShare(const struct SkyConstantBlock& k, const Inputs& in);
  bool SoftenCloudShadow(gfx::IDeviceContext* context, const struct SkyConstantBlock& k);  // D289
  void DrawSkyTable(gfx::IDeviceContext* context, struct SkyConstantBlock& k, gfx::TEXTURE_FORMAT format,
                    bool small_by_clock, double seconds);  // D277
  // D290: the air's volume for the fog pass (kFroxelCS): its constants into `k` and what it needs made (false: none
  // this frame, k says so); then drawn, with `k` in the constants.
  bool PrepareFroxels(const Inputs& in, struct SkyConstantBlock& k);
  void DrawFroxels(gfx::IDeviceContext* context);
  gfx::ITexture* CloudShadowForFog();  // the clouds' shadow map as the fog pass reads it (D289: the soft copy)
  // D291: the sky-light cube: the sky as drawn, its clouds in it, in a small cube map with its mips, for the sea's
  // reflection of the sky out of the view. Its clouds are marched a face a frame (DrawSkyCubeClouds, after the view's
  // march, with `k` the view's constants), the sky laid over them into all six faces every frame (ComposeSkyCube, after
  // the sky's pass, `format` the view's); then the faces copied into the cube and its mips made.
  void DrawSkyCubeClouds(gfx::IDeviceContext* context, const struct SkyConstantBlock& k);
  void ComposeSkyCube(gfx::IDeviceContext* context, const struct SkyConstantBlock& k, gfx::TEXTURE_FORMAT format);
  gfx::RefCntAutoPtr<gfx::ITexture> sky_cube_, sky_cube_atlas_, sky_cube_clouds_, sky_cube_aux_, sky_cube_none_;
  NightTextures night_;     // D662: the stars and the moon's face, made on a thread by Load
  PuddleTextures puddles_;  // D433: the puddles' noise and ripples (data/puddles, CC0), made on a thread by Load
  uint32_t sky_cube_face_ = 0;
  // Ours: whether a thing that is made 30 times a second is due in this frame (Inputs::small_by_clock). `phase`: what of
  // its step has gone by at the start, so that they fall in different frames.
  struct Pace {
    double phase = 0.0, at = -1e9, owed = 0.0;
    bool due(bool on, double now, double rate = 30.0);
  };
  Pace cloud_light_pace_{0.0}, table_pace_{0.5}, probe_pace_{0.0}, fog_pace_{0.5};
  bool fog_beat_ = true;  // the rain's map and the snow's shelter count this pass of the haze
  bool cloud_light_due_ = true, table_shows_known_ = false;
  float table_shows_[8] = {};  // what the sky's table was last drawn for
  uint64_t light_shares_ = 0;
  bool sky_cube_ok_ = false;  // the cube holds a whole sky (its six faces composed once at least)
  std::chrono::steady_clock::time_point sky_cube_at_{};  // when it was last composed
  // D292: the clouds' light cache: how much cloud lies toward the light over each place of the layer round the eye, a
  // few of its rows made again each frame (PrepareCloudLight fills its constants, DrawCloudLight runs its compute
  // shader before the march); a texel of nothing for the march while there is none.
  bool PrepareCloudLight(const Inputs& in, struct SkyConstantBlock& k);
  void DrawCloudLight(gfx::IDeviceContext* context, const Inputs& in);
  gfx::RefCntAutoPtr<gfx::IShader> cloud_light_cs_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> cloud_light_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> cloud_light_srb_;
  gfx::RefCntAutoPtr<gfx::ITexture> cloud_light_, cloud_light_far_, cloud_light_none_;  // near, far volumes
  uint32_t cloud_light_row_ = 0;   // this frame's first row to make again
  uint32_t cloud_light_made_ = 0;  // frames of rows made since it was last all out of date (whole once every row's is)
  float cloud_light_eye_[3] = {}, cloud_light_dir_[3] = {};  // the eye (the layer's m) and the light it was made for
  bool cloud_light_this_ = false;  // made this frame (the march may read it)
  double cloud_light_at_ = -1e9;   // when it was last made (Inputs::seconds)
  uint64_t cloud_light_frames_ = 0;
  // D298: the rain map round the eye (kRainMapCS): how hard it rains on each place, from the clouds' own density, and
  // how wet its ground is, carried from map to map. Made every few fog passes (PrepareRainMap fills its constants and
  // reads back what it said at the eye, DrawRainMap runs its compute shader before the fog's draw); two by turns, the
  // last read for the wetness; a texel of nothing for the fog pass while there is none.
  bool PrepareRainMap(gfx::IDeviceContext* context, const Inputs& in, struct SkyConstantBlock& k);
  void DrawRainMap(gfx::IDeviceContext* context, const Inputs& in);
  gfx::ITexture* RainMapForFog();
  gfx::RefCntAutoPtr<gfx::IShader> rain_map_cs_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> rain_map_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> rain_map_srb_;
  gfx::RefCntAutoPtr<gfx::ITexture> rain_map_[2], rain_map_read_, rain_map_none_;
  int rain_map_now_ = 0;          // the latest made
  bool rain_map_made_ = false;    // one has been made (rain_map_[rain_map_now_] holds it)
  bool rain_map_this_ = false;    // to be made this frame
  bool rain_map_reset_ = true;    // no wetness carried into the next (a new round)
  float rain_map_at_[2] = {}, rain_map_last_at_[2] = {};  // the latest's first texel (whole texels) and the one before's
  float rain_map_eye_[2] = {};    // where the eye was in the copy read back (texels from the copy's first)
  int rain_map_wait_ = 0;
  uint64_t rain_map_frames_ = 0;
  std::chrono::steady_clock::time_point rain_map_time_{};
  float rain_here_ = 0.0f, wet_here_ = 0.0f;  // what the map said at the eye (read back)
  float rain_dry_rate_ = 0.0f;    // the drying's rate the last map was made with (1/s)
  float wet_most_ = 1.0f;         // ours: no place of the map is wetter
  bool dry_world_ = false;        // ours: no rain, no snow and nothing wet anywhere in this frame
  bool rainless_world_ = false;   // ours: no rain and no snow anywhere in this frame, the ground may be wet
  // D302: the snow: the cover the map said at the eye (read back), whether snow may lie anywhere in the map (any fell
  // this session, or the cover was set), the snow's share of what falls as the fog pass has it now (0 on the A/B's off
  // turns), and the rates the last map was made with (1/s).
  float snow_here_ = 0.0f;
  bool snow_ever_ = false;
  float snow_share_now_ = 0.0f;
  float dust_share_now_ = 0.0f;  // D548: the dust's share of what the wind carries (FogTintFor)
  float snow_grow_rate_ = 0.0f, snow_melt_rate_ = 0.0f;
  // D428: how white the grass is to be (SnowGrassTarget) and when that was found.
  float snow_grass_ = 0.0f;
  std::chrono::steady_clock::time_point snow_grass_at_{};
  void PrepareSnow(const Inputs& in, struct SkyConstantBlock& k, float sunshine, bool due);
  // D304: the blocker map (BlockerTarget): two by turns (the one being drawn and the last one drawn, read), each with
  // where it lies: the rain's lean (x, z a metre of fall), the height its lean is from, its middle (the leaned x, z),
  // a texel's width, its size, its lowest height and its height range.
  struct BlockerPlace {
    float lean[2] = {}, from = 0.0f, middle[2] = {}, texel = 0.5f, size = 0.0f, bottom = 0.0f, range = 1.0f;
  };
  gfx::RefCntAutoPtr<gfx::ITexture> blocker_depth_[2], blocker_color_;
  BlockerPlace blocker_place_[2];
  int blocker_now_ = 0;             // the last one drawn
  bool blocker_made_ = false;       // one has been drawn
  bool blocker_failed_ = false;
  bool blocker_wanted_ = false;     // the fog pass reads cover (rain, snow, wet or snowy ground), as the last pass had it
  float blocker_lean_[2] = {};      // the precipitation's lean as the last pass had it (x, z a metre of fall)
  uint32_t blocker_drawn_ = 0;      // the last one's draws
  // D306: the map being made a slice a frame: the next slice, the draws so far, its matrix, when its last slice was.
  uint32_t blocker_slice_ = 0, blocker_cycle_drawn_ = 0;
  double blocker_to_map_[16] = {};
  uint32_t blocker_cycle_missing_ = 0;                          // D643
  std::chrono::steady_clock::time_point blocker_held_from_{};  // D643: since when the last map is kept (none: not)
  std::chrono::steady_clock::time_point blocker_slice_at_{};
  // D668: what the last map had and the view has not shown since, carried into the new one (CarryBlockers): each slice's
  // view (rows giving the picture's u and v times w, and w, of a world's point).
  float blocker_views_[16][3][4] = {};
  bool blocker_carry_tried_ = false;
  gfx::RefCntAutoPtr<gfx::IPipelineState> blocker_carry_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> blocker_carry_srb_;
  gfx::RefCntAutoPtr<gfx::IBuffer> blocker_carry_constants_;
  void CarryBlockers(gfx::IDeviceContext* context, int from, int to);
  std::chrono::steady_clock::time_point blocker_at_{}, blocker_wet_at_{};  // when it was last drawn; when it last rained or snowed
  void BlockerConstants(const Inputs& in, struct SkyConstantBlock& k);  // the fog pass's (block_a to block_c), and what is wanted next
  // D305: the precipitation's fall (precip_a to precip_c): its clock, only counting on; the heights the streaks and the
  // flakes are counted from (the eye's, followed); the wind at the eye that leans them, followed.
  void PrecipClocks(const Inputs& in, struct SkyConstantBlock& k);
  double precip_step_ = 0.0;        // this pass's step of the rain's clock (s)
  double precip_clock_ = 0.0;       // the fall's clock (s, a step a pass of at most 0.025, wrapped at an hour)
  double precip_level_[2] = {};     // the heights the streaks and the flakes are counted from (m)
  double precip_eye_y_ = 0.0;       // the eye's height the last pass
  bool precip_level_set_ = false;
  float precip_wind_[2] = {};       // the wind at the eye followed (the match's of 1, world x and z)
  bool precip_wind_set_ = false;
  float wind_here_[2] = {};         // the wind at the eye this pass (PrepareWindMap: WindLocal's on the CPU)
  bool wind_here_now_ = false;
  double lens_runs_clock_ = 0.0;    // the lens's runs' clock (Lens: its drops' clock times the splash's pace)
  bool rain_here_known_ = false;
  std::chrono::steady_clock::time_point rain_here_at_{};
  // D299: the wind field round the eye (kWindMapCS): the wind the ground leaves at each place (its shelter, rises and
  // slopes) for the match's of 1, made again when the eye has gone a quarter of the map; the gusts on top are worked out
  // where it is read (kWindRead's WindLocal; WindHereNow on the CPU, from the map read back, for the wind's sound).
  bool PrepareWindMap(gfx::IDeviceContext* context, const Inputs& in, struct SkyConstantBlock& k);
  void DrawWindMap(gfx::IDeviceContext* context, const Inputs& in);
  // The terrain's heights as plain numbers, one filtered look each for the leaner haze (terrain_plain_cs). False: this card
  // cannot have them.
  bool DrawPlainHeights(gfx::IDeviceContext* context, const Inputs& in);
  gfx::ITexture* WindMapForFog();
  // D495: the snow's shelter map round the eye (kSnowShelterCS): 512 x 512 texels of 0.5 m, the snow that has fallen
  // on each place since it was last under cover (a destroyed roof's floor builds up again), made every 8th fog pass.
  void PrepareSnowShelter(const Inputs& in, struct SkyConstantBlock& k);
  void DrawSnowShelter(gfx::IDeviceContext* context, const Inputs& in);
  gfx::RefCntAutoPtr<gfx::IShader> shelter_cs_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> shelter_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> shelter_srb_;
  gfx::RefCntAutoPtr<gfx::ITexture> shelter_[2];
  bool shelter_made_ = false, shelter_this_ = false, shelter_failed_ = false;
  bool fog_texture_warned_ = false;  // D498 (a fog pass's texture not as WeatherSphere's texture_spec.txt says: logged once)
  int shelter_now_ = 0;
  // D503: the wind fog's constants (the fog pass draws it from the ground fog's fluid).
  void PrepareWindFog(const Inputs& in, struct SkyConstantBlock& k);
  // D501: the snow's trail field (SnowTrail, kSnowTrailCS): what the fog pass marches through.
  SnowTrail trail_;
  gfx::RefCntAutoPtr<gfx::IShader> trail_cs_;
  uint64_t shelter_frames_ = 0;
  float shelter_at_[2] = {};
  std::chrono::steady_clock::time_point shelter_time_{};
  gfx::RefCntAutoPtr<gfx::IShader> wind_map_cs_;
  gfx::RefCntAutoPtr<gfx::IShader> plain_cs_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> plain_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> plain_srb_;
  gfx::RefCntAutoPtr<gfx::ITexture> plain_heights_;
  gfx::RefCntAutoPtr<gfx::IBuffer> plain_constants_;
  const void* plain_of_ = nullptr;  // the heightmap it is of
  float plain_decode_ = -1.0f;
  uint32_t plain_row_ = 0;          // the next strip's first row
  gfx::RefCntAutoPtr<gfx::IPipelineState> wind_map_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> wind_map_srb_;
  gfx::RefCntAutoPtr<gfx::ITexture> wind_map_, wind_map_read_, wind_map_none_;
  bool wind_map_made_ = false, wind_map_this_ = false;
  float wind_map_at_[2] = {};            // its first texel (whole texels)
  const void* wind_map_terrain_ = nullptr;  // the heightmap it was made from
  // D301: the fog's glow (kGlowPS): the scene before the fog in a pyramid of blurs (13-tap downsamples, the first
  // weighted against fireflies; tent upsamples, each the mean of the levels under it), its up levels copied into the
  // mips of glow_ that the fog pass reads by each pixel's optical depth. Made only when the view holds fog.
  bool PrepareGlow(const Inputs& in, struct SkyConstantBlock& k);
  bool DrawGlow(gfx::IDeviceContext* context, const Inputs& in, const struct SkyConstantBlock& k, gfx::ITexture* scene);
  static constexpr int kGlowLevels = 6;
  gfx::RefCntAutoPtr<gfx::IShader> glow_ps_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> glow_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> glow_srb_;
  gfx::RefCntAutoPtr<gfx::ITexture> glow_down_[kGlowLevels], glow_up_[kGlowLevels], glow_;
  uint32_t glow_w_ = 0, glow_h_ = 0;
  bool glow_this_ = false, glow_failed_ = false;
  float wind_map_terr_[4] = {};          // and its size and how its texels are read
  uint64_t wind_map_frames_ = 0, wind_map_made_at_ = 0;
  int wind_map_wait_ = 0;                // fog passes until its copy is read back
  bool wind_copy_due_ = false;           // made since its last copy
  float wind_read_at_[2] = {}, wind_copy_at_[2] = {};  // the copy read back's first texel, the one on its way's
  std::vector<float> wind_cpu_;          // the copy read back (rgba a texel), empty before
  double wind_travel_ = 0.0;             // how far the air has gone (m): the gusts carried with it
  std::chrono::steady_clock::time_point wind_time_{};
  uint32_t wind_makes_ = 0;
  gfx::RefCntAutoPtr<gfx::IShader> froxel_cs_, froxel_lean_cs_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> froxel_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> froxel_srb_;
  gfx::RefCntAutoPtr<gfx::ITexture> froxel_[2], froxel_none_;  // two by turns; a texel of nothing
  gfx::RefCntAutoPtr<gfx::ITextureView> froxel_read_[2];  // the fog's look at them, each number where the original has it
  bool lean_air_ = false, froxel_lean_ = false, glow_lean_ = false;  // ours: two numbers a cell in place of four, the glow's copy
  int froxel_now_ = 0;
  bool froxel_drawn_ = false;  // drawn last frame (the next one blends with it)
  bool froxel_this_ = false;   // to be drawn this frame (PrepareFroxels)
  uint64_t froxel_frames_ = 0;
  float froxel_last_m_[3][4] = {}, froxel_last_ndc_[4] = {}, froxel_last_eye_[3] = {};
  // D296: the air in the world: its light by the view's cells (rgb) and what shows through (a), and its colour by
  // direction for the air past the volume's reach (made by the same pass, kFroxelCS, every frame it draws).
  gfx::RefCntAutoPtr<gfx::ITexture> air_volume_, air_columns_;
  bool air_this_ = false;  // the air is laid over the world this frame (k.air_a.x)
  gfx::IRenderDevice* device_ = nullptr;
  gfx::RefCntAutoPtr<gfx::IShader> vs_, cloud_ps_, resolve_ps_, sky_ps_, fog_ps_, sea_ps_, lens_ps_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> lens_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> lens_srb_;
  gfx::RefCntAutoPtr<gfx::ITexture> lens_copy_;
  gfx::TEXTURE_FORMAT lens_format_ = gfx::TEX_FORMAT_UNKNOWN;
  float lens_wet_ = 0.0f, lens_rain_ = 0.0f, splash_wet_ = 0.0f, splash_dry_ = 3.0f;
  float sway_ = 0.0f;            // D515: the wind's camera shake's amount now (0 none; 1.5 at wind 10 in the open)
  float shake_exposure_ = 1.0f;  // D515: 1 - shelter, faded over 0.55 s
  float edge_ = 0.0f;  // D194: the storm's blurred edges, apart from the shake
  bool lens_lean_ = true, lens_moved_ = false, wet_lean_ = true;
  bool lens_textured_ = true, lens_frost_on_ = true, frost_layer_ = true, lens_sparse_ = true;
  bool frost_spec_ = true;    // D464 (native_x_renderer_lens_frost_spec)
  bool frost_measured_ = false, frost_bend_ = false;  // D505 (native_x_renderer_lens_frost_measured, _bend)
  bool edge_soft_ = true;     // D460 (native_x_renderer_storm_edge_soft)
  gfx::RefCntAutoPtr<gfx::ITexture> wet_none_;  // D470: a black texel for the wet copy's textures it has not
  bool weapon_plain_ = true;  // D458 (native_x_renderer_weapon_wet_plain): the weapon's wet copy without beads  // D451, D452, D455, D458
  float frost_ = 0.0f;  // D452: the frost on the lens (forms in 8 s of snow on the eye, clears in 12)
  float lens_exposure_ = 0.0f, lens_drips_ = 0.0f;  // D451: how much the lens faces the rain; its runs (facing level)
  // D222: the close strike's shove: when it starts (the wall clock, seconds), how strong (0 to 1), which way across
  // the view the eye is pushed (+1 right), and the strike it came from (its time on the clouds' clock).
  double shove_start_ = -1e9, shove_strike_ = -1.0;
  double cloud_flash_at_ = -1e9;  // D223: when lightning last lit the clouds (the clouds' clock)
  float shove_amp_ = 0.0f, shove_side_ = 1.0f;
  void WatchShove(const Inputs& in);
  gfx::RefCntAutoPtr<gfx::IBuffer> no_rings_;  // D446: zeros, when the particles give none
  gfx::RefCntAutoPtr<gfx::ITexture> fog_scene_, no_scene_;  // D190: the scene before the fog
  gfx::RefCntAutoPtr<gfx::ITexture> no_storm_cloud_;  // D229: a texel of nothing while the fluid has none
  gfx::ITextureView* StormCloudView(const Inputs& in, bool conv = false);
  float cloud_drift_[2] = {}, cloud_scale_ = 1.0f;  // D229: the clouds' drift and scale as last drawn
  float cloud_top_ = 0.0f;  // D293: the layer's top over the sea, metres, as last drawn
  float cloud_coverage_ = 0.0f, cloud_evolve_ = 0.0f;  // D234: their cover and forming clock as last drawn
  bool cloud_known_ = false;
  // D637: the lying snow's own pass's two targets (sky.cpp's kSnowOutFormat), at the view's size.
  gfx::RefCntAutoPtr<gfx::ITexture> snow_out_[2];
  uint32_t snow_out_w_ = 0, snow_out_h_ = 0;
  gfx::RefCntAutoPtr<gfx::ITexture> haze_half_[2];  // ours: what the haze adds and keeps of the scene; the wet look's colours
  uint32_t haze_half_w_ = 0, haze_half_h_ = 0;
  bool haze_half_failed_ = false;
  uint64_t half_hazes_ = 0;
  bool snow_split_said_ = false;
  bool SnowOutTargets(uint32_t width, uint32_t height);
  // D269: the cloud at the eye (ProbeCloudAtEye): one pixel of the clouds' shader, read back; the buffeting from it.
  gfx::RefCntAutoPtr<gfx::ITexture> cloud_probe_[2], cloud_probe_read_;
  // D295: the world's light under the clouds: the light's probe (ProbeWorldLight: 8 x 8 texels of the clouds' shader
  // round the eye, read back) and the sky-light cube's smallest level read back (ReadSkyCubeLight), each a few frames
  // late; what they found, smoothed, is in sky.cpp's g_world_* for SkyLightUnderClouds and Fill.
  void ProbeWorldLight(gfx::IDeviceContext* context, const struct SkyConstantBlock& k);
  void ReadSkyCubeLight(gfx::IDeviceContext* context, const struct SkyConstantBlock& k);
  gfx::RefCntAutoPtr<gfx::ITexture> light_probe_[2], light_probe_read_, cube_light_read_;
  int light_probe_wait_ = 0, cube_light_wait_ = 0;
  uint64_t light_probe_frames_ = 0, cube_light_frames_ = 0;
  std::chrono::steady_clock::time_point light_probe_at_{}, cube_light_at_{};
  float clear_palette_[6] = {};  // the palette's horizon and zenith greyed by the weather alone (Fill), linear
  float cube_light_palette_[6] = {};  // the palette's horizon and zenith (view format) the read cube is set against, as copied
  // D275: the clouds' shadow map (DrawCloudShadow): two by turns, and a second target the pipeline wants.
  gfx::RefCntAutoPtr<gfx::ITexture> cloud_shadow_[2], cloud_shadow_aux_;
  int cloud_shadow_now_ = 0;
  // D289: its soft copy, what the fog pass reads (SoftenCloudShadow: blurred across into the half-way texture, then
  // down into this, then its mips), the blur's pass, and whether the soft copy holds the map in use.
  gfx::RefCntAutoPtr<gfx::ITexture> cloud_shadow_soft_, cloud_shadow_half_;
  gfx::RefCntAutoPtr<gfx::IShader> shadow_blur_ps_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> shadow_blur_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> shadow_blur_srb_;
  bool cloud_shadow_soft_ok_ = false;
  // D277: the physical sky's table (DrawSkyTable), two by turns.
  gfx::RefCntAutoPtr<gfx::ITexture> sky_table_[2];
  // D288: the air's tables drawn before it (what the air lets through; the light scattered again), two by turns
  // each; which of each pair holds the latest (the air's two, then the sky's).
  gfx::RefCntAutoPtr<gfx::ITexture> air_through_[2], air_many_[2];
  int table_now_[3] = {};
  // D288: the haze and the air's depth toward a low sun the air's tables were last drawn with (0: not since made),
  // and how many times they have been.
  float air_haze_ = 0.0f, air_deep_ = 0.0f;
  uint64_t air_drawn_ = 0;
  // D288: the sky's table a quarter turn round from the sun, by height (its 128 rows, linear), read back for the
  // palette (DrawSkyTable, Fill), and when it was last read.
  gfx::RefCntAutoPtr<gfx::ITexture> sky_side_read_;
  int sky_side_wait_ = 0;
  uint64_t sky_side_frames_ = 0;
  float sky_side_[128][3] = {};
  std::chrono::steady_clock::time_point sky_side_at_{};
  bool cloud_shadow_drawn_ = false;
  uint64_t cloud_shadow_frames_ = 0;
  float cloud_shadow_at_[2] = {};  // where the map in use was drawn (its middle)
  std::chrono::steady_clock::time_point cloud_shadow_time_{};  // and when (D278: the fog pass reads it while fresh)
  // Ours (CloudShadowShare): the constants that the map being made has from its first row on, how many of its rows are
  // there (0: none is being made), when it was begun and when the last frame was.
  std::shared_ptr<struct SkyConstantBlock> cloud_shadow_k_;
  uint32_t cloud_shadow_rows_ = 0, cloud_shadow_share_ = 0;
  uint64_t cloud_shadow_jumped_ = 0;  // the frame of the last map that a jump asked for
  double cloud_shadow_begun_ = 0.0, cloud_shadow_seen_ = 0.0, cloud_shadow_period_ = 0.1;
  int cloud_probe_wait_ = 0;
  uint64_t cloud_probe_frames_ = 0;
  std::chrono::steady_clock::time_point cloud_probe_at_{};
  float cloud_at_eye_ = 0.0f, cloud_buffet_ = 0.0f;
  std::vector<uint8_t> last_fill_;
  std::vector<uint8_t> last_fog_;  // D434: the fog pass's last constants (Sky::ParticleWorld)
  uint64_t fog_constants_made_ = 0;  // D1951: last_fog_ set so many times (FogConstantsMade)
 public:
  // D190: the sea's draws drawn again (DrawPath::DrawGlassMask, sea), for the fog pass's reflection: where the sea
  // is (its depth; 0 elsewhere), with its share of its texture. Null: the sea's plane alone.
  gfx::ITextureView* sea_mask = nullptr;
  float sea_mask_uv[2] = {1.0f, 1.0f};
  // D190: the picture just after the sea was drawn (DrawPath::sea_after, of the fog's own size; null: none): the
  // reflection only where the picture is still that, not over what see-through was drawn over the sea since.
  gfx::ITextureView* sea_after = nullptr;
  // Ours: the mask's second channel says how much of the sea shows through what was drawn over it since.
  bool sea_covered = false;
  // D190: the world's depth before the sea was drawn (the night's copy, pixel for pixel with the fog's picture; null:
  // none): how deep the water is, the reflection kept off the shallows where the sea's own wash runs up the shore.
  gfx::ITextureView* sea_floor = nullptr;
  // D252: the planar reflection (DrawPath::DrawPlanar: the world drawn again mirrored in the sea, of the scene's size,
  // sea_mask_uv its share as the mask's) and its depth (0 where nothing was drawn); null: the SSR march instead.
  gfx::ITextureView* planar = nullptr;
  gfx::ITextureView* planar_depth = nullptr;
 private:  // D191: the last constants Fill made (the view's), for the glass's reflection
  // Drying fades every drop away together ("The drying effect looks like it's reversing the droplets. The screen
  // effect should just fade away entirely", 14 Nov 2026): how many drops there are stays at the most there were
  // (the peaks) while what is left of the wetness against it is how strongly they show.
  float lens_peak_ = 0.0f, splash_peak_ = 0.0f;
  float weapon_wet_ = 0.0f, weapon_peak_ = 0.0f;
  uint32_t ground_clears_ = 0;  // D640: the last Inputs::ground_clears seen (DryForNewRound)
  uint32_t world_snaps_ = 0;  // D221: the last Inputs::world_snaps seen (DryForNewRound)
  void DryForNewRound(const Inputs& in);
 public:
  bool whole_colour_ = false;  // the developer's check 98 (WetCopy)
 private:
  gfx::RefCntAutoPtr<gfx::IShader> wet_ps_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> wet_pso_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> wet_relief_pso_;         // D2203
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> wet_relief_srb_;  // D2203
  gfx::RefCntAutoPtr<gfx::ITexture> wet_relief_target_;             // D2203: 1x1 RGBA32F
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> wet_srb_;
  // Ours: the numbers of the runs' columns, and the squares of a copy that are drawn again (wet_squares.glsl).
  struct WetTable {
    gfx::RefCntAutoPtr<gfx::ITexture> picture;
    gfx::RefCntAutoPtr<gfx::IPipelineState> pso;
    gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> srb;
    gfx::ITextureView* view() const { return picture->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE); }
  };
  static constexpr uint32_t kWetAsked = 512;  // so many squares a side at the most
  bool MakeWetTable(const char* name, const char* program, uint32_t width, uint32_t height, gfx::TEXTURE_FORMAT format,
                    WetTable& table);
  void DrawWetTable(gfx::IDeviceContext* context, WetTable& table, uint32_t width, uint32_t height);
  void MakeWetPipeline(gfx::TEXTURE_FORMAT format, gfx::IShader* vs, gfx::IPipelineState** out);
  static uint32_t WetSquare(const gfx::TextureDesc& desc,
                            gfx::ITextureView* place);  // a square's side in texels, 0: none
  bool AskWetSquares(gfx::IDeviceContext* context, const gfx::TextureDesc& desc, gfx::ITextureView* place,
                     uint32_t side);
  WetTable wet_columns_, wet_squares_;
  bool wet_squares_failed_ = false;
  // The first three small levels of a copy, only in the squares that were drawn. False: all of them are to be made.
  bool WetLevels(gfx::IDeviceContext* context, gfx::ITexture* to, WetLevelViews& views);
  gfx::RefCntAutoPtr<gfx::IPipelineState> wet_levels_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> wet_levels_srb_;
  bool wet_levels_failed_ = false, wet_levels_lean_ = true;
  gfx::RefCntAutoPtr<gfx::IPipelineState> wet_parts_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> wet_parts_srb_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> wet_hdr_pso_;  // a float copy's (the weapon skin's under the wetness)
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> wet_hdr_srb_;
  float last_eye_[3] = {};
  bool last_eye_valid_ = false;
  double lens_seconds_ = 0.0;
  // The rain's own clock (the fog pass's streaks, rings and splashes): this game's time, each pass's step at most a
  // thirtieth of a second, so it only ever runs forward, never jumps with the world's clock and never stops while
  // frames are drawn (Sky::Fog).
  double rain_clock_ = 0.0;
  std::chrono::steady_clock::time_point rain_clock_at_{};
  bool eye_open_ = true;  // the eye is not under cover (read with the sea's heights)
  std::chrono::steady_clock::time_point lens_at_{};
  gfx::RefCntAutoPtr<gfx::IPipelineState> cloud_pso_, resolve_pso_, sky_pso_, fog_pso_, sea_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> cloud_srb_, resolve_srb_, sky_srb_, fog_srb_, sea_srb_;
  gfx::TEXTURE_FORMAT fog_format_ = gfx::TEX_FORMAT_UNKNOWN;
  bool fog_whole_beside_ = false, fog_moved_ = false;  // ours: Inputs::fog_beside
  bool fog_whole_lean_ = false;  // ours: fog_pso_ is the leaner program with all of its parts but the lying snow
  // The sea's height: the view's lowest heights in a small target, copied out and read a few frames later.
  gfx::RefCntAutoPtr<gfx::ITexture> sea_target_, sea_staging_, no_cover_;
  uint32_t fog_frames_ = 0;
  int sea_wait_ = 0;
  std::deque<float> sea_seen_;
  float sea_ = 0.0f;
  bool sea_known_ = false;
  // The clouds over frames: each frame's march starts at another depth in each pixel, and the frames are blended
  // where the last one's clouds are seen now (by direction: they are far), which smooths the march's grain away.
  gfx::RefCntAutoPtr<gfx::ITexture> history_[2];
  // Where along each ray its cloud lies (the mean distance, half its extent and its beginning, each times how much
  // cloud there is, which is the third), marched and kept over frames with the clouds.
  gfx::RefCntAutoPtr<gfx::ITexture> where_, where_history_[2];
  // D913: with the checkerboard (Fast clouds), the march of the frame before (packed as clouds_ and where_, the other
  // parity), swapped with them after each resolve; prev_march_ while it is the frame just before's (prev_march_frame_,
  // its misc.x).
  gfx::RefCntAutoPtr<gfx::ITexture> clouds_prev_, where_prev_;
  bool prev_march_ = false;
  uint32_t prev_march_frame_ = 0;
  gfx::RefCntAutoPtr<gfx::IShader> over_ps_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> over_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> over_srb_;
  gfx::TEXTURE_FORMAT over_format_ = gfx::TEX_FORMAT_UNKNOWN;
  bool clouds_fresh_ = false;  // marched in this frame's view, not yet laid over its depth
  // Ours: for how many frames there has been no cloud at all (NoClouds). From kClearFrames on the marches, the blend over
  // frames, the light store and the shadow map are left as they are: they hold an empty sky.
  uint32_t clear_frames_ = 0;
  uint32_t froxel_lit_ = 0;  // ours: for how many frames no cloud has shaded any of the air (PrepareFroxels)
  static constexpr uint32_t kClearFrames = 4;
  bool clouds_over_ = false;   // D221: laid over the view this frame (the fog keeps the clouds' shadows off them)
  // D229: the frame (frames_) they were laid over in, and copies of the two textures laid, the fog's own (read straight
  // from the clouds' targets in the fog pass, the AMD driver's device was lost to a page fault as a storm's level
  // loaded, runs fstorm6f, bis_noback, bis_noread).
  uint32_t clouds_over_frame_ = 0;
  gfx::RefCntAutoPtr<gfx::ITexture> over_tex_[2];
  int over_laid_ = -1;        // D2213b: which of the two kept cloud pairs was laid over the view (the fog reads it)
  bool over_copied_ = false;  // D2213b: copied into over_tex_ first (a march or a new size would have changed it)
  void KeepLaidClouds(gfx::IDeviceContext* context, int written);
  float cloud_eye_[3] = {};
  bool cloud_eye_valid_ = false;
  float cloud_drift_then_[2] = {};  // D651: the clouds' drift in the last frame they were marched
  int history_now_ = 0;
  bool history_valid_ = false;
  float last_forward_[3][3] = {};
  float last_to_ndc_[4] = {};
  uint32_t frames_ = 0;
  float lowest_eye_ = 1e9f;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  gfx::RefCntAutoPtr<gfx::ITexture> shape_, detail_, weather_, layer_hash_, clouds_;
  CloudReach reach_;  // where the clouds can be (ours)
  gfx::TEXTURE_FORMAT format_ = gfx::TEX_FORMAT_UNKNOWN;
  // The noise, made on the thread: the shape volume's and the detail volume's mip levels, and the weather map.
  std::thread noise_thread_;
  std::atomic<bool> noise_ready_{false};
  std::vector<std::vector<uint8_t>> shape_mips_, detail_mips_;
  std::vector<uint8_t> weather_data_;
  // D297: the weather map's r and g levels by the share of the map under them (i / 64; WeatherLevel), for the cloud
  // types' covers (the noise is not evenly spread: its level at a share is read from it, not taken to be the share).
  float weather_level_[2][65] = {};
  bool weather_levels_ = false;
  float WeatherLevel(int channel, float share_under) const;
  // D654: the cloud layers now, following the weather's (ws_cloud_layers) over some seconds.
  WsCloudLayers LayersNow(const Inputs& in, float cover_set, float outside);
  WsCloudLayers layers_now_ = {};
  bool layers_known_ = false;
  uint32_t layers_snaps_ = 0;
  std::chrono::steady_clock::time_point layers_at_ = {};
  bool failed_ = false, said_ = false, textures_made_ = false;
  // D623: the fog pass's variants (sky.cpp's FogVariantKey: the parts the frame's constants leave out for every pixel,
  // compiled out), each made on a worker thread the first time it is wanted; the whole pass is drawn until then. Kept
  // last: destroyed first, so a variant still being made is waited for while the device and the shaders are there.
  struct FogVariant {
    std::future<std::pair<gfx::RefCntAutoPtr<gfx::IPipelineState>,
                          gfx::RefCntAutoPtr<gfx::IShaderResourceBinding>>> making;
    gfx::RefCntAutoPtr<gfx::IPipelineState> pso;
    gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> srb;
    std::chrono::steady_clock::time_point started;
    bool done = false;
    bool half = false;  // ours: it draws half of the pixels (Inputs::haze_half)
    uint32_t half_fill = 0;  // and which pass lays them over the picture (HalfFill)
    uint64_t used = 0;  // the fog pass that last drew with it or asked for it (the fog's variants)
  };
  FogVariant haze_fill_[3];  // ours: lays the half haze over the picture (HalfFill)
  gfx::TEXTURE_FORMAT haze_fill_format_[3] = {};
  uint64_t haze_fill_flags_ = 0;
  uint64_t fog_frame_ = 0;
  std::map<uint64_t, FogVariant> fog_variants_;  // D2212: the parts' key, and the pass's flags + 1 over bit 32
  uint64_t fog_wider_frames_ = 0, fog_whole_frames_ = 0;  // D2213: frames drawn before their variant was made
  FogVariant fog_snow_;             // ours: the whole pass with the lying snow in it, beside a leaner fog_pso_
  uint64_t fog_bare_frames_ = 0;    // ours: frames drawn without the lying snow, before that was there
  // D624: the clouds' program's variants (sky.cpp's CloudVariantKey), the same way; and its light cache's.
  using MadeVariant = std::pair<gfx::RefCntAutoPtr<gfx::IPipelineState>, gfx::RefCntAutoPtr<gfx::IShaderResourceBinding>>;
  struct CloudsWith {
    gfx::IPipelineState* pso;
    gfx::IShaderResourceBinding* srb;
  };
  static FogVariant* CloudVariant(std::map<uint32_t, FogVariant>& all, uint32_t key, const char* what,
                                  std::function<MadeVariant(const std::vector<gfx::SpecializationConstant>&)> make, bool wait);
  CloudsWith CloudsFor(const SkyConstantBlock& k);
  MadeVariant MakeCloudLight(const std::vector<gfx::SpecializationConstant>& constants);
  std::map<uint32_t, FogVariant> cloud_variants_, cloud_light_variants_;
  uint32_t cloud_light_key_ = 0;
  bool cloud_full_ = false;  // (tests) the whole program everywhere
  bool cloud_storm_kept_ = false, cloud_long_ = false, cloud_spoiled_ = false, variants_wait_ = false;
};

// What the sky's time of day does to the light on the ground: what the game's own daylight (its sun's colour, its
// sky's and its ground's light) is multiplied by. All 1 by day; at dusk the sun warms and sinks, at night the moon's
// dim blue takes its place.
struct SkyLight {
  float key[3], sky[3], ground[3];
  float painted[3];     // what the game's own painted sky is multiplied by (dimmer and warmer at dusk than `sky`)
  float sun_elevation;  // degrees; under 0 the sun is down
  float sun_turn;       // degrees the sun has gone around since noon
  float sea = -1.0f;    // D295: the sea's light as the game lights it (draw.cpp, D245), 0 to 1; below 0: the key's luminance
};
SkyLight SkyLightAt(double hour, float weather = 0.0f);
// D295: the same under the clouds as they are drawn (the user, 3 Dec 2026, of a 95% overcast: "With this much
// coverage, the world should be quite darker, no?"): less of the sun's light, the sky's own as the sky-light cube holds
// it (grey under an overcast, dark under a storm), by how much of the sky round the eye and toward the sun is cloud
// (Sky::ProbeWorldLight). With the weather's own dimming, the darker of the two. As SkyLightAt where none is known
// yet and at night.
SkyLight SkyLightUnderClouds(double hour, float weather);
// Ours: the share of the sun's own light the clouds let through to the sea round the eye as SkyLightUnderClouds takes it,
// 1 with a clear sky or broken cloud, 0 under a whole overcast, without the 0.15 that D295 leaves the world there.
// 1 where none is known and at night.
float SunThroughClouds(double hour);
// Ours: how much of the light a metre of the fog takes, near the sea, by the fog's setting and the weather (as the fog's pass has it).
float FogThickness(float fog, float weather);
// D295: how overcast the world's light is taken to be, 0 clear to 1 a whole overcast; below 0 (the default) from the
// sky as drawn (native_x_renderer_overcast_light).
void SetOvercastLight(float amount);
// D296: how hazy the air in the world is, in the sky's measure (phys.y: 1 a clear day's); below 0 (the default) the
// sky's own, from the fog setting and the weather (native_x_renderer_air_haze). Not synced to the match.
void SetAirHaze(float amount);
// D444: the weather menu's Haze, 0 none to 1 a thick haze (a sight of about a kilometre), on top of the air's own, and
// the distant blur, 0 none to 1 (native_x_renderer_haze, native_x_renderer_haze_blur). Not synced to the match.
void SetHaze(float amount, float blur);

// The storm's lightning at this moment of the world's clock (the clouds' drift seconds): its light now (0: none), and
// where it is from the middle of the 4 km square the eye is in, metres.
struct SkyFlash {
  float light = 0.0f;
  float x = 0.0f, z = 0.0f;
};
SkyFlash SkyFlashAt(double seconds, float weather);
// The strikes that start after `from` and by `to`, where their bolts are drawn, for their thunder; and the measured
// thunder now (0 to 1), for the weather's sounds. The answers of api::LightningStrikes and api::ThunderDriver.
uint32_t LightningStrikes(double from, double to, float weather, api::LightningStrike* out, uint32_t max);
float ThunderDriver(float weather);
// D208: where strikes may fall now: the hurricane (storm.h), the middle of the eye's 4 km square, and where players are
// gathered (x, z pairs, at most 8).
void SetStrikeWorld(const storm::Storm& storm, float square_x, float square_z);
void SetStrikeGroups(const float* xz, uint32_t count);
void SetStrikeByMass(bool on);  // D232: the strikes where a storm's gathered cloud is (cloud_mass.h)
// The player's own choice: no lightning at all (the storm's other weather stays).
void SetSkyLightning(bool on);
// D440: the measured strikes (native_x_renderer_parity_lightning) light the sky's flash and give the thunder's strikes;
// the fog pass's own bolt is not drawn. Off: the old lightning's slots, as before.
void SetParityLightning(bool on);
// The measured strikes' thunder value (0 to 10) for a weather (the storm's strength: 0.6 to 0.95 of it).
float ParityThunderFor(float weather);
// D457 (native_x_renderer_snow_no_lightning): the lightning (the old slots' flashes and bolts, the measured strikes,
// the sky's flash and the thunder) thins out as what falls at the eye turns to snow, none in snow. The snow's share
// now (Sky's, set each pass); whether a strike starting at `at` is kept at it.
void SetSnowNoLightning(bool on);
void SetLightningSnowShare(float share);
bool LightningKept(double at);
// D521: the lightning by the match's storm intensity: -1 by the weather, 0 none, 1 to 4 Light to Full.
void SetWeatherFixes(bool strike_place, bool voice_shelter);  // D649: the strikes' place, the thunder's shelter
void SetSkyLightningStep(int step);
void SetCloudShadows(bool on);  // D214: the clouds' shadows on the ground
void SetSkyDisco(const api::Disco& disco);  // Community Night 1 (api::SetDisco)
// D189: a strong storm's sway and blurred edges on the view (native_x_renderer_storm_sway).
void SetStormSway(bool on);
// D515: the wind's camera shake as measured (native_x_renderer_wind_shake), in place of D193's.
void SetWindShake(bool on);
// D269: a plane buffeted in cloud (native_x_renderer_cloud_buffet): the view shaken, and how strongly now (0 to 1; the
// game's pad hook nudges the stick by it).
void SetCloudBuffet(bool on);
// D277: the sky from the air's own scattering, and the palette from it (native_x_renderer_physical_sky).
void SetPhysicalSky(bool on);
// D293: big, low cumulus: the clouds' size set apart from their base's height (native_x_renderer_cloud_width: the
// width of the clouds' shape across, metres; native_x_renderer_cloud_depth: the layer's depth, metres), and the rain
// cloud's state (native_x_renderer_cloud_rain: 0 none to 1 heavy; below 0, from the weather).
constexpr float kCloudWidthDefault = 1900.0f, kCloudDepthDefault = 1500.0f;
void SetCloudSize(float width, float depth, float rain);
// D297: the cloud types (the upgrade list's sixth step): the broken deck's cover (native_x_renderer_cloud_deck: 0 none to
// 1 closed; below 0, from the cover setting: none to 55%, closed at 95%), its base and depth (metres; below 0 or 0, half
// way up the cumulus's layer, and 300 m), and the wind's shear (native_x_renderer_cloud_shear: metres downwind a metre
// up; below 0, from the wind: none to 30%, 0.45 at a gale). Not synced to the match.
// D654: the weather the cloud layers are for (native_x_renderer_cloud_weather: WS_CLOUDS_*; below 0, from the weather here
// and the temperature), and the middle and the high layer's covers (0 to 1; below 0, the weather's).
void SetCloudLayers(int weather, float mid, float high);
// D662: the date the sky is for (native_x_renderer_date: 1 to 365 a day of 1943, 0 none) and the latitude, degrees
// north. With a date the sun takes its real path for both, and the moon its own with that day's phase; without one the
// sun goes as before, the moon full and opposite it. The stars turn either way. `hour`: the time now, to carry the date
// over midnight until the match's host sends the next one.
void SetSkyDate(int date, float latitude, double hour);
bool SkyDated();
// Where the night's light comes from with a date (unit, toward it), and how much of a full moon's there is, 0.45 to 1.
void NightLightFrom(double hour, float to[3], float& power);
// D658: the aurora's strength (native_x_renderer_aurora), 0 none to 1 a storm of it.
void SetAurora(float strength);
// The aurora's light on the world, to add to the sky's (SkyLight's terms); false where there is none.
bool AuroraGlow(float sun_elevation, double seconds, float out[3]);
void SetCloudKinds(float deck, float deck_height, float deck_depth, float shear);
// D298: the rain where the rain cloud is and the ground's wetness from it (the rain map): the rain everywhere
// (native_x_renderer_rain_here: 0 none to 1 heavy; below 0, where the rain clouds are) and the ground's wetness
// everywhere (native_x_renderer_ground_wet: 0 dry to 1 soaked; below 0, from the rain that fell and its drying). Not
// synced to the match.
void SetRainMap(float rain, float wet);
// D299: how much the wind changes from place to place and in gusts (native_x_renderer_wind_local: 0 the match's wind
// alike everywhere, as before; 1 as derived from the ground and the gusts; up to 4 more of it; below 0, 1). Not synced.
void SetWindLocal(float amount);
// D301: the fog's glow (native_x_renderer_fog_glow: 0 none, 1 all of the light the fog scatters forward; below 0, as
// derived). Not synced.
void SetFogGlow(float amount);
// D302: snow. The temperature (native_x_renderer_temperature, degrees C: what falls is snow under about 2, all of it
// under -1; snow lying melts over 0, and in the sun near it) and the snow cover everywhere (native_x_renderer_snow_cover:
// 0 none to 1 deep; below 0, from the snow that fell and its melting). Neither synced to the match.
void SetSnow(float temperature, float cover);
float CloudBuffet();
// D193: the player is on foot; the view is a living player's own, in the world (both true until told otherwise). The wind
// shakes only the view on foot, a cloud only a seat's, and the sea splashes on no other view.
void SetEyeOnFoot(bool on_foot);
void SetEyeInWorld(bool in_world);
// A first person weapon is drawn now: a soldier on foot without one is dying, and the sea does not splash on that view.
void NoteFirstPersonWeaponDrawn();
// D190: the sea's reflection of the renderer's own, in the fog pass (native_x_renderer_reflections).
void SetSeaReflection(bool on);
bool SeaReflection();
// D238: the haze over the far world and the sea carried on to the horizon (native_x_renderer_horizon_haze).
void SetHorizonHaze(bool on);
bool HorizonHaze();

}  // namespace bf::render::weather
