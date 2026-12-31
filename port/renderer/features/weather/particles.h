// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and NOTICE in this folder.
//
// The weather's GPU particles (the parity plan, AtmosphereKit's effects). 0.4.8.14's particles.h of its Diligent
// backend, changed to draw with our own GPU layer (gfx).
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

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <future>
#include <vector>

#include "gfx/gfx.h"

namespace bf::render::weather {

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
    gfx::ITextureView* target = nullptr;  // the view's colour (a render target view)
    uint32_t width = 0, height = 0;
    gfx::ITextureView* depth = nullptr;   // the view's depth (Battlefield 1943: 0.1 / metres, 0 the sky)
    float depth_uv[2] = {1.0f, 1.0f};
    // D489: the world's depth before a first person weapon's draws cleared the view's (same size and scale; null: none).
    gfx::ITextureView* world_depth = nullptr;
    float depth_scale = 0.1f;                  // metres = depth_scale / depth
    gfx::ITextureView* scene = nullptr;   // a copy of the view's colour for the drops' refraction (null: none)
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
    gfx::ITextureView* surface_mask = nullptr;  // D475: the host's surface weather mask (the view's size), or none
    bool projected_streaks = false;           // D469: streaks drawn between their ends as the view shows them
    bool depth_hits = false;                  // D468: the bubbles' drops and flakes end where they cross the view's depth
    uint32_t spawn[kEmitters] = {};            // how many each emitter spawns this step
    // D434: the world round the eye the weather's emitters read (null views: none; the emitters then find nothing
    // to land on or drip from, and fall through to their box's bottom).
    struct World {
      gfx::ITextureView* terrain = nullptr;       // the heightmap (a 2D array, layer 0)
      gfx::ITextureView* blocker = nullptr;       // the blocker map's depth (its tops)
      gfx::ITextureView* puddle_noise = nullptr;  // D433's puddles' noise
      float block[3][4] = {};                          // the sky pass's block_a to block_c (block[2][2]: 1 puddles)
      float terr[4][4] = {};                           // its terr_scale, terr_offset, terr_uv, terr
      float weather[4] = {0, 0, 0, 1};                 // rain, snow, soaking, the gust's factor
      float drift[4] = {};                             // the wind's way times (W / 10)^1.5, the wind's speed (m/s)
    } world;
  };

  bool Load(gfx::IRenderDevice* device, uint32_t max_slots = 1u << 18, uint32_t max_points = 1u << 16);
  // The emitters (a change of any ring's size starts every slot empty again).
  void SetEmitters(const Emitter* emitters, int count);
  // The points the point emitters spawn at, two vec4 each: (x, y, z, the height drips from it land at), (normal, 0).
  void SetPoints(gfx::IDeviceContext* context, const float* points, uint32_t count);
  // The sprites: a 2D array texture (a layer an emitter's e_look.w), alpha its coverage.
  void SetSprites(gfx::ITextureView* sprites) { sprites_ = sprites; }
  bool Apply(gfx::IDeviceContext* context, const Inputs& in);
  // Ours: true moves and draws every slot, as the original does; else only those where something can be.
  void DoAll(bool all) { do_all_ = all; }
  // Ours: true draws each emitter by a program of its own (see Kind). A thread makes them, and until they are there the
  // one for all of them works. With `wait`, for a test, the next Apply waits for them.
  void ByKind(bool on, bool wait = false) { by_kind_ = on, wait_kinds_ = wait; }
  // For a test. By the last Apply: the kinds that had a program of their own, the slots moved and drawn. And the slots.
  int KindsDrawn() const { return kinds_drawn_; }
  uint32_t SlotsMoved() const { return slots_moved_; }
  uint32_t SlotsDrawn() const { return slots_drawn_; }
  gfx::IBuffer* Slots() const { return particles_; }
  // D446: the drops' rings (256 x 256 vec4: bindings.glsl's RainRings), for the fog pass to read; null before Load.
  gfx::IBufferView* RingsView() const {
    return rings_ ? rings_->GetDefaultView(gfx::BUFFER_VIEW_SHADER_RESOURCE) : nullptr;
  }

 private:
  bool MakeDraw(gfx::TEXTURE_FORMAT format);
  // Ours: the program that draws one emitter alone, and the numbers that are written into it: the two rows of flags, and
  // those of the emitter that shaders.py names in KIND_FIXED. None of them changes with the weather. One that differs after
  // all (a setting changed) sends the emitter back to the program for all, and a new one is made.
  static constexpr size_t kFixed = 13;
  using Fixed = std::array<float, kFixed>;
  struct Kind {
    gfx::RefCntAutoPtr<gfx::IPipelineState> draw, whole;  // (whole: the program for all whose things it takes)
    Fixed fixed{};
  };
  static void MakeDrawing(gfx::IRenderDevice* device, gfx::IShader* vs, gfx::IShader* ps, gfx::TEXTURE_FORMAT format, int e, const Kind* kind,
                          gfx::IPipelineState** out);
  Fixed FixedOf(int e, const float flags[2]) const;
  bool KindFits(int e, const float flags[2]) const;
  // Takes what the thread has made, and asks it for those that are missing.
  void MakeKinds(const float flags[2], const uint32_t shows[kEmitters]);
  // Ours: how many slots of an emitter a step can change, and how many of them can be on the screen after it, counted
  // back from the one that is spawned next: it fills them one after the other, round and round.
  void Look(int e, uint32_t spawned, float dt, uint32_t& moves, uint32_t& shows);
  struct Living {
    double end = 0.0;  // of clock_: when the last of them is over
    uint32_t slots = 0;
  };
  using Rule =
      std::array<float, 3>;  // how an emitter's pieces are born and end: e_spawn.x, e_spawn2.z, the longest e_life
  Rule RuleOf(int e) const {
    const auto& n = emitters_[e].numbers;
    return {n[7][0], n[8][2], n[0][1] > 0.0f ? std::max(n[0][0], n[0][1]) : 0.0f};
  }
  gfx::IRenderDevice* device_ = nullptr;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_, particles_, points_, rings_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> sim_pso_, draw_pso_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> sim_srb_, draw_srb_;
  gfx::RefCntAutoPtr<gfx::IShader> draw_vs_, draw_ps_;
  gfx::RefCntAutoPtr<gfx::ITexture> blank_2d_, blank_array_, own_sprites_;
  gfx::ITextureView* sprites_ = nullptr;
  gfx::TEXTURE_FORMAT format_ = gfx::TEX_FORMAT_UNKNOWN;
  Emitter emitters_[kEmitters];
  int count_ = 0;
  uint32_t first_[kEmitters] = {}, cursor_[kEmitters] = {}, total_ = 0, max_slots_ = 0, max_points_ = 0;
  double clock_ = 0.0;  // seconds, the sum of the steps
  std::deque<Living> living_[kEmitters];
  Rule rules_[kEmitters] = {};
  bool born_[kEmitters] = {};    // a bubble whose slots are all born
  bool clear_ = true, failed_ = false, do_all_ = false;
  Kind kinds_[kEmitters];
  bool by_kind_ = false, wait_kinds_ = false;
  int kinds_drawn_ = 0, kinds_made_ = 0;
  uint32_t slots_moved_ = 0, slots_drawn_ = 0;
  std::chrono::steady_clock::time_point kinds_again_;
  std::future<std::vector<Kind>> making_kinds_;  // the last member: it waits for its thread before the others go
};

}  // namespace bf::render::weather
