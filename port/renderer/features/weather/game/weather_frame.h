// The sky, the weather and the night in the game's frame: which pass runs at which moment, with the scene the draws show
// (scene_view.h), the world's state (world.h) and the settings (docs/r2d/sky.md).
//
// The order and the inputs are NativeXRenderer 0.4.8.14's (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia:
// LICENSE-NativeXRenderer). The passes are WeatherSphere's (NOTICE).
//
// One thread at a time, the one that records the session's commands. While everything here is off nothing is made and
// recorded, and the frame tells of no draw (calls). The draws are not asked for their constants while the game's own
// light is left as it is.
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../../../draw/src/session.h"
#include "../../game/frame.h"
#include "../../sky/game_sky.h"
#include "../../sky/sun_rays.h"
#include "../gfx/gfx.h"
#include "../pipelines.h"
#include "cost.h"
#include "ground_probe.h"
#include "night_passes.h"
#include "outdoor_light.h"
#include "reflect_masks.h"
#include "road_map.h"
#include "scene_masks.h"
#include "scene_textures.h"
#include "scene_view.h"
#include "sky_passes.h"
#include "sea_sky.h"
#include "snow_grass.h"
#include "weather_settings.h"
#include "wet_copies.h"
#include "world.h"

namespace bf::render::weather {

class WeatherFrame final : public features::Listener, public draw::HostSession::SubmitListener {
 public:
  using ReadSettings = void (*)(WeatherSettings& out);
  // `read_guest`: a word of the game's memory (null: the drops on a gun keep to its texture, not to its shape).
  // `pictures`: what is behind a view that a feature draws in place of a game's texture (null: those stay dry).
  WeatherFrame(draw::HostSession& session, ReadSettings read, WetCopies::ReadGuest read_guest = nullptr,
               PictureOf pictures = nullptr)
      : session_(session), read_(read), grass_(session, pictures), wet_(session, read_guest, pictures) {}
  ~WeatherFrame() override { shutdown(); }

  // Where it is told of the frame from: it adds itself, and asks there for the calls it needs at each Present. `timer`
  // is told where the parts begin and end that Reborn's benchmark report names (api/gpu_parts.h).
  void listen(features::Frame& frame, features::PartTimer* timer = nullptr);

  // features::Listener
  void stage(features::Stage stage, const features::StageInfo& info) override;
  bool draw_start(const features::DrawStart& draw) override;
  void before_resolve(const features::ResolveOutcome& out) override;
  void view_start(const features::DrawInfo&, const features::DrawPoints&) override { wet_.set_in_view(true); }
  void drawn(const features::DrawInfo& info, const features::DrawPoints& points) override {
    if (!Spent::wanted || ++counts_.draws & 63) return look_at(info, points);
    // For a report one in 64 is timed, and nothing beside it: looking at the clocks takes longer than looking at a draw.
    { const Spent nothing(counts_.no_draw); }
    const Spent spent(counts_.draw);
    look_at(info, points);
  }
  void present() override;
  // HostSession::SubmitListener
  void submitted(uint64_t point) override;

  // Everything made here goes. The GPU must be done with it.
  void shutdown();
  void report(FILE* out) const;
  World& world() { return world_; }
  // How dark the hour is for the night's lights (0 by day to 1), and how wet the player's own weapon.
  float dark() const { return sky_wanted_ ? sky_.cycle_dark() : 0.0f; }
  float weapon_wet() const { return sky_wanted_ ? sky_.weapon_wet() : 0.0f; }

 private:
  // The scene's targets for the passes of a moment.
  struct SceneTargets {
    draw::Target* color = nullptr;
    draw::Target* depth = nullptr;
  };

  // What is recorded here, for the report of its costs.
  enum Part {
    kSkyPart, kLateSkyPart, kFogPart, kFallingPart, kLensPart, kStepsPart, kMaskPart, kSunRaysPart, kNightPart,
    kDepthPart, kGroundPart, kCopiesPart, kPresentPart, kParts
  };

  uint32_t calls() const;  // features::Tell, for the next frame
  bool wants_sun_rays() const { return settings_.sun_rays > 0 || settings_.sun_flare; }
  bool ready();
  void tell_ahead();
  void tell_memory();
  // The commands of the frame for the layer's context, outside a render pass; false without them.
  bool begin();
  void end();
  static void section_begin(void* of, int part);  // SectionSink
  static void section_end(void* of, int part);
  bool scene_targets(SceneTargets& out);
  // The scene for a pass of the sky's: its targets taken for it, `pass` run, and handed back. False when there is none.
  template <typename Pass>
  bool with_scene(Part part, Pass&& pass);
  void set_hooks(bool any);
  void present_copies();
  void make_copies();
  void look_at(const features::DrawInfo& info, const features::DrawPoints& points) {
    scene_.drawn(info, points);
    if (!on_) return;
    if (night_seen_) night_.drawn(info, points.classes);
    if (reflect_.on()) reflect_.drawn(session_.draws(), info, points.classes);
    if (surface_mask_.on() || blockers_.on()) keep_draw(info, points.classes);
    // As NativeXRenderer, which looks for the weapon's draws only while they are wet, have a skin or a flag is held.
    if ((points.classes & features::kClassWeapon) && (wet_.on() || weapon_special_)) NoteFirstPersonWeaponDrawn();
  }
  void keep_draw(const features::DrawInfo& info, uint32_t classes);
  void set_masks();
  void tell_eye();
  void draw_surface_mask();
  void take_after_sea();
  void draw_lens();
  void note_view_camera();
  void probe_ground();
  void make_world_depth();
  bool keep_height();
  void draw_fog();
  void draw_falling();
  void tell_sea(gfx::ITextureView* mask);
  void draw_night(const features::DrawInfo& composite);
  // The view's camera, the world's state and the light as the sun's rays read them; false when there is nothing to draw.
  bool sun_rays_view(SunRays::Inputs& in);
  void draw_sun_rays();

  draw::HostSession& session_;
  features::Frame* told_by_ = nullptr;
  features::PartTimer* timer_ = nullptr;
  ReadSettings read_;
  WeatherSettings settings_;
  bool on_ = false, tried_ = false, ready_ = false;
  LateEffects late_;    // what came on since its pipelines were asked for
  int told_ahead_ = 0;  // the lines about the pipelines made ahead that were told
  std::chrono::steady_clock::time_point ahead_from_{};  // when they were asked for
  std::chrono::steady_clock::time_point told_memory_{};
  std::string error_;
  uint64_t frame_ = 0;       // the Presents so far
  uint64_t call_frame_ = 0;  // DrawCall::frame of the last draw

  gfx::IRenderDevice device_;
  gfx::IDeviceContext context_{device_};
  SceneView scene_;
  World world_;
  GameSky game_sky_;
  OutdoorLightHook light_{session_};
  uint32_t hooked_[4] = {};  // the calls the light, the grass, the wet copies and the sea are hooked with, 0: not hooked
  size_t all_hooks_ = 0;     // of every feature, when they were last looked at
  SkyPasses sky_;
  bool sky_wanted_ = false;  // the sky, the fog or what falls is on this frame
  NightPasses night_{session_, device_, context_};
  bool night_seen_ = false;  // the hour is dark enough to look for the lamps

  // Copies of the game's textures its draws sample while it snows or rains.
  SnowGrass grass_;
  WetCopies wet_;
  SeaSky sea_sky_;
  bool copies_due_ = false;
  bool weapon_special_ = false;  // the gun in the hand has a skin, or a flag is held

  // The view's draws drawn again for the weather. `tell_vehicles_`: the vehicles' draws are told from the others,
  // `vehicles_wet_`: and are wet.
  SceneShaders shaders_;
  SnowModels models_;
  SurfaceMask surface_mask_;
  RoadMap roads_;
  BlockerMap blockers_;
  bool tell_vehicles_ = false, vehicles_wet_ = false;
  gfx::ITextureView* surface_ = nullptr;  // this frame's mask
  ReflectMasks reflect_;

  TargetTexture color_, depth_;
  ResolvedView shadow_map_;
  GameTexture height_;
  WorldDepth world_depth_;
  float world_depth_uv_[2] = {1.0f, 1.0f};
  // The last terrain seen, with its heightmap (the fog's ground), and in which frame. `height_serial_`: the number of
  // the heightmap's views then (HostTexture::serial), 0: it is not one to be kept.
  SceneTerrain terrain_;
  uint64_t terrain_frame_ = ~0ull;
  uint64_t height_serial_ = 0;
  GroundProbe probe_;

  // The camera of the view whose opaque draws ended last.
  SceneCamera view_camera_;
  float view_width_ = 0.0f, view_height_ = 0.0f;
  uint64_t view_camera_frame_ = ~0ull;

  SunRays sun_rays_;
  int sun_rays_state_ = 0;  // 1 made, -1 cannot be

  struct Counts {
    uint64_t cameras = 0, world_depths = 0, sun_rays = 0, sun_rays_nothing = 0, no_commands = 0, covers = 0;
    Cost parts[kParts];
    Cost draw, no_draw;  // looking at a draw, and what timing it takes
    uint64_t draws = 0;
    // The frames in which something was made (over kSlowMs): their number and time.
    uint64_t slow = 0;
    double slow_ms = 0.0;
  };
  static constexpr double kSlowMs = 4.0;
  uint64_t told_draws_ = 0;  // the frames whose draws were asked for
  double used() const {
    double all = 0.0;
    for (const Cost& cost : counts_.parts) all += cost.used;
    return all;
  }
  Counts counts_;
  double used_before_ = 0.0;  // the count at the last Present
};

}  // namespace bf::render::weather
