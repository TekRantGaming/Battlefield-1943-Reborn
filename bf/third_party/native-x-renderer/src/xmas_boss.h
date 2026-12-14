// SPDX-License-Identifier: MIT OR Apache-2.0
//
// NativeXRenderer - 1943 Reborn's Christmas boss mode (docs/CHRISTMAS-BOSS.md): the tree monster that rises from the
// sea between Wake Island's carriers, the presents and bauble bombs it throws, its waves, and the carriers' warning.
// Since D426 (the three stage fight, 10 Dec 2026): drawn 1.65 times bigger and textured (procedural patterns), the
// rise's wake and the sea streaming off it, its minions (bauble bats, gingerbread men, dark angels), its storm's
// hurricane and lightning, and see-through effects (spray, foam, mist, glows) drawn after the sea (DrawFx).
//
// What to draw comes from the game each frame (SetBoss, native_x_renderer.h: bf/src/xmas_boss_client.cpp works it out
// from the server's state); the renderer only draws it. All our own procedural meshes (cones, spheres, tubes made
// here; no art from the game or from anywhere else), drawn where the Christmas decorations are (the AO's moment, into
// the scene's colour and depth, once per depth partition of the terrain's draws). The tree's mesh is built once in its
// own space and posed in the vertex shader (its lean, its arms, its mouth, its glow); the rest is built each frame in
// the world's space. Lit as the decorations are (the sky's sun and ambient), its eyes, star, lights and the warning
// emissive. With nothing set (the mode off) nothing here runs.
#pragma once

#include <cstdint>
#include <map>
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

struct TerrainFrame;

// The boss's screen shake now (BossQuake): its strength (0 to 1) and the seconds since it started; false when none.
bool BossQuaking(float* strength, double* since, double* length);
// D426: the boss's hurricane now (0 to 1; 0 when there is none): the Christmas weather darkens and snows with it.
float BossStormNow();
// D610: a Christmas boss round is on (SetBossRound said so in the last second).
bool BossRoundNow();
// D613: a Present Run round is on (SetPresentRound said so in the last second).
bool PresentRoundNow();

class XmasBossDraw {
 public:
  bool Draw(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, const TerrainFrame& terrain, double hour,
            float weather, float noon_azimuth, Diligent::ITextureView* color_rtv, Diligent::ITextureView* depth_dsv,
            uint64_t frame);
  // D426: the see-through effects Draw built this frame (spray, foam, the storm's wisps, lightning's glow), drawn after
  // the game's sea and the fog (the sea would cover them before it): blended, the depth tested, not written.
  bool DrawFx(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, uint64_t frame,
              Diligent::ITextureView* color_rtv, Diligent::ITextureView* depth_dsv);

 private:
  struct Pass {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  bool Start(Diligent::IRenderDevice* device);
  Pass* GetPass(Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, uint8_t depth_func, uint32_t samples,
                bool fx);

  bool tried_ = false, ready_ = false;
  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShader> vs_, ps_, fx_ps_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_, tree_, world_, fx_buffer_;
  uint32_t tree_count_ = 0, world_capacity_ = 0, fx_capacity_ = 0;
  std::map<std::tuple<int, int, int, int>, Pass> passes_;
};

}  // namespace native_x_renderer
