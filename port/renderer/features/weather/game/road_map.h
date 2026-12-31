// The level's roads seen from above, for the snow that lies on the world (D668): each road is drawn once, whole, into a
// map over the heightmap's square when it is first seen, and nothing more until another is. So neither the gun, a
// soldier nor the picture's edge cuts into the strip the snow keeps off.
//
// NativeXRenderer 0.4.8.14's UpdateRoadMap (renderer.cpp), KeepRoadDraw and DrawRoadMap (draw.cpp; MIT, Copyright (c)
// 2026 Gustavo Garcia: LICENSE-NativeXRenderer) on our draw path. There a road is in the map one frame after it was first
// seen, here in the same one.
//
// One thread at a time, the one that draws.
#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

#include "../../../draw/src/host_draw.h"
#include "../../game/frame.h"
#include "../../game/matrices.h"
#include "../gfx/gfx.h"
#include "replays.h"
#include "scene_masks.h"
#include "scene_view.h"

namespace bf::render::weather {

class RoadMap {
 public:
  // The frame's end: whether the next one's roads are looked at. What was kept goes.
  void present(bool on);
  bool on() const { return on_; }

  // A road's draw (ShaderFacts::channels, 2) in the scene, with its depth, not the weapon's.
  void drawn(draw::HostDraws& draws, const features::DrawInfo& info);

  // Every frame before the fog's pass while the snow is held by the world, whether any lies or not: the kept roads go
  // into the map, over the square of `terrain`'s heightmap, which is begun again with another level's. Its view, or null
  // while there is none. `context` records, and is closed while the draw path draws into the same command buffer.
  gfx::ITextureView* update(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                            const SceneTerrain& terrain);
  // The GPU must be done with it. `draws`: the session's.
  void release(draw::HostDraws* draws);

  struct Counts {
    uint64_t begun = 0, drawn = 0, waiting = 0, refused = 0, no_camera = 0;
  };
  const Counts& counts() const { return counts_; }

 private:
  struct Kept {
    draw::RecordedDraw draw;
    uint64_t name = 0;
    size_t values = 0;  // its constants' place in values_: the system's, then the vertex shader's
    uint32_t camera = 0;
    bool transposed = false;
  };
  uint32_t draw(gfx::IDeviceContext& context, draw::HostDraws& draws, const float (&to_map)[4][4]);

  bool on_ = false, failed_ = false;
  gfx::RefCntAutoPtr<gfx::ITexture> map_;
  float square_[4] = {};  // u = x of[0] + of[1], v = z of[2] + of[3]
  bool begun_ = false;
  std::chrono::steady_clock::time_point seen_{};
  NameTable<bool> in_map_;  // the roads by their names: whether they are done with
  std::vector<Kept> kept_;
  std::vector<uint8_t> values_;
  features::VertexConstants scratch_;
  ReplayProgram program_;
  uint32_t told_ = 0, roads_ = 0;
  Counts counts_;
};

}  // namespace bf::render::weather
