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
#include "Texture.h"
#include "TextureView.h"

namespace native_x_renderer {

struct TerrainFrame;

// The game has given an ice field (SetFrozenIce) and not taken it away.
bool FrozenIceSet();

class ChristmasIce {
 public:
  // Its top and side into the scene's colour and depth (`view`'s depth partitions). `shadow`/`cascades`: the game's
  // shadow map of this frame and its three cascades' rows (DrawPath::ShadowMap), null if none. True if drawn.
  bool Draw(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, const TerrainFrame& view, double hour,
            float weather, float noon_azimuth, Diligent::ITextureView* shadow, const float cascades[3][3][4],
            Diligent::ITextureView* color_rtv, Diligent::ITextureView* depth_dsv);
  // The cover over its middle into the blocker map (`to_map` its rows, `size` its texels). True if drawn.
  bool DrawCover(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, Diligent::ITextureView* color_rtv,
                 Diligent::ITextureView* depth_dsv, const double to_map[16], uint32_t size);

 private:
  struct Pass {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  bool Start(Diligent::IRenderDevice* device);
  bool Update(Diligent::IRenderDevice* device);  // the field's texture and the meshes, when the game gave another
  Pass* GetPass(Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, uint8_t depth_func, uint32_t samples,
                bool cover);

  Diligent::IRenderDevice* device_ = nullptr;
  bool tried_ = false, ready_ = false;
  Diligent::RefCntAutoPtr<Diligent::IShader> vs_, ps_, cover_ps_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  std::map<std::tuple<int, int, int, int, int>, Pass> passes_;
  uint64_t version_ = 0;
  Diligent::RefCntAutoPtr<Diligent::ITexture> field_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> mesh_;
  uint32_t top_vertices_ = 0, side_vertices_ = 0;
  float field_info_[4] = {}, top_ = 0.0f;
};

}  // namespace native_x_renderer
