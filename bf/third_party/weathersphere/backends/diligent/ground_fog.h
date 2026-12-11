// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// NativeXRenderer - the ground fog pushed about (internal; D231, 21 Nov 2026), a fluid since D267 (29 Nov 2026).
//
// The user, 21 Nov 2026: "low-cost, close to the ground fog that can be pushed around by any dynamic object, bullet
// shots, explosions, vehicles, characters, wind and rain, but regenerates itself." And on 29 Nov 2026: a real fluid,
// that drifts and swirls and reacts to what moves through it: stirring, wakes, parting and curling back in, with no
// visible tiling or noise loops.
//
// D267: a 2D stable-fluids grid round the eye (kTexels x kTexels over kSize metres), stepped at 60 Hz: the air's own
// motion (x, z), an expansion rate (blasts and shots), and the fog it carries: how much is there (1 at rest), where it
// was carried from (an offset in metres, which the fog pass adds to where it reads its billows, so they swirl with the
// air) and how stirred it is. Each step (Stam 1999, Harris 2004): MacCormack advection (Selle et al. 2008, limited to
// the carried-from texels' range) of the motion and the fog, along the motion, the wind and a curl-noise drift
// (Bridson et al. 2007: divergence-free eddies, zero along what stands in the fog, from a gradient noise that drifts
// with the wind and changes with time, wrapped only after 256 of its cells: no loop); vorticity confinement (Fedkiw,
// Stam and Jensen 2001) from the last step's curl; what moves through the fog sets the air there moving with it and
// throws the fog there up; then the pressure projection (Jacobi, warm-started from the last step) makes the air go
// round it and round what stands, so the fog parts ahead of a soldier or a vehicle and curls back in behind it. A
// blast is an expansion source in the projection. The fog comes back to its rest in about twelve seconds.
//
// D267, third step (the user, 30 Nov 2026: "Can we give the fog object collision too? Otherwise it just floats through
// walls and objects"): the wind is in the air's own motion (it goes round what stands, with the rest), and the fog
// pass's billows are carried by the air alone, by two layers of where-it-came-from offsets that start again in turn
// (a flow map: each lasts kFlowPeriod seconds, weighed in and out, so its start is never seen), not drifted by the
// wind evenly through walls. The level's rooms (D222's boxes) stand in the fog wherever they are, seen or not, and no
// fog lies inside them. What moves through the fog is a box the size of its parts (a vehicle), or a circle.

#pragma once

#include <cstdint>
#include <vector>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "Query.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"

namespace native_x_renderer {

class GroundFog {
 public:
  static constexpr uint32_t kTexels = 256;
  static constexpr float kSize = 128.0f;  // metres across (D267: half a metre a texel, a soldier's wake shows)
  static constexpr int kMaxPushers = 32;
  static constexpr int kMaxRooms = 16;
  static constexpr float kFlowPeriod = 8.0f;  // seconds each of the billows' two carried layers lasts
  // What pushes the fog in a step: 0 something moving through it (its place, its motion, its radius), 1 a blast (its
  // place, its radius, `strength` the air's speed at its middle, m/s), 2 a shot (from its place to `to`, `strength`
  // the air's speed along it).
  struct Pusher {
    int kind = 0;
    float position[3] = {};
    float velocity[3] = {};  // kind 2: where the shot ends
    float radius = 1.0f;
    float strength = 1.0f;
    // Kind 0, a box (half > 0): its footprint's axis (x, z, unit) and its half sizes along it and across, metres;
    // `radius` then the margin round it.
    float axis[2] = {1.0f, 0.0f};
    float half[2] = {};
  };
  // A room of a building (D222's NightRoom on the ground): its middle (x, z), its axis (x, z, unit), its half sizes along
  // it and across.
  struct Room {
    float centre[2] = {};
    float axis[2] = {1.0f, 0.0f};
    float half[2] = {};
  };
  struct Step {
    float eye[3] = {};
    float dt = 1.0f / 30.0f;
    double seconds = 0.0;      // the world's time
    float wind[2] = {};        // m/s along x and z
    float gust = 0.0f;         // the gusts' strength, m/s
    float rain = 0.0f;         // 0 to 1
    float sea = 0.0f, top = 28.0f;  // the layer: from the sea's height to its top over it
    bool layer_known = false;  // false: what pushes is not left out by its height
    // What stands in the fog (the user, 21 Nov 2026: "it shouldn't flow through objects, but around them"; "use the
    // heightmap of the terrain, and anything not part of that terrain is considered by the fog to be an object the fog
    // has to collide with"): the view (its depth, and the camera as sky.h's Inputs has it: the view's 0 to 1
    // coordinate to NDC, the world from clip x, y and w, the stored depth's numerator, the view's size in pixels) and
    // the level's terrain (grass.h's TerrainFrame: its heightmap and how the world lies on it). Null: nothing new is
    // marked this step. What is seen 25 cm to 1.8 m over the terrain (a wall's foot, a hull, a crate, sandbags) is
    // marked solid where it stands; where the terrain itself is seen and nothing over it, the mark is taken off (a
    // tank that drove off); unseen, a mark fades in about a minute.
    Diligent::ITextureView* depth = nullptr;
    float to_ndc[4] = {};
    float inverse[3][3] = {};
    float depth_near = 0.1f;
    Diligent::ITextureView* terrain = nullptr;
    float terrain_scale[4] = {}, terrain_offset[4] = {}, terrain_uv[4] = {};
    float terrain_size = 0.0f, terrain_decode = 0.0f, sea_floor = -1e9f;  // sea_floor: the sea's height (the ground under it counts as it)
    uint32_t width = 0, height = 0;
    const Room* rooms = nullptr;  // the nearest (at most kMaxRooms)
    int room_count = 0;
  };
  // The billows' two carried layers now (for the fog pass): each layer's age (s) and layer 0's weight; each layer's
  // shift in the noise (m, new each time it starts again); the wind (m/s, x and z: beyond the field each layer is carried
  // by it alone).
  struct Flow {
    float age[2] = {};
    float weight0 = 0.5f;
    float shift[2][2] = {};
    float wind[2] = {};
  };

  // The shader's source (for the offline compile check).
  static const char* ShaderSource();
  bool Initialize(Diligent::IRenderDevice* device);
  bool Ready() const { return ready_; }
  // One step, recorded on the context.
  void Advance(Diligent::IDeviceContext* context, const Step& step, const Pusher* pushers, int count);
  // The field now (null before the first step): the billows' two layers' offsets (rg, ba; m), and how much fog (r; 1 at
  // rest), how stirred (g) and how much of it is inside a room (b); and its place: the world's x and z of its first
  // texel's corner.
  Diligent::ITextureView* View() const { return view_; }
  Diligent::ITextureView* AmountView() const { return amount_view_; }
  const Flow& flow() const { return flow_; }
  const float* origin() const { return origin_; }
  // What stands in the fog (R16F, 0 to 1; the field's place), for a developer's view (NXR_GROUND_FOG_DEBUG=1); with
  // NXR_GROUND_FOG_PICTURE=1 instead the fluid (D267): how much fog, over a checkerboard carried as the fog was.
  Diligent::ITextureView* Solid() const;

 private:
  void TimerBegin(Diligent::IDeviceContext* context);
  void TimerEnd(Diligent::IDeviceContext* context);
  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  // D267: the solver's passes (predict, correct and push, divergence and curl, Jacobi, project) and their bindings.
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> predict_pso_, correct_pso_, divergence_pso_, jacobi_pso_, project_pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> predict_srb_, correct_srb_, divergence_srb_, jacobi_srb_, project_srb_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> motion_[2];  // the air: x, z (m/s), the expansion rate (1/s)
  Diligent::RefCntAutoPtr<Diligent::ITexture> field_[2];   // the billows' two layers: carried from (x, z offsets, m)
  Diligent::RefCntAutoPtr<Diligent::ITexture> amount_[2];  // the fog: how much, how stirred, how much inside a room
  Diligent::RefCntAutoPtr<Diligent::ITexture> guess_motion_, guess_fog_, guess_amount_;  // the MacCormack prediction (and the curl noise)
  Diligent::RefCntAutoPtr<Diligent::ITexture> aux_[2];     // the divergence to take off, the curl
  Diligent::RefCntAutoPtr<Diligent::ITexture> pressure_[2];
  Diligent::RefCntAutoPtr<Diligent::ITexture> picture_;  // the developer's view
  bool show_picture_ = false;
  // What stands in the fog: carried to the field's new place and faded, then marked from the view; read by the step.
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> carry_pso_, mark_pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> carry_srb_, mark_srb_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> mark_constants_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> solid_[2];
  Diligent::RefCntAutoPtr<Diligent::ITexture> no_height_;
  Diligent::RefCntAutoPtr<Diligent::ITextureView> terrain_;  // the terrain's heightmap as last told, and how it lies
  float terrain_k_[4][4] = {};
  Diligent::RefCntAutoPtr<Diligent::ITexture> seen_;  // this frame's marks (bit 0 something stands there, bit 1 bare ground seen)
  int solid_index_ = 0;
  Diligent::ITextureView* view_ = nullptr;
  Diligent::ITextureView* amount_view_ = nullptr;
  Flow flow_;
  double flow_age_[2] = {0.0, kFlowPeriod * 0.5};
  uint32_t flow_cycle_[2] = {0, 1};
  int index_ = 0, aux_index_ = 0, pressure_index_ = 0;
  float origin_[2] = {};
  double drift_[2][2] = {};  // the curl noise's drift with the wind, in its cells (wrapped at 256)
  int iterations_ = 16;
  float confinement_ = 0.35f;
  bool placed_ = false, ready_ = false;
  // The steps' GPU time (duration queries, read when they come round again), logged every 600 steps.
  static constexpr int kQueries = 4;
  Diligent::RefCntAutoPtr<Diligent::IQuery> queries_[kQueries];
  bool query_pending_[kQueries] = {}, query_active_ = false, queries_failed_ = false;
  int query_index_ = 0, timer_steps_ = 0;
  double timer_total_ms_ = 0.0, timer_max_ms_ = 0.0;
};

}  // namespace native_x_renderer
