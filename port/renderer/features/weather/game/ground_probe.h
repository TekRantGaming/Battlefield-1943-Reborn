// The ground's height at a place somebody asked for (api::GroundProbe, api::CameraGround), read from the game's terrain
// heightmap on the GPU and answered a few frames later: the pivot of the turned shadows, how deep the snow lies under the
// eye, a developer's camera.
//
// NativeXRenderer 0.4.8.12's TerrainProbe (terrain.cpp; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer).
// The asks and the answers are kept by the API (../../api/api.h).
#pragma once

#include <cstdint>

#include "../gfx/gfx.h"
#include "scene_view.h"

namespace bf::render::weather {

class GroundProbe {
 public:
  // Somebody waits for an answer: a run is of use.
  bool wanted() const;
  // Reads an answer that has come, and asks the GPU for the next one. `terrain` of this frame with its heightmap's view.
  void run(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const SceneTerrain& terrain, gfx::ITextureView* height,
           uint64_t frame);
  void release();
  uint64_t answers() const { return answers_; }

 private:
  bool make(gfx::IRenderDevice& device);

  int state_ = 0;  // 1 made, -1 cannot be
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_, result_, read_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> pipeline_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> binding_;
  bool sent_ = false;
  uint64_t read_at_ = 0, answers_ = 0;
};

}  // namespace bf::render::weather
