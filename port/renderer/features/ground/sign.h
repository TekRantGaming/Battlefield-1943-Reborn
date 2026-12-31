// Paint on something that stands in the world (docs/r2d/main-menu.md): the words on the main menu's billboard. The game
// draws the boards with its own light, shadows and haze; this multiplies the colour that is there, so the grain, the gaps
// and the light stay in the paint. Ours.
#pragma once

#include <memory>

#include "../api/api.h"
#include "marks.h"

namespace bf::render::features::ground {

class Sign {
 public:
  void set(std::shared_ptr<const api::Sign> sign);  // null: none
  bool any() const { return sign_ != nullptr; }
  // Into the scene's colour, behind the scene's depth, which it does not write. False when nothing was drawn.
  bool draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const Scene& scene);
  static void rehearse(gfx::IRenderDevice& device, const Into& into);

 private:
  bool programs(gfx::IRenderDevice& device);
  bool make(gfx::IRenderDevice& device);
  bool pipeline_for(gfx::IRenderDevice& device, const Into& into);

  std::shared_ptr<const api::Sign> sign_;
  bool made_ = false;  // of sign_
  gfx::RefCntAutoPtr<gfx::ITexture> texture_;
  gfx::RefCntAutoPtr<gfx::IShader> vertex_, pixel_;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  Into into_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> pipeline_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> binding_;
};

}  // namespace bf::render::features::ground
