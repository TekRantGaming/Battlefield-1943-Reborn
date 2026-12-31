// The night in a frame of the game: the lamps from the draws, the effects' layer alone, and the night's pass over the
// composite's picture (../../night/night.h). weather_frame.h calls it at its moments.
//
// The order, the inputs and the rules are NativeXRenderer 0.4.8.12's (renderer.cpp: ExecuteDraw, CopyNightGlow,
// BuildNightCamera and ExecuteResolve; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer).
#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

#include "../../../draw/src/session.h"
#include "../../api/gpu_parts.h"
#include "../../game/frame.h"
#include "../../night/night.h"
#include "../../sky/sky.h"
#include "night_lamps.h"
#include "night_view.h"
#include "scene_textures.h"
#include "weather_settings.h"

namespace bf::render::weather {

class NightPasses {
 public:
  NightPasses(draw::HostSession& session, gfx::IRenderDevice& device, gfx::IDeviceContext& context)
      : session_(session), device_(device), context_(context) {}

  // The frame's end. `dark`: how dark the next one's hour is (0 by day to 1).
  void present(const WeatherSettings& settings, float dark);
  // The night's pass runs in this frame: its camera and the world's depth are wanted.
  bool on() const { return dark_ > 0.01f || bulbs_; }

  void draw_start(const features::DrawStart& draw);
  void drawn(const features::DrawInfo& info, uint32_t classes) {
    if (layer_wanted()) {
      last_target_ = info.surfaces ? info.surfaces[0] : draw::GuestSurface{};
      last_blended_ = session_.draws().last().fixed.state.targets[0].enable != 0;
    }
    lamps_.drawn(info, classes);
  }
  // A Resolve of the effects' layer: what the effects alone put into it is kept. `world_done`: the frame's world is
  // drawn (its depth was kept).
  void before_resolve(const features::ResolveOutcome& out, bool world_done);
  // The main view's end: its depth is the night's.
  void view_end(const draw::GuestSurface* depth) { depth_surface_ = depth ? *depth : draw::GuestSurface{}; }
  // The rooms lit in the fog's view, and how strongly: 0, none.
  const std::vector<api::NightRoom>& rooms(const Sky::Inputs& view, float& amount);

  struct Inputs {
    const SceneCamera* camera = nullptr;  // this frame's, null: none
    float view_width = 0.0f, view_height = 0.0f;
    gfx::ITexture* world_depth = nullptr;
    float world_uv[2] = {1.0f, 1.0f};
    float weather = 0.0f, fog = 0.0f, sea = 0.0f;
    features::PartTimer* timer = nullptr;
  };
  // After the composite's draw, under the HUD.
  void draw(const features::DrawInfo& composite, const Inputs& in);

  void release();

  struct Counts {
    uint64_t passes = 0, layers = 0, layers_alone = 0, lights = 0, shown = 0;
  };
  const Counts& counts() const { return counts_; }
  const NightLamps& lamps() const { return lamps_; }

 private:
  bool layer_wanted() const { return dark_ > 0.01f && settings_.night_glow > 0.0; }
  bool make_layer(uint32_t width, uint32_t height);

  draw::HostSession& session_;
  gfx::IRenderDevice& device_;
  gfx::IDeviceContext& context_;
  WeatherSettings settings_;
  float dark_ = 0.0f;
  bool bulbs_ = false;  // lamps of another feature shine, by day too (extra_lamps.h)

  Night night_;
  NightLamps lamps_;
  std::vector<api::NightLamp> lit_;
  std::vector<NightLight> lights_;
  std::vector<NightSprite> sprites_;
  std::chrono::steady_clock::time_point start_{};

  TargetTexture picture_, depth_, source_;
  draw::GuestSurface depth_surface_;

  // The effects' layer: a target of half the output's size that the dome's draw began and the effects go into.
  // `before_`: what was in it before the first effect; `layer_`: the layer less that, with its mips.
  draw::GuestSurface last_target_;  // of the last draw
  bool last_blended_ = false;
  const draw::Target* dome_target_ = nullptr;
  const draw::Target* before_of_ = nullptr;
  gfx::RefCntAutoPtr<gfx::ITexture> before_, layer_;
  bool layer_now_ = false;
  Counts counts_;
};

}  // namespace bf::render::weather
