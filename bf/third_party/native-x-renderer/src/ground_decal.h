// NativeXRenderer - a drawing in the ground (SetGroundDecal, native_x_renderer.h): 1943 Reborn's sand drawing on Wake
// Island (TekRantGaming, 15 Dec 2026: a YouTuber's name and logo "inscribed into the sand ... as if someone's dragged a
// stick in the ground or used their finger"; the game's bf/src/sand_drawing.cpp makes it).
//
// The game gives a mesh laid on the ground (its vertices' world places and the texture's u, v) and a texture of the
// drawn sand's shape: the surface's normal (r along u, g along v), how much darker the turned up sand is (b) and how
// strongly it applies (a). Drawn at the AO's moment over the scene (as the Christmas ice, christmas_ice.h), once per
// depth partition, as a change of the light on what the game drew there: the colour multiplied by the light the
// drawn surface gets from the sky's sun and ambient over what flat ground gets (SkyLightUnderClouds; the sun's part
// off where the game's shadow map has something over it), times its darkening (a 2x multiply blend: 0.5 keeps the
// colour). So the sand keeps its own texture and colour and the grooves are only its light and shade, whatever the
// hour. It fades out between the given distances. Nothing without SetGroundDecal's data.
#pragma once

#include <cstdint>
#include <map>
#include <tuple>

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

// The game has given a drawing (SetGroundDecal) and not taken it away.
bool GroundDecalSet();

class GroundDecalPass {
 public:
  // Into the scene's colour (its depth tested, not written), `view`'s depth partitions. `shadow`/`cascades`: the
  // game's shadow map of this frame and its three cascades' rows (DrawPath::ShadowMap), null if none. True if drawn.
  bool Draw(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, const TerrainFrame& view, double hour,
            float weather, float noon_azimuth, Diligent::ITextureView* shadow, const float cascades[3][3][4],
            Diligent::ITextureView* color_rtv, Diligent::ITextureView* depth_dsv);

 private:
  struct Pass {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  bool Start(Diligent::IRenderDevice* device);
  bool Update(Diligent::IRenderDevice* device);  // the texture and the mesh, when the game gave another
  Pass* GetPass(Diligent::TEXTURE_FORMAT color, Diligent::TEXTURE_FORMAT depth, uint8_t depth_func, uint32_t samples);

  bool tried_ = false, ready_ = false;
  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShader> vs_, ps_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_, mesh_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> texture_;
  uint32_t vertices_ = 0;
  uint64_t version_ = 0;
  float axes_[4] = {}, fade_[2] = {};
  std::map<std::tuple<int, int, int, int>, Pass> passes_;
};

}  // namespace native_x_renderer
