// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// NativeXRenderer - see puddle_textures.h.

#include "puddle_textures.h"

#include <rex/logging.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <vector>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>  // (the engine's: DiligentCore's ThirdParty/stb)
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include "weathersphere_puddle_data.h"  // the PNGs, embedded from data/puddles at build time
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)

namespace native_x_renderer {

using namespace Diligent;

namespace {

// A PNG decoded to `channels` 8-bit channels and made a texture with `levels` mips, each the box filter of the one
// before (the flipbook's frames, 128 texels at level 0, stay apart: a texel's four never cross a frame's edge).
RefCntAutoPtr<ITexture> Make(IRenderDevice* device, const unsigned char* png, size_t size, int channels, uint32_t levels,
                             const char* name, uint32_t layers = 1) {
  int w = 0, h = 0, n = 0;
  stbi_uc* px = stbi_load_from_memory(png, int(size), &w, &h, &n, channels);
  RefCntAutoPtr<ITexture> out;
  if (!px) {
    REXLOG_ERROR("[native_x_renderer] puddles: {} could not be decoded ({})", name, stbi_failure_reason());
    return out;
  }
  layers = std::max(layers, 1u);
  const uint32_t lh = uint32_t(h) / layers;  // (D434: an array's layers stacked top to bottom)
  // Each layer's mips (box-filtered), layer by layer.
  std::vector<std::vector<uint8_t>> mips;
  uint32_t count = 0;
  for (uint32_t l = 0; l < layers; ++l) {
    const size_t first = mips.size();
    const stbi_uc* from = px + size_t(l) * lh * uint32_t(w) * channels;
    mips.emplace_back(from, from + size_t(w) * lh * channels);
    uint32_t mw = uint32_t(w), mh = lh;
    while (mips.size() - first < levels && mw > 1 && mh > 1) {
      const std::vector<uint8_t>& a = mips.back();
      const uint32_t nw = mw / 2, nh = mh / 2;
      std::vector<uint8_t> b(size_t(nw) * nh * channels);
      for (uint32_t y = 0; y < nh; ++y)
        for (uint32_t x = 0; x < nw; ++x)
          for (int c = 0; c < channels; ++c) {
            auto at = [&](uint32_t xx, uint32_t yy) { return uint32_t(a[(size_t(yy) * mw + xx) * channels + c]); };
            b[(size_t(y) * nw + x) * channels + c] =
                uint8_t((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1) + 2) / 4);
          }
      mips.push_back(std::move(b));
      mw = nw, mh = nh;
    }
    count = uint32_t(mips.size() - first);
  }
  stbi_image_free(px);
  TextureDesc d;
  d.Name = name;
  d.Type = layers > 1 ? RESOURCE_DIM_TEX_2D_ARRAY : RESOURCE_DIM_TEX_2D;
  d.Width = uint32_t(w);
  d.Height = lh;
  d.ArraySize = layers;
  d.Format = channels == 1 ? TEX_FORMAT_R8_UNORM : TEX_FORMAT_RGBA8_UNORM;
  d.MipLevels = count;
  d.Usage = USAGE_IMMUTABLE;
  d.BindFlags = BIND_SHADER_RESOURCE;
  std::vector<TextureSubResData> sub(mips.size());
  for (size_t i = 0; i < mips.size(); ++i) {
    sub[i].pData = mips[i].data();
    sub[i].Stride = uint64_t(uint32_t(w) >> (i % count)) * channels;
  }
  TextureData data(sub.data(), uint32_t(sub.size()));
  device->CreateTexture(d, &data, &out);
  if (!out) REXLOG_ERROR("[native_x_renderer] puddles: {} could not be made", name);
  return out;
}

}  // namespace

bool PuddleTextures::Load(IRenderDevice* device) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("diligent textures"));  // (see NOTICE)
  if (tried_) return noise_ && ripples_;
  tried_ = true;
  if (!device) return false;
  for (size_t i = 0; i < std::size(kFogTextureSpec) && i < std::size(neutral_); ++i) {  // (the spec's neutral texels)
    const FogTextureSpec& f = kFogTextureSpec[i];
    if (f.neutral[0] < 0) continue;
    const bool one = f.format == TEX_FORMAT_R8_UNORM;
    const uint8_t texel[4] = {uint8_t(f.neutral[0]), uint8_t(f.neutral[1]), uint8_t(f.neutral[2]), uint8_t(f.neutral[3])};
    TextureDesc d;
    d.Name = f.name;
    d.Type = RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 1;
    d.Format = f.format;
    d.Usage = USAGE_IMMUTABLE;
    d.BindFlags = BIND_SHADER_RESOURCE;
    TextureSubResData sub{texel, one ? 1u : 4u};
    TextureData data(&sub, 1);
    device->CreateTexture(d, &data, &neutral_[i]);
  }
  namespace pd = ::weathersphere::puddle_data;
  noise_ = Make(device, pd::kNoise, sizeof(pd::kNoise), 1, 16, "WeatherSphere puddles' noise");
  ripples_ = Make(device, pd::kRipples, sizeof(pd::kRipples), 4, 5, "WeatherSphere puddles' ripples");  // (to 8 a frame)
  SamplerDesc s;
  s.Name = "WeatherSphere puddles' sampler";
  s.MinFilter = s.MagFilter = s.MipFilter = FILTER_TYPE_LINEAR;
  s.AddressU = s.AddressV = s.AddressW = TEXTURE_ADDRESS_WRAP;
  device->CreateSampler(s, &sampler_);
  if (!noise_ || !ripples_ || !sampler_) {
    noise_.Release(), ripples_.Release();
    return false;
  }
  noise_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)->SetSampler(sampler_);
  ripples_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)->SetSampler(sampler_);
  drips_ = MakeSurfaceTexture(device, 0);  // D436, D438 (none: those effects leave themselves out)
  scatter_ = MakeSurfaceTexture(device, 1);
  if (drips_) drips_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)->SetSampler(sampler_);
  if (scatter_) scatter_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)->SetSampler(sampler_);
  for (int i = 0; i < 2; ++i) {  // D494
    snow_[i] = MakeSurfaceTexture(device, 6 + i);
    if (snow_[i]) snow_[i]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)->SetSampler(sampler_);
  }
  for (int i = 0; i < 4; ++i) {  // D451, D452
    lens_[i] = MakeSurfaceTexture(device, 2 + i);
    if (lens_[i]) lens_[i]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)->SetSampler(sampler_);
  }
  REXLOG_INFO("[native_x_renderer] puddles: their textures made (D433: the noise {}x{}, the ripples {}x{})",
              noise_->GetDesc().Width, noise_->GetDesc().Height, ripples_->GetDesc().Width, ripples_->GetDesc().Height);
  return true;
}

RefCntAutoPtr<ITexture> MakeWeatherSprites(IRenderDevice* device) {
  namespace pd = ::weathersphere::puddle_data;
  if (!device) return {};
  return Make(device, pd::kSprites, sizeof(pd::kSprites), 4, 9, "WeatherSphere the weather particles' sprites", 5);
}

RefCntAutoPtr<ITexture> MakeSurfaceTexture(IRenderDevice* device, int which) {
  namespace pd = ::weathersphere::puddle_data;
  if (!device) return {};
  if (which == 0) return Make(device, pd::kDrips, sizeof(pd::kDrips), 4, 10, "WeatherSphere the walls' run-off (drip noise)");
  if (which == 2) return Make(device, pd::kLensDrops, sizeof(pd::kLensDrops), 4, 11, "WeatherSphere the lens's drops");
  if (which == 3) return Make(device, pd::kLensDrips, sizeof(pd::kLensDrips), 4, 8, "WeatherSphere the lens's runs");
  if (which == 4) return Make(device, pd::kFrostNormal, sizeof(pd::kFrostNormal), 4, 10, "WeatherSphere the lens's frost (normal)");
  if (which == 5) return Make(device, pd::kFrostScatter, sizeof(pd::kFrostScatter), 1, 11, "WeatherSphere the lens's frost (growth)");
  if (which == 6) return Make(device, pd::kSnowNormal, sizeof(pd::kSnowNormal), 4, 10, "WeatherSphere the snow's normals (D494)");
  if (which == 7) return Make(device, pd::kSnowSwept, sizeof(pd::kSnowSwept), 4, 10, "WeatherSphere the snow's wind-swept normals (D494)");
  return Make(device, pd::kSnowScatter, sizeof(pd::kSnowScatter), 4, 10, "WeatherSphere the snow's scatter and facing");
}

ITextureView* PuddleTextures::Neutral(const char* name) const {
  for (size_t i = 0; name && i < std::size(kFogTextureSpec) && i < std::size(neutral_); ++i)
    if (std::strcmp(kFogTextureSpec[i].name, name) == 0)
      return neutral_[i] ? neutral_[i]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
  return nullptr;
}

ITextureView* PuddleTextures::Noise() const {
  return noise_ ? noise_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

ITextureView* PuddleTextures::Drips() const {
  return drips_ ? drips_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

ITextureView* PuddleTextures::Lens(int which) const {
  return which >= 0 && which < 4 && lens_[which] ? lens_[which]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

ITextureView* PuddleTextures::SnowScatter() const {
  return scatter_ ? scatter_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

ITextureView* PuddleTextures::SnowNormal(int which) const {
  return which >= 0 && which < 2 && snow_[which] ? snow_[which]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

ITextureView* PuddleTextures::Ripples() const {
  return ripples_ ? ripples_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

}  // namespace native_x_renderer
