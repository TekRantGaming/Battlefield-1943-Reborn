// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// NativeXRenderer - the weather's GPU particles (internal; the parity plan, AtmosphereKit's effects).
//
// One pool of slots shared by up to sixteen emitters, each its own ring of slots: a step spawns an emitter's next
// slots round its ring (the oldest go first) and moves the rest, all in one compute dispatch; the draw is one call of
// six vertices a slot, a quad facing the eye or a streak along the velocity. An emitter is numbers only (the core's
// weathersphere_core::particles presets, its spec in spec/blocks/particle_constants.toml): where it spawns (a box
// round the eye, or points the host gives: roof edges with the height their drips land at, the splash places there),
// its life, size, forces, streak, growth, flipbook and blend. The host says how many each emitter spawns this step
// (the core's spawn counts carry the fractions over).
//
// Drawn over the finished view before the lens, hidden by the scene through the view's depth (no depth target).
//
// D434 to D437 (BF1943 Reborn): the weather's own emitters (spawn shapes 2 to 4): the rain's streaks and the snow's
// flakes in a bubble round the eye that stands in the world, the splashes where the rain lands, the drips and
// run-off off the eaves. They read the world round the eye the host gives (Inputs::world): the terrain's heightmap,
// the blocker map (the rain's cover), the puddles' noise. Their sprites: the backend's own (MakeWeatherSprites)
// unless the host sets its own.

#pragma once

#include <cstdint>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"

namespace native_x_renderer {

class WeatherParticles {
 public:
  static constexpr int kEmitters = 16;
  // An emitter's numbers, the block's e_life .. e_draw, e_bubble, e_fade, e_motion entries in order (the core's
  // `Emitter`).
  struct Emitter {
    float numbers[13][4] = {};
    uint32_t slots = 0;  // its ring's size: its spawn rate times its longest life, at least
  };
  struct Inputs {
    Diligent::ITextureView* target = nullptr;  // the view's colour (a render target view)
    uint32_t width = 0, height = 0;
    Diligent::ITextureView* depth = nullptr;   // the view's depth (Battlefield 1943: 0.1 / metres, 0 the sky)
    float depth_uv[2] = {1.0f, 1.0f};
    // D489: the world's depth before a first person weapon's draws cleared the view's (same size and scale; null: none).
    Diligent::ITextureView* world_depth = nullptr;
    float depth_scale = 0.1f;                  // metres = depth_scale / depth
    Diligent::ITextureView* scene = nullptr;   // a copy of the view's colour for the drops' refraction (null: none)
    float scene_uv[2] = {1.0f, 1.0f};
    float view_proj[16] = {};                  // column by column
    float eye[3] = {}, right[3] = {1, 0, 0}, up[3] = {0, 1, 0};
    double seconds = 0.0;
    float dt = 0.0f;
    float sun_color[3] = {}, ambient[3] = {}, fog[4] = {}, wind[3] = {};
    float cloud_base = 1e9f;                  // the cloud base's height (m): a bolt is hidden above it
    float sea_level = -1e9f;                  // D466: the sea's height (m; -1e9 none): drips over it land there
    bool eave_lips = false;                   // D471: an eave's drips from its lip as the view shows it
    bool bolt_world = false;                  // D472: a bolt turned about its own world axis, hidden and fogged per pixel
    bool runoff_keep_out = false;             // D475: no drips from where the surface mask's alpha is set
    bool eave_edge = false;                   // D476: an eave's drip from the edge the view shows, out past it, under its lip
    bool clear_splashes = false;              // D484: the crowns, eave splashes and puddle jets as clear water too
    bool crown_up = false;                    // D483: a crown stands on the surface (up the world's), turned about it only
    bool clear_water = false;                 // D480: rain, drips, streams and droplets as clear water (needs `scene`)
    bool clear_unbent = false;                // D487: that clear water with no bending (the scene's copy not sampled)
    bool snow_measured = false;               // D492: the snow's flakes lit and faded as measured (scene: its copy)
    bool snow_look = false;                   // D502: a flake lit by the original's Ambient Fog Color (snow_fog), not the fog's
    float snow_fog[3] = {};                   // D502: that colour, exposed as the scene is
    bool snow_lit = false;                    // D510: with snow_look, the measured lit part (base colour 1 x the sky's light)
    bool under_weapon = false;                // D506: none over the first person weapon (the view's depth nearer than world_depth's)
    bool snow_count = false;                  // D511: with snow_look, the flakes thinned to the measured counts by distance, stretched 0.02 s
    bool snow_dense = false;                  // D540: with snow_one_look, each flake's core opaque (and the counts: snow_count)
    bool snow_flake_measured = false;         // D546: with snow_dense, that core the measured x1.33 over what is behind
    bool snow_one_look = false;               // D538: with snow_look, each flake the measured times what is behind it, stretched 0.02 s
    bool sprite_cells = false;                // D478: each sprite only its own cell (inset, its mip held); a darkening not fogged grey
    Diligent::ITextureView* surface_mask = nullptr;  // D475: the host's surface weather mask (the view's size), or none
    bool projected_streaks = false;           // D469: streaks drawn between their ends as the view shows them
    bool depth_hits = false;                  // D468: the bubbles' drops and flakes end where they cross the view's depth
    uint32_t spawn[kEmitters] = {};            // how many each emitter spawns this step
    // D434: the world round the eye the weather's emitters read (null views: none; the emitters then find nothing
    // to land on or drip from, and fall through to their box's bottom).
    struct World {
      Diligent::ITextureView* terrain = nullptr;       // the heightmap (a 2D array, layer 0)
      Diligent::ITextureView* blocker = nullptr;       // the blocker map's depth (its tops)
      Diligent::ITextureView* puddle_noise = nullptr;  // D433's puddles' noise
      float block[3][4] = {};                          // the sky pass's block_a to block_c (block[2][2]: 1 puddles)
      float terr[4][4] = {};                           // its terr_scale, terr_offset, terr_uv, terr
      float weather[4] = {0, 0, 0, 1};                 // rain, snow, soaking, the gust's factor
      float drift[4] = {};                             // the wind's way times (W / 10)^1.5, the wind's speed (m/s)
    } world;
  };

  bool Load(Diligent::IRenderDevice* device, uint32_t max_slots = 1u << 18, uint32_t max_points = 1u << 16);
  // The emitters (a change of any ring's size starts every slot empty again).
  void SetEmitters(const Emitter* emitters, int count);
  // The points the point emitters spawn at, two vec4 each: (x, y, z, the height drips from it land at), (normal, 0).
  void SetPoints(Diligent::IDeviceContext* context, const float* points, uint32_t count);
  // The sprites: a 2D array texture (a layer an emitter's e_look.w), alpha its coverage.
  void SetSprites(Diligent::ITextureView* sprites) { sprites_ = sprites; }
  bool Apply(Diligent::IDeviceContext* context, const Inputs& in);
  // D446: the drops' rings (256 x 256 vec4: bindings.glsl's RainRings), for the fog pass to read; null before Load.
  Diligent::IBufferView* RingsView() const {
    return rings_ ? rings_->GetDefaultView(Diligent::BUFFER_VIEW_SHADER_RESOURCE) : nullptr;
  }

 private:
  bool MakeDraw(Diligent::TEXTURE_FORMAT format);
  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_, particles_, points_, rings_;
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> sim_pso_, draw_pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> sim_srb_, draw_srb_;
  Diligent::RefCntAutoPtr<Diligent::IShader> draw_vs_, draw_ps_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> blank_2d_, blank_array_, own_sprites_;
  Diligent::ITextureView* sprites_ = nullptr;
  Diligent::TEXTURE_FORMAT format_ = Diligent::TEX_FORMAT_UNKNOWN;
  Emitter emitters_[kEmitters];
  int count_ = 0;
  uint32_t first_[kEmitters] = {}, cursor_[kEmitters] = {}, total_ = 0, max_slots_ = 0, max_points_ = 0;
  bool clear_ = true, failed_ = false;
};

// The developer's shader check: how many of its shaders failed to compile.
int TestParticleShaders();

}  // namespace native_x_renderer
