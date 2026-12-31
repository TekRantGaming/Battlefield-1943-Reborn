// The view's draws drawn a second time for the weather, on our draw path (HostDraws::recorded and replay):
//
//   SnowModels    which draws are a vehicle's, or a model's that takes little snow, by the lists of the game's profile
//                 and by where a listed model stands.
//   SurfaceMask   what the pixels of the view are, for the fog's pass that lays the snow and the wet on the world. Red:
//                 foliage the snow dusts. Green: a road it keeps off, unless the roads have their own map (road_map.h).
//                 Blue: the grass it whitens. Alpha: 1 no water runs off it, 0.8 a vehicle (no snow), 0.5 cloth (the wet
//                 only darkens it), 0.2 a deck (light snow).
//   BlockerMap    the world seen along the way the rain or the snow falls: what stands under a roof. Its draws are
//                 spread over some frames, each model always in the same one.
//
// The rules are NativeXRenderer 0.4.8.14's (D304, D306, D427, D447, D448, D450, D475, D481, D485, D504, D527, D641,
// D642, D643, D647, D668 in its draw.cpp and renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia:
// LICENSE-NativeXRenderer).
//
// Host C++20 with the Vulkan headers. One thread at a time, the one that draws.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../../../draw/src/host_draw.h"
#include "../../game/frame.h"
#include "../../game/matrices.h"
#include "../gfx/gfx.h"
#include "replays.h"
#include "scene_view.h"

namespace bf::render::weather {

// What the rules below ask of a draw's two shaders. The lists they stand in are of the game's profile and stay as they
// are, so the last answers are kept: a match has some thousand draws a frame and some hundred pairs of shaders.
struct ShaderFacts {
  uint64_t vertex = 0, pixel = 0;
  uint8_t place = features::kNoRegister;  // the first of the three registers that hold the model's place
  uint8_t channels = 0;                   // of the surface mask (SurfaceMask::Wants)
  bool camera = false;                    // its matrices are known (features::matrix_registers)
  bool grass = false;                     // a blade of grass, which keeps nothing off the ground
  bool known = false;
};
class SceneShaders {
 public:
  const ShaderFacts& of(const features::DrawInfo& info) {
    const uint64_t pixel = info.pixel_shader ? info.pixel_hash : 0;
    ShaderFacts& f = kept_[((info.vertex_hash ^ pixel * 0x9E3779B97F4A7C15ull) >> 32) & 1023];
    if (!f.known || f.vertex != info.vertex_hash || f.pixel != pixel) look(info.vertex_hash, pixel, f);
    return f;
  }

 private:
  void look(uint64_t vertex, uint64_t pixel, ShaderFacts& out) const;
  ShaderFacts kept_[1024];
};

// Values by a name of 64 well mixed bits, in one piece of memory: a map of nodes costs a draw more than its rules do.
template <class Value>
class NameTable {
 public:
  // The value of `name`, made when it is new. It stays where it is until the next call.
  Value& at(uint64_t name, bool& fresh) {
    if (2 * (used_ + 1) > rows_.size()) grow([](const Value&) { return true; });
    name += !name;  // 0 is a free row
    size_t i = name & (rows_.size() - 1);
    while (rows_[i].name && rows_[i].name != name) i = (i + 1) & (rows_.size() - 1);
    fresh = !rows_[i].name;
    if (fresh) rows_[i].name = name, ++used_;
    return rows_[i].value;
  }
  size_t size() const { return used_; }
  void clear() { rows_.clear(), used_ = 0; }
  // Only those `keep` answers for stay.
  template <class Keep>
  void thin(const Keep& keep) {
    grow(keep);
  }

 private:
  struct Row {
    uint64_t name = 0;
    Value value{};
  };
  template <class Keep>
  void grow(const Keep& keep) {
    std::vector<Row> old = std::move(rows_);
    size_t kept = 1;
    for (const Row& row : old) kept += row.name && keep(row.value);
    size_t size = 1024;
    while (size < 4 * kept) size *= 2;
    rows_.assign(size, Row());
    used_ = 0;
    for (const Row& row : old) {
      bool fresh = false;
      if (row.name && keep(row.value)) at(row.name, fresh) = row.value;
    }
  }
  std::vector<Row> rows_;  // a power of two, at most half of it used
  size_t used_ = 0;
};

class SnowModels {
 public:
  // The frame's end. `unlit`: the models with no lamp count too (native_x_renderer_wet_unlit_models).
  void present(bool unlit);
  // A vehicle's body: a draw of the main view with a listed model's index count.
  bool body(const features::DrawInfo& info) const;
  // A vehicle's draw: a listed part, a body, or what stands exactly where a body of this frame stands. `place`: the
  // first of the three rows that hold the draw's place, or null.
  bool vehicle(const features::DrawInfo& info, const float* place, bool body);
  // A listed model's draw, or what stands where one stood this frame or the last; `for_good`: where one stood at any
  // time (none of them moves).
  bool light(const features::DrawInfo& info, const float* place, uint32_t vertices, bool for_good);

 private:
  struct Listed {
    uint64_t vertex_shader = 0;
    uint32_t vertices = 0;
  };
  struct Place {
    float at[3] = {};
    uint64_t frame = 0;
  };
  // The index counts of a list, 4096 of them told apart: almost every draw has none of them.
  struct Counts {
    uint64_t bits[64] = {};
    void add(uint32_t count) { bits[count >> 6 & 63] |= 1ull << (count & 63); }
    bool may_have(uint32_t count) const { return bits[count >> 6 & 63] >> (count & 63) & 1; }
  };

  uint64_t frame_ = 1;
  bool listed_ = false;
  std::vector<Listed> light_, bare_;
  std::vector<uint32_t> bodies_;  // sorted
  Counts light_counts_, bare_counts_, body_counts_;
  uint64_t light_until_ = 0;     // the last frame in which a listed model's place still counts
  uint64_t vehicles_here_ = 0;   // a bit for each place of vehicle_places_
  uint32_t version_ = ~0u;
  bool unlit_ = false;
  Place light_places_[8];
  static constexpr uint32_t kVehicles = 64;
  Place vehicle_places_[kVehicles];
  uint32_t vehicles_ = 0;  // this frame's
};

class SurfaceMask {
 public:
  // What the next frame's mask is for. The channels: 1 foliage, 2 roads, 4 grass, 8 no run off, 16 cloth, 32 vehicles,
  // 64 decks; 0: no mask.
  struct Wants {
    uint8_t channels = 0;
    bool vehicles_dry = false;  // the vehicles are kept out of the run off (their bodies' draws, by `wet` below)
    bool near_side = false;     // drawn where it is at the scene's depth or a hair nearer, not at it alone
    bool in_world = false;      // the snow lies by maps of the world (D668): the roads' map is wanted, no roads here
    bool mips = false;
  };
  void set(const Wants& wants);
  bool on() const { return wants_.channels != 0; }

  // A draw our layer drew into the scene with its depth, not the weapon's. `place` as SnowModels::vehicle's, `vehicle`
  // its answer; `wet_body`: a vehicle's body while the vehicles are wet.
  void drawn(draw::HostDraws& draws, const features::DrawInfo& info, const ShaderFacts& facts, const float* place,
             SnowModels& models, bool vehicle, bool wet_body);
  size_t kept() const { return kept_.size(); }

  // The mask of this frame, or null when nothing was drawn into it, with the scene's depth `target`, taken as `depth`,
  // its one sample image up to date.
  // The kept draws go. `context` records, and is closed while the draw path draws into the same command buffer.
  gfx::ITextureView* draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                          gfx::ITexture* depth, const draw::Target& target);
  // The frame's end. What was drawn after this frame's mask stays for the next one's: the game draws its roads on the
  // ground after the opaque end, where the mask is made, so NativeXRenderer's has them a frame late too.
  void present();
  // The GPU must be done with it. `pipelines`: the session's, which let theirs of this module go.
  void release(draw::HostDraws* draws);

  struct Counts {
    uint64_t masks = 0, drawn = 0, waiting = 0;
  };
  const Counts& counts() const { return counts_; }

 private:
  struct Kept {
    draw::RecordedDraw draw;
    uint8_t channels = 0;
    bool lasts = false;  // what it binds is there in the next frame too
    float alpha = 1.0f;
  };

  Wants wants_;
  std::vector<Kept> kept_;
  ReplayProgram program_;
  ReplayTarget mask_;
  Counts counts_;
};

class BlockerMap {
 public:
  struct Wants {
    bool on = false;  // this frame's draws are kept (Sky::BlockerDue)
    uint32_t slice = 0, slices = 1;
    bool skip_grass = false, skip_vehicles = false;
    bool by_place = false;  // a model at rest stays one when its level of detail changes
  };
  void set(const Wants& wants);
  bool on() const { return wants_.on; }

  // As SurfaceMask::drawn.
  void drawn(draw::HostDraws& draws, const features::DrawInfo& info, uint32_t classes, const ShaderFacts& facts,
             const float* place, bool vehicle);

  // Into the map (Sky::BlockerTarget), cleared by the caller, through `to_map` (rows) in place of the view's camera, that
  // of the terrain's first partition. How many were drawn; the kept draws go. `missing`: those whose pipelines are not
  // ready. `context` as SurfaceMask::draw's.
  uint32_t draw(gfx::IDeviceContext& context, draw::HostDraws& draws, gfx::ITextureView* color, gfx::ITextureView* depth,
                const double to_map[16], uint32_t size, const SceneTerrain& terrain, uint32_t* missing);
  void present();

  struct Counts {
    uint64_t maps = 0, kept = 0, drawn = 0, terrain = 0, moving = 0, other_slices = 0, no_camera = 0, off_map = 0,
             waiting = 0;
  };
  const Counts& counts() const { return counts_; }

 private:
  struct Kept {
    draw::RecordedDraw draw;
    size_t values = 0;  // its constants' place in values_: the system's, the vertex shader's, the pixel shader's
    uint32_t cameras = 0;
    uint8_t reg[4] = {};
    bool transposed[4] = {};
    features::Mat4d camera[4] = {};
  };
  // A model at a place: its frames there. Looked at when its slice's turn comes.
  struct Still {
    uint64_t first = 0, last = 0;
    bool rested = false;
  };
  bool moving(uint64_t model, const float* place);  // `model`: its name
  uint32_t slice_of(uint64_t model);

  Wants wants_;
  std::vector<Kept> kept_;
  std::vector<uint8_t> values_;
  features::VertexConstants scratch_;
  uint64_t frame_ = 1;
  NameTable<Still> still_;
  NameTable<uint8_t> slice_of_;
  uint32_t load_[2][16] = {};  // draws a slice, this map's frame and the one before
  Counts counts_;
};

}  // namespace bf::render::weather
