// SPDX-License-Identifier: MIT OR Apache-2.0
// Copyright (c) 2026 Bryan J. Amrein (ZALIAS™).
//
// NativeXRenderer - the 1943 maps' Christmas event (D316): its switch, and the decorations the renderer draws while
// it is on: snowmen on open ground beside the level's buildings, and a decorated fir in each building's room.
//
// The switch: native_x_renderer_christmas = auto (the default: on from 20 Dec to 6 Jan by the local clock), on or off.
// ChristmasOn() is the one place the whole event asks; it logs one line when it first decides and when it changes.
//
// The decorations are our own procedural meshes (spheres, cones, cylinders made here; no art from the game or from
// anywhere else), drawn at the end of the main view's opaque draws (where the grass prototype is drawn, before the
// AO), once per depth partition of the terrain's draws, into the scene's colour and depth. The snowmen stand on the
// terrain's own heightmap (read in the vertex shader, as the grass reads it); the trees on the rooms' floors (the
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

struct NightLamp;
struct NightRoom;
struct TerrainFrame;
struct WorldState;

// The Christmas event is on now (native_x_renderer_christmas; auto: 20 Dec to 6 Jan, local time).
bool ChristmasOn();

// D317: the event's weather preset ("Christmas"): while ChristmasOn(), the world (the match's or the player's own) is
// a held dusk (17.17 h) under a light overcast (cover 0.75, weather 0.3), and the snow's state quantities are a light
// snowfall (rain_here 0.3 at -3 C) on a lying cover of 0.75, whatever the host or the settings say. Off: untouched.
void ChristmasWorld(WorldState& w);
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
  double craters_built_ = -1.0;
  std::map<std::tuple<int, int, int, int, int>, Pass> passes_;
};

}  // namespace native_x_renderer
