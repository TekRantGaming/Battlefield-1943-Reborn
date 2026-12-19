// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// NativeXRenderer - the night sky's textures (data/sky, see its NOTICE.md), embedded at build time.
// The stars have a point sampler, the Moon a linear one, each on its view.

#pragma once

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Sampler.h"
#include "Texture.h"

namespace native_x_renderer {

class NightTextures {
 public:
  // Makes both once, with a zero texel for each missing texture. True if both views are ready.
  bool Load(Diligent::IRenderDevice* device);
  Diligent::ITextureView* Stars() const;
  Diligent::ITextureView* Moon() const;

 private:
  bool tried_ = false, ready_ = false;
  Diligent::RefCntAutoPtr<Diligent::ITexture> stars_, moon_;
  Diligent::RefCntAutoPtr<Diligent::ISampler> point_, linear_;
};

}  // namespace native_x_renderer
