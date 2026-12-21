// SPDX-License-Identifier: MIT OR Apache-2.0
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

#include <cstdint>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "TextureView.h"

namespace native_x_renderer {

class ChristmasModels;
struct NightLamp;
struct NightRoom;
struct TerrainFrame;
struct WorldState;

// The Christmas event is on now (the event server says so: SetChristmas, D414).
bool ChristmasOn();

// D317: the event's weather preset ("Christmas"): while ChristmasOn(), the world (the match's or the player's own) is
// a held dusk (17.17 h) under a light overcast (cover 0.75, weather 0.3), and the snow's state quantities are a light
// snowfall (rain_here 0.3 at -3 C) on a lying cover of 0.75, whatever the host or the settings say. Off: untouched.
void ChristmasWorld(WorldState& w);
void SetChristmasSnowBursts(bool on);  // D667: native_x_renderer_christmas_snow_bursts
bool ChristmasSnowBursts();
void SetChristmasStorm(bool on);  // D545: native_x_renderer_christmas_storm
void ChristmasWeather(float* temperature, float* snow_cover, float* rain_here);

// D318: a blast (fog_events' explosions, as FogBlast has them): while the event is on it clears a round patch of the
// lying snow, `radius` metres, that fills in again over three minutes.
void ChristmasBlast(const float position[3], float radius);

class ChristmasDecorations {
 public:
  // The decorations into the scene's colour and depth (the AO's moment). `rooms` with its version (laid out again
  // when it changes), the level's lamps (D317: the tinsel between the telegraph poles); the hour, weather and the
  // sun's noon azimuth as the sky has them. True if drawn.
  bool Draw(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, const TerrainFrame& terrain,
            const std::vector<NightRoom>& rooms, uint64_t rooms_version, const std::vector<NightLamp>& lamps, double hour,
            float weather, float noon_azimuth, Diligent::ITextureView* color_rtv, Diligent::ITextureView* depth_dsv);
  // D318: the blasts' cleared patches into the rain's and the snow's blocker map (D304; `to_map` its rows, `size` its
  // texels): a cover 1.6 m over the terrain there, so the fog pass lays no snow under it. True if any was drawn.
  bool DrawCraters(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, const TerrainFrame& terrain,
                   Diligent::ITextureView* color_rtv, Diligent::ITextureView* depth_dsv, const double to_map[16],
                   uint32_t size);
  // D417: presents under each tree (the models' gift box, christmas_models.h), added to this frame's models; the trees
  // are those of the last Draw's layout.
  void AddPresents(ChristmasModels& models);
  // D422: the gingerbread houses' sweets (the models' gumdrop): along the ridge and down both sides of each beach
  // house's roof (the rooms of D222 whose roof falls 0.495 m a metre), only on a house whose roof the game drew this
  // frame or the last (`seen`: each room's last frame, `frame` this one), so not on a ruin.
  void AddSweets(ChristmasModels& models, const std::vector<NightRoom>& rooms, const std::vector<uint64_t>& seen,
                 uint64_t frame);
  // D539: the tinsel's bulbs as lights (the user, 14 Dec 2026: "We also need the christmas lights to emit colored
  // light at all times"): a point light at each bulb of the last Draw's layout, in its own colour, `strength` times its
  // twinkle (as its glass shows it), reaching `range` metres. Appended to `out`; none before the first layout.
  void BulbLights(std::vector<NightLamp>& out, float strength, float range, float halo) const;
  // D539: the palms' strings of bulbs as `count` lights up each trunk to `height` metres, from `places` (DrawPath's
  // XmasPalmPlaces: origin and up axis, 6 floats each).
  void PalmLights(const std::vector<float>& places, std::vector<NightLamp>& out, float strength, float range,
                  float height, int count) const;

 private:
  struct Pass {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  bool Start(Diligent::IRenderDevice* device);
  Pass* GetPass(Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, uint8_t depth_func, uint32_t samples,
                bool crater = false);
  void Layout(Diligent::IRenderDevice* device, const std::vector<NightRoom>& rooms, const std::vector<NightLamp>& lamps);

  bool tried_ = false, ready_ = false;
  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShader> vs_, ps_, crater_ps_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_, vertices_, crater_vertices_;
  uint32_t vertex_count_ = 0, crater_vertex_count_ = 0;
  uint64_t laid_version_ = ~0ull, laid_lamps_ = ~0ull;
  struct TreeSpot {
    float at[3], x[2], z[2], height;  // its foot, its room's level axes (x and z, unit), its height
  };
  std::vector<TreeSpot> tree_spots_;  // D417
  std::vector<float> bulbs_;  // D539: the tinsel's bulbs: x, y, z, their kind (colour) and glow (beat), each
  double craters_built_ = -1.0;
  std::map<std::tuple<int, int, int, int, int>, Pass> passes_;
};

}  // namespace native_x_renderer
