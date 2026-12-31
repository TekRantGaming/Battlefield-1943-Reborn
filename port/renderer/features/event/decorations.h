// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas.h of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
// Copyright (c) 2026 Bryan J. Amrein (ZALIAS™).
//
// NativeXRenderer - the 1943 maps' Christmas event (D316): its switch, and the decorations the renderer draws while
// it is on: snowmen on open ground beside the level's buildings, and a decorated fir in each building's room.
//
// The switch: the event server alone (D414): SetChristmas (native_x_renderer.h), from an official server's events.json
// through the game's comms. ChristmasOn() is the one place the whole event asks; SetChristmas logs each change.
//
// The decorations are our own procedural meshes (spheres, cones, cylinders made here; no art from the game or from
// anywhere else), drawn at the end of the main view's opaque draws (before the AO), once per depth partition of the
// terrain's draws, into the scene's colour and depth. The snowmen stand on the terrain's own heightmap (read in the
// vertex shader, as terrain.cpp reads it); the trees on the rooms' floors (the
// night rooms of D222, night_lamps.cpp). Their light: the sky's sun and ambient multipliers (SkyLightUnderClouds),
// the baubles and the star emissive only (no light source). With the switch off nothing here runs.
#pragma once
#include "common.h"
#include "bulbs.h"
#include "in_view.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>
#include <utility>
#include <vector>

namespace bf::render::event {

class ChristmasModels;

// D318: a shell's blast at `position` (y under -9000: on the terrain), its `radius` in metres: the snow it clears.
// From any thread.
void ChristmasBlast(const float position[3], float radius);

class ChristmasDecorations {
 public:
  // What Draw into `scene` and DrawCraters will ask for, before the first of them.
  void Ahead(gfx::IRenderDevice* device, const Into& scene, Recipes& recipes);
  // The level's rooms and lamps (D317: the tinsel hangs between the telegraph poles), whenever they were given: laid
  // out when they are others than the last. A thread does that, for it takes some 20 ms; until it is done nothing is
  // drawn. The rooms come while the level loads, five seconds before its loading screen goes.
  void Level(gfx::IRenderDevice* device, const std::vector<NightRoom>& rooms, uint64_t rooms_version,
             const std::vector<NightLamp>& lamps);
  // The decorations into the scene's colour and depth (the AO's moment); the hour, weather and the sun's noon azimuth
  // as the sky has them. True if drawn.
  bool Draw(gfx::IRenderDevice* device, gfx::IDeviceContext* context, const TerrainFrame& terrain, double hour,
            float weather, float noon_azimuth, gfx::ITextureView* color_rtv, gfx::ITextureView* depth_dsv);
  // D318: the blasts' cleared patches into the snow's blocker map (the highest kept), by `to_map`. True if drawn.
  bool DrawCraters(gfx::IRenderDevice* device, gfx::IDeviceContext* context, const TerrainFrame& terrain,
                   gfx::ITextureView* color_rtv, gfx::ITextureView* depth_dsv, const double to_map[16], uint32_t size);
  uint64_t drawn_vertices() const { return drawn_vertices_; }  // since the start, of every partition
  // D417: presents under each tree (the models' gift box, christmas_models.h), added to this frame's models.
  void AddPresents(ChristmasModels& models);
  // D422: the gingerbread houses' sweets (the models' gumdrop): along the ridge and down both sides of each beach
  // house's roof (the rooms of D222 whose roof falls 0.495 m a metre), only on a house whose roof the game drew this
  // frame or the last (`seen`: each room's last frame, `frame` this one), so not on a ruin.
  void AddSweets(ChristmasModels& models, const std::vector<NightRoom>& rooms, const std::vector<uint64_t>& seen,
                 uint64_t frame);
  // D539: the tinsel's bulbs, none before the level is laid out, and the clock their glass beats by (bulbs.h makes lamps
  // of them).
  const std::vector<Bulb>& Bulbs() const;
  static float BulbSeconds();

 private:
  struct Pass {
    gfx::RefCntAutoPtr<gfx::IPipelineState> pso;
    gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> srb;
  };
  bool Start(gfx::IRenderDevice* device);
  void Describe(const Into& into, bool crater, const Described& use);
  Pass* GetPass(const Into& into, bool crater = false);
  struct Laid;
  static void Layout(gfx::IRenderDevice* device, const std::vector<NightRoom>& rooms, const std::vector<NightLamp>& lamps,
                     Laid& laid);
  static void AddGroup(Laid& laid, const std::vector<float>& mesh, uint32_t first, float along_x, float along_z);
  const Laid* laid() const;  // null until the level's is done

  bool tried_ = false, ready_ = false;
  gfx::IRenderDevice* device_ = nullptr;
  gfx::RefCntAutoPtr<gfx::IShader> vs_, ps_, crater_ps_;
  gfx::RefCntAutoPtr<gfx::IBuffer> crater_vertices_;
  uint32_t crater_vertex_count_ = 0;
  double craters_built_ = -1.0;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  // Each garland, tree and snowman: its vertices, and the box they are in (a snowman's height is the terrain's under it).
  struct Group {
    uint32_t first = 0, count = 0;
    bool on_ground = false;
    Box box;
  };
  std::vector<std::pair<uint32_t, uint32_t>> runs_;  // of one partition: first vertex and count
  uint64_t drawn_vertices_ = 0;
  uint64_t laid_version_ = ~0ull, laid_lamps_ = ~0ull;
  struct TreeSpot {
    float at[3], x[2], z[2], height;  // its foot, its room's level axes (x and z, unit), its height
  };
  // What a level's layout comes to. Its thread keeps it alive too, so another level can come before it is done.
  struct Laid {
    std::vector<Group> groups;
    std::vector<TreeSpot> tree_spots;  // D417
    std::vector<Bulb> bulbs;           // D539: the tinsel's
    gfx::RefCntAutoPtr<gfx::IBuffer> vertices;
    uint32_t vertex_count = 0;
    std::atomic<bool> there{false};  // set by the thread, after all above
  };
  std::shared_ptr<Laid> laid_;
  std::map<std::pair<Into, bool>, Pass> passes_;
};

}  // namespace bf::render::event
