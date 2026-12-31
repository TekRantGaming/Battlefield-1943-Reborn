// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and NOTICE.
//
// The puddles' textures (D433). 0.4.8.14's, changed to our own GPU layer (gfx/).
//
// The fog pass's puddles read two CC0 textures (WeatherSphere's data/puddles, see its NOTICE.md), put into the program
// by shaders.py and made here once, with their mips:
//   - the breakup noise (one channel, a 500 m tile), sampled by the puddles' mask on the world's x and z;
//   - the ripples' flipbook (8 x 4 frames: rg the rain rings' normal, ba the wind waves'), on the water.
// Each view carries its own sampler (linear, repeated), so the pass needs no immutable sampler for them.

#pragma once

#include <future>

#include "gfx/gfx.h"

namespace bf::render::weather {

class PuddleTextures {
 public:
  // Makes all of them on a thread of its own, for the first Load. (0.4.8.12 makes them in the first fog's frame: 0.1 s.)
  void LoadAhead(gfx::IRenderDevice* device);
  // Makes them (once; false if one of the first two could not be: the pass then has none and the views are null), or
  // waits for the thread's.
  bool Load(gfx::IRenderDevice* device);
  gfx::ITextureView* Noise() const;
  gfx::ITextureView* Ripples() const;
  // D436, D438: the walls' run-off (drip noise) and the snow's scatter (MakeSurfaceTexture), made with the two above,
  // with the same sampler (null: none).
  gfx::ITextureView* Drips() const;
  gfx::ITextureView* SnowScatter() const;
  // D451, D452: the lens pass's (MakeSurfaceTexture 2 to 5: 0 the drops, 1 the runs, 2 the frost's normal, 3 its
  // growth noise), made with the others, with the same sampler (null: none).
  gfx::ITextureView* Lens(int which) const;
  // D494: the lying snow's normals (MakeSurfaceTexture 6 and 7: 0 the settled and trodden snow's, 1 the wind-swept
  // drifts'), made with the others, with the same sampler (null: none).
  gfx::ITextureView* SnowNormal(int which) const;
  // The neutral 1 x 1 texel of a texture of kFogTextureSpec (by its shader name; null: not one of them), to bind
  // when the texture is missing or not as the spec says (the shader then leaves its effect out).
  gfx::ITextureView* Neutral(const char* name) const;

 private:
  bool Make(gfx::IRenderDevice* device);

  bool tried_ = false, made_ = false;
  gfx::RefCntAutoPtr<gfx::ITexture> noise_, ripples_, drips_, scatter_, lens_[4], snow_[2];
  gfx::RefCntAutoPtr<gfx::ISampler> sampler_;
  gfx::RefCntAutoPtr<gfx::ITexture> neutral_[8];
  std::future<bool> ahead_;  // the last member: it waits for its thread before the others go
};

// The fog pass's textures as WeatherSphere's shaders/texture_spec.txt gives them: the shader's name, its binding, its format, and its neutral texel (rgba 0-255; a negative r: none, made at run time).
struct FogTextureSpec {
  const char* name;
  int binding;
  gfx::TEXTURE_FORMAT format;
  int neutral[4];
};
inline constexpr FogTextureSpec kFogTextureSpec[] = {
    {"puddleNoiseTex", 30, gfx::TEX_FORMAT_R8_UNORM, {0, 0, 0, 255}},
    {"puddleRippleTex", 31, gfx::TEX_FORMAT_RGBA8_UNORM, {128, 128, 128, 128}},
    {"dripTex", 32, gfx::TEX_FORMAT_RGBA8_UNORM, {0, 128, 128, 0}},
    {"snowScatterTex", 33, gfx::TEX_FORMAT_RGBA8_UNORM, {128, 128, 128, 80}},
    {"snowNormalTex", 37, gfx::TEX_FORMAT_RGBA8_UNORM, {128, 128, 128, 128}},
    {"snowSweptTex", 38, gfx::TEX_FORMAT_RGBA8_UNORM, {128, 128, 128, 128}},
    {"snowShelterTex", 39, gfx::TEX_FORMAT_RGBA32_FLOAT, {-1, 0, 0, 0}},
    {"snowTrailTex", 40, gfx::TEX_FORMAT_R8_UNORM, {-1, 0, 0, 0}},
};

// D434: the weather particles' sprites (data/particles/weather_sprites.png, CC0: five 256 x 256 layers, rain drops,
// the splash flipbook, wet spots, puddle droplets, snow flakes; see its NOTICE.md), a 2D array with its mips.
gfx::RefCntAutoPtr<gfx::ITexture> MakeWeatherSprites(gfx::IRenderDevice* device);
// D436, D437: the fog pass's surface textures (data/particles, CC0): 0 the walls' run-off (drip_noise: r a streak's
// mask, gb its facing, a its length and timing), 1 the snow's scatter (one channel: the cover's edge breakup).
// D451, D452: the lens pass's (data/lens, CC0): 2 the drops (rg normal, b coverage, a phase), 3 the runs (r trail,
// g sideways normal, b head), 4 the frost's normal (rg), 5 the frost's growth noise (one channel).
// D494 (data/particles, CC0): 6 the snow's normals (rg settled, ba trodden), 7 its wind-swept drifts' (rg, ba).
gfx::RefCntAutoPtr<gfx::ITexture> MakeSurfaceTexture(gfx::IRenderDevice* device, int which);

}  // namespace bf::render::weather
