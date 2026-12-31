// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_ice.h of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
// NativeXRenderer - D602: Wake Island Frozen's ice (TekRantGaming, 13 Dec 2026: "freeze the water make it walkable
// for players it should use ice textures you find online"; 1943 Reborn's docs/CHRISTMAS-FROZEN.md).
//
// The game raises the lagoon's ground to the ice's top (bf/src/xmas_frozen.cpp: the soldiers walk on it, the server's
// physics and every player's the same) and gives the renderer the ice's place (SetFrozenIce, native_x_renderer.h): a
// field of the signed distance to its edge and where the open sea is beside it. The renderer draws:
//   - its top: flat tiles a few centimetres over the raised ground, cut to the field's edge (a ragged line, a little
//     noise on the field's), into the scene's colour and depth at the AO's moment, once per depth partition (as the
//     Christmas decorations, christmas.h). Its look from three CC0 ambientCG sets (data/christmas/ice, packed by
//     tools/xmas_frozen/textures.py): a frosted surface with its cracks and scratches over a darker, clearer layer
//     seen a little below it (the view's parallax: the ice's depth), white where it is frosted, blue-green where it
//     is clear; the sky's reflection by Fresnel and the sun's glint on the smooth parts; lit by the sky's sun and
//     ambient (SkyLightUnderClouds), the sun's light off where the game's own shadow map has something over it (the
//     snow cover's look-up, D302: soldiers', vehicles' and buildings' shadows fall on the ice);
//   - its side where the open sea is beside it (the east line): a slab's face from its top to under the water;
//   - a cover in the rain's and snow's blocker map (D304) over its middle, so the fog pass lays its snow only in a
//     ragged band along the shores (the drifts) and not over the whole ice.
// Nothing without SetFrozenIce's field (any other level, or the mode off): the level is then as it always was.
#pragma once
#include "common.h"

#include <cstdint>
#include <map>
#include <utility>
#include <vector>


namespace bf::render::event {

class ChristmasIce {
 public:
  // What Draw into `scene` and DrawCover will ask for, before the first of them.
  void Ahead(gfx::IRenderDevice* device, const Into& scene, Recipes& recipes);
  // Its top and side into the scene's colour and depth (`view`'s depth partitions). `shadow`/`cascades`: the game's
  // shadow map of this frame and its three cascades' rows (DrawPath::ShadowMap), null if none. True if drawn.
  bool Draw(gfx::IRenderDevice* device, gfx::IDeviceContext* context, const TerrainFrame& view, double hour,
            float weather, float noon_azimuth, gfx::ITextureView* shadow, const float cascades[3][3][4],
            gfx::ITextureView* color_rtv, gfx::ITextureView* depth_dsv);
  // The cover over its middle into the snow's blocker map (`to_map` its rows, `size` its texels). True if drawn.
  bool DrawCover(gfx::IRenderDevice* device, gfx::IDeviceContext* context, gfx::ITextureView* color_rtv,
                 gfx::ITextureView* depth_dsv, const double to_map[16], uint32_t size);

 private:
  struct Pass {
    gfx::RefCntAutoPtr<gfx::IPipelineState> pso;
    gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> srb;
  };
  bool Start(gfx::IRenderDevice* device);
  bool Update(gfx::IRenderDevice* device);  // the field's texture and the meshes, when the game gave another
  void Describe(const Into& into, bool cover, const Described& use);
  Pass* GetPass(const Into& into, bool cover = false);

  gfx::IRenderDevice* device_ = nullptr;
  bool tried_ = false, ready_ = false;
  gfx::RefCntAutoPtr<gfx::IShader> vs_, ps_, cover_ps_;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  std::map<std::pair<Into, bool>, Pass> passes_;
  uint32_t version_ = ~0u;
  gfx::RefCntAutoPtr<gfx::ITexture> field_;
  gfx::RefCntAutoPtr<gfx::IBuffer> mesh_;
  uint32_t top_vertices_ = 0, side_vertices_ = 0;
  float field_info_[4] = {}, top_ = 0.0f;
};

// Begins to read its textures, before anything is drawn with them.
void IcePhotosAhead(gfx::IRenderDevice* device);

}  // namespace bf::render::event
