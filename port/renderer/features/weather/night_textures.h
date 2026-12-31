// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and NOTICE in this folder.
//
// The night sky's textures (D662): the stars and the moon's face, from public domain data (WeatherSphere's data/sky, see
// its NOTICE.md), put into the program by shaders.py. 0.4.8.14's, changed to our own GPU layer (gfx/).
// The stars have a point sampler, the moon a linear one, each on its view.
#pragma once

#include <future>

#include "gfx/gfx.h"

namespace bf::render::weather {

class NightTextures {
 public:
  // Makes both on a thread of its own, for the first Load. (0.4.8.14 makes them in the first sky's frame.)
  void LoadAhead(gfx::IRenderDevice* device);
  // Makes both once, with a texel of nothing for one that is missing, or waits for the thread's. True if both are ready.
  bool Load(gfx::IRenderDevice* device);
  gfx::ITextureView* Stars() const;
  gfx::ITextureView* Moon() const;

 private:
  bool Make(gfx::IRenderDevice* device);

  bool tried_ = false, ready_ = false;
  gfx::RefCntAutoPtr<gfx::ITexture> stars_, moon_;
  gfx::RefCntAutoPtr<gfx::ISampler> point_, linear_;
  std::future<bool> ahead_;  // the last member: it waits for its thread before the others go
};

}  // namespace bf::render::weather
