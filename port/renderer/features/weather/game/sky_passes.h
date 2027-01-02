// Our own sky, the fog, what falls and the lens in a frame of the game: the state they keep from frame to frame, their
// inputs and their order. weather_frame.h calls them at their moments with the scene's targets.
//
// The order, the inputs and the rules are NativeXRenderer 0.4.8.14's (renderer.cpp: ApplyOpaqueEffects, ApplyLateSky,
// ApplyFog, ApplyWeatherParticles, ApplyLensPass and the frame's start in ExecuteDraw; MIT, Copyright (c) 2026 Gustavo
// Garcia: LICENSE-NativeXRenderer). The passes are WeatherSphere's (NOTICE).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../../sky/cloud_mass.h"
#include "../../sky/sky.h"
#include "falling.h"
#include "ground_field.h"
#include "outdoor_light.h"
#include "scene_masks.h"
#include "scene_view.h"
#include "sky_camera.h"
#include "storm_clouds.h"
#include "wakes.h"
#include "weather_settings.h"
#include "world.h"

namespace bf::render::weather {

class SkyPasses {
 public:
  // The scene as a pass has it.
  struct Scene {
    gfx::IRenderDevice* device = nullptr;
    gfx::IDeviceContext* context = nullptr;
    gfx::ITexture* color = nullptr;
    gfx::ITexture* depth = nullptr;
    gfx::ITexture* world_depth = nullptr;  // this frame's, before the weapon's; the depth's size (null: none)
    uint32_t width = 0, height = 0;        // the view's part of the targets
    // Another image for `color`, or null: a pass that draws the whole view can draw into it (Sky::Lens). After `moved` it is
    // the target's.
    std::function<gfx::ITexture*()> other;
    std::function<void()> moved;
    bool beside = false;  // the haze is to be drawn so too (Sky::Inputs::fog_beside)
    float color_uv[2] = {1.0f, 1.0f}, depth_uv[2] = {1.0f, 1.0f};
    uint64_t frame = 0;
  };
  // The game's shadow map of this frame, by what the rain and the snow are kept off.
  struct Cover {
    gfx::ITextureView* view = nullptr;
    const float (*cascades)[3][4] = nullptr;
  };
  // The last terrain seen, with its heightmap, also in a view that shows none.
  struct Ground {
    const SceneTerrain* terrain = nullptr;
    gfx::ITextureView* height = nullptr;
  };
  // What the view's draws, drawn a second time, give the fog's pass: the surface mask (null: none), the level's roads
  // from above (null: none), and what draws the kept draws into the blocker map (BlockerMap::draw's arguments and
  // answer; empty: not kept this frame). `hold`: the view shows no terrain to place them by, so the last map stays.
  struct Masks {
    gfx::ITextureView* surface = nullptr;
    gfx::ITextureView* roads = nullptr;
    bool hold = false;
    // The sea's own pixels, of the scene depth's size (null: none seen), and the picture after it, of the colour's
    // (null: none).
    gfx::ITextureView* sea = nullptr;
    gfx::ITextureView* sea_after = nullptr;
    bool sea_covered = false;  // the mask knows how much of the sea shows (ReflectMasks::covered)
    std::function<uint32_t(gfx::ITextureView* color, gfx::ITextureView* depth, const double to_map[16], uint32_t size,
                           uint32_t* missing)>
        blockers;
  };

  // The buildings' rooms lit at night, and how strongly.
  struct Rooms {
    const api::NightRoom* rooms = nullptr;
    uint32_t count = 0;
    float amount = 0.0f;
  };

  // The start of a frame: the settings and the world's state go to the sky, and what the frame draws is decided. True
  // while anything of the sky, the fog or what falls is on.
  bool prepare(gfx::IRenderDevice& device, const WeatherSettings& settings, World& world);
  // Its programs and pictures are made.
  bool ready() const { return load_state_ > 0; }
  bool sky_on() const { return sky_on_; }
  bool fog_on() const { return fog_on_; }
  // The fog and the air's haze lie under the things one can see through, and not over them.
  bool fog_first() const { return fog_on_ && fog_first_; }
  // The game's own sky is left out of its draws.
  bool hides_game_sky() const { return sky_on_ && (settings_.sky_debug == 0 || settings_.sky_debug >= 7); }
  // The world's depth before the weapon's is wanted: by the fog and the lens, and by what falls (as the frame before had
  // it; NativeXRenderer copies it in every frame, falling or not).
  bool wants_world_depth() const {
    return fog_on_ || (settings_.weather_particles && settings_.particle_world_depth && falls_);
  }
  // How dark the hour is for the night's lights, 0 by day to 1.
  float cycle_dark() const { return cycle_dark_; }
  // How wet the player's own weapon is (what a skin's cloth is drawn with), 0 with the wetness off.
  float weapon_wet() const;
  // How much it snows on the map as the last fog's pass found it, 0 to 1; 0 when that is long ago or the grass keeps its
  // colour.
  float snow_on_grass() const;
  // How white the grass's textures are drawn, for the snow the fog's pass lays between them.
  void set_grass_white(float white) { grass_white_ = white; }
  const OutdoorLight& light() const { return light_; }
  void light_switches(OutdoorLightHook::Switches& out) const;
  Sky& sky() { return sky_; }
  // The camera and the weather of the last view drawn.
  const Sky::Inputs& fog_inputs() const { return fog_in_; }

  // kOpaqueSky of a view with terrain: our sky under everything that is not drawn yet. The fog then waits.
  void draw_sky(const Scene& scene, const SceneTerrain& terrain);
  // kLateSky, a view without terrain: from the dome's matrix, and the eye of the game's lit draws (null: none now).
  void draw_late_sky(const Scene& scene, const float dome[4][4], const float* eye);
  // Which draws of the next frame are kept for the masks. `frame`: its number.
  void masks_wanted(SurfaceMask::Wants& surface, BlockerMap::Wants& blockers, uint64_t frame) const;
  // The vehicles are wet (their own copies of their textures), so the run off is kept off them.
  bool vehicles_wet() const;
  // kFog.
  void draw_fog(const Scene& scene, const Cover& cover, const Ground& ground, const Masks& masks, const Rooms& rooms);
  // kParticles. `plan_falling` first: false, nothing falls and no pass is needed.
  bool plan_falling(const Falling::View& view, uint64_t frame);
  void draw_falling(const Scene& scene);
  // kLens. `lens_wanted` first. `panes`: the window glass's pixels, for its reflection (null: none).
  bool lens_wanted() const;
  void draw_lens(const Scene& scene, gfx::ITextureView* panes);
  // This frame's fog was drawn and no lens yet.
  bool lens_due() const { return lens_due_; }
  // The sea's and the window glass's own reflections are on.
  bool sea_reflects() const;
  bool own_sea_sky() const;  // the sea's own cube map gives way to the weather's sky (sea_sky.h: with the game's light off)
  bool glass_reflects() const { return sea_reflects() && settings_.glass_reflections; }
  // kSceneEnd: the storm's clouds and the clouds' mass for the next frame.
  bool steps_wanted() const;
  void step(gfx::IRenderDevice& device, gfx::IDeviceContext& context);
  void frame_end() { lens_due_ = false; }

  // What it holds on the GPU goes; the GPU must be done with it.
  void release();

  struct Counts {
    uint64_t skies = 0, late_skies = 0, fogs = 0, over = 0, falling = 0, lenses = 0, blocker_slices = 0;
    uint64_t lenses_moved = 0, fogs_moved = 0;  // of those, the ones drawn into the target's other image
  };
  const Counts& counts() const { return counts_; }
  const char* state() const { return load_state_ == 0 ? "not asked" : load_state_ > 0 ? "loaded" : "cannot be made"; }
  uint64_t fluid_steps() const { return storm_.steps(); }
  uint64_t ground_steps() const { return ground_.steps(); }

 private:
  bool loaded(gfx::IRenderDevice& device);
  void take_settings();
  void take_light(const api::WorldState& world);
  // The world's part of the sky's inputs, all but the camera's.
  void world_inputs(Sky::Inputs& in);
  void fog_switches(Sky::Inputs& in) const;
  void apply_sky(const Scene& scene, Sky::Inputs& in, uint64_t& count);

  Sky sky_;
  int load_state_ = 0;
  WeatherSettings settings_;
  World* world_ = nullptr;
  api::WorldState now_;
  bool sky_on_ = false, fog_on_ = false, fog_first_ = false;
  float cycle_dark_ = 0.0f, grass_white_ = 0.0f;
  OutdoorLight light_;

  EyeTrack eye_;
  Wakes wakes_;
  StormClouds storm_;
  CloudMass mass_;
  int mass_state_ = 0;
  std::chrono::steady_clock::time_point mass_last_{};
  double mass_owed_ = 0.0;
  GroundField ground_;
  Falling falling_;

  Sky::Inputs last_sky_;  // the last view's
  bool last_sky_known_ = false;
  Sky::Inputs fog_in_;
  bool lens_due_ = false;
  bool falls_ = false;  // something fell when last asked (plan_falling)
  uint64_t fog_made_ = 0, fog_made_frame_ = 0;
  Counts counts_;
};

}  // namespace bf::render::weather
