// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer xmas_boss.h of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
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
// own space and posed in the vertex shader (its lean, its arms, its mouth, its glow); of the rest, in the world's space,
// what moves is built each frame (things.h). Lit as the decorations are (the sky's sun and ambient), its eyes, star, lights and the warning
// emissive. With nothing set (the mode off) nothing here runs.
#pragma once
#include "common.h"
#include "things.h"

#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace bf::render::event {

class XmasBossDraw {
 public:
  // What Draw into `scene` will ask for, and DrawFx into the same without its samples, before the first of them.
  void Ahead(gfx::IRenderDevice* device, const Into& scene, Recipes& recipes);
  bool Draw(gfx::IRenderDevice* device, gfx::IDeviceContext* context, const TerrainFrame& terrain, double hour,
            float weather, float noon_azimuth, gfx::ITextureView* color_rtv, gfx::ITextureView* depth_dsv,
            uint64_t frame);
  // D426: the see-through effects Draw built this frame (spray, foam, the storm's wisps, lightning's glow), drawn after
  // the game's sea and the fog (the sea would cover them before it): blended, the depth tested, not written.
  bool DrawFx(gfx::IRenderDevice* device, gfx::IDeviceContext* context, uint64_t frame,
              gfx::ITextureView* color_rtv, gfx::ITextureView* depth_dsv);

 private:
  struct Pass {
    gfx::RefCntAutoPtr<gfx::IPipelineState> pso;
    gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> srb;
  };
  bool Start(gfx::IRenderDevice* device);
  void Programs(gfx::IRenderDevice* device);
  void Describe(const Into& into, bool fx, const Described& use);
  Pass* GetPass(const Into& into, bool fx);
  struct Kept {
    gfx::RefCntAutoPtr<gfx::IBuffer> buffer;
    size_t capacity = 0;  // vertices
  };
  bool Upload(gfx::IDeviceContext* context, Kept& kept, const ThingVertices& verts, const Things::Range* ranges,
              size_t range_count, const char* name);

  bool tried_ = false, ready_ = false;
  gfx::IRenderDevice* device_ = nullptr;
  gfx::RefCntAutoPtr<gfx::IShader> vs_, ps_, fx_ps_;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_, tree_;
  uint32_t tree_count_ = 0;
  Things things_;
  Kept world_, effects_;
  std::map<std::pair<Into, bool>, Pass> passes_;
};

}  // namespace bf::render::event
