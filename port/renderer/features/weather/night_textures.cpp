// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and NOTICE in this folder.
//
// See night_textures.h. 0.4.8.14's, changed to our own GPU layer (gfx/).

#include "night_textures.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"  // (with JPEG alone some of it has nothing to look at)
#endif
#include <stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include "common.h"
#include "shader_code.h"
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)

namespace bf::render::weather {

using namespace gfx;

namespace {

ITextureView* View(ITexture* texture) {
  return texture ? texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

const PictureFile* PictureNamed(const char* name) {
  for (const PictureFile& p : weather_pictures())
    if (!std::strcmp(p.name, name)) return &p;
  return nullptr;
}

RefCntAutoPtr<ITexture> Make2D(IRenderDevice* device, const char* name, TEXTURE_FORMAT format, uint32_t w, uint32_t h,
                               const TextureSubResData* sub, uint32_t levels) {
  TextureDesc d;
  d.Name = name;
  d.Type = RESOURCE_DIM_TEX_2D;
  d.Width = w, d.Height = h;
  d.Format = format;
  d.MipLevels = levels;
  d.Usage = USAGE_IMMUTABLE;
  d.BindFlags = BIND_SHADER_RESOURCE;
  TextureData data(sub, levels);
  RefCntAutoPtr<ITexture> out;
  device->CreateTexture(d, &data, &out);
  return out;
}

// Cell fractions are zero or in [1/255, 1], so every nonzero half is normal. Round ties to even.
uint16_t Half(float value) {
  if (value == 0.0f) return 0;
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  bits -= (127u - 15u) << 23;
  return uint16_t((bits + 0xfffu + ((bits >> 13) & 1u)) >> 13);
}

uint32_t Read32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

RefCntAutoPtr<ITexture> MakeStars(IRenderDevice* device) {
  constexpr uint32_t n = 256;
  const PictureFile* file = PictureNamed("stars");
  if (!file) return {};
  const uint8_t* bytes = file->file;
  if (file->bytes < 12 || std::memcmp(bytes, "WSS2", 4) != 0 || Read32(bytes + 4) != n) return {};
  const uint32_t count = Read32(bytes + 8);
  if (count > n * n || file->bytes != 12 + size_t(count) * 8) return {};
  std::vector<uint16_t> pixels(n * n * 4);
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* p = bytes + 12 + i * 8;
    uint16_t* texel = pixels.data() + (p[1] * n + p[0]) * 4;
    texel[0] = Half(p[2] / 255.0f);
    texel[1] = Half(p[3] / 255.0f);
    texel[2] = uint16_t(p[4] | (p[5] << 8));
    texel[3] = uint16_t(p[6] | (p[7] << 8));
  }
  TextureSubResData sub{pixels.data(), n * 8};
  return Make2D(device, "WeatherSphere stars", TEX_FORMAT_RGBA16_FLOAT, n, n, &sub, 1);
}

uint8_t Srgb(float value) {
  const float s = value <= 0.0031308f ? 12.92f * value : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
  return uint8_t(s * 255.0f + 0.5f);
}

RefCntAutoPtr<ITexture> MakeMap(IRenderDevice* device, const char* picture, const char* name) {
  const PictureFile* file = PictureNamed(picture);
  if (!file) return {};
  int w = 0, h = 0, n = 0;
  stbi_uc* px = stbi_load_from_memory(file->file, int(file->bytes), &w, &h, &n, 4);
  if (!px) return {};
  std::vector<std::vector<uint8_t>> mips;
  mips.emplace_back(px, px + size_t(w) * h * 4);
  stbi_image_free(px);
  float linear[256];
  for (int i = 0; i < 256; ++i) {
    const float s = i / 255.0f;
    linear[i] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
  }
  // The JPEG is opaque. RGB averaged in linear light, down to the last level of 1 x 1.
  uint32_t mw = uint32_t(w), mh = uint32_t(h);
  while (mw > 1 || mh > 1) {
    const std::vector<uint8_t>& a = mips.back();
    const uint32_t nw = std::max(1u, mw / 2), nh = std::max(1u, mh / 2);
    std::vector<uint8_t> b(size_t(nw) * nh * 4, 255);
    for (uint32_t y = 0; y < nh; ++y)
      for (uint32_t x = 0; x < nw; ++x) {
        const uint32_t x1 = std::min(2 * x + 1, mw - 1), y1 = std::min(2 * y + 1, mh - 1);
        for (int c = 0; c < 3; ++c) {
          auto at = [&](uint32_t xx, uint32_t yy) { return linear[a[(size_t(yy) * mw + xx) * 4 + c]]; };
          b[(size_t(y) * nw + x) * 4 + c] =
              Srgb((at(2 * x, 2 * y) + at(x1, 2 * y) + at(2 * x, y1) + at(x1, y1)) * 0.25f);
        }
      }
    mips.push_back(std::move(b));
    mw = nw, mh = nh;
  }
  std::vector<TextureSubResData> sub(mips.size());
  for (size_t i = 0; i < mips.size(); ++i) {
    sub[i].pData = mips[i].data();
    sub[i].Stride = uint64_t(std::max(1u, uint32_t(w) >> i)) * 4;
  }
  return Make2D(device, name, TEX_FORMAT_RGBA8_UNORM_SRGB, uint32_t(w), uint32_t(h), sub.data(), uint32_t(sub.size()));
}

}  // namespace

void NightTextures::LoadAhead(IRenderDevice* device) {
  if (device && !tried_ && !ahead_.valid()) ahead_ = std::async(std::launch::async, [this, device] { return Make(device); });
}

bool NightTextures::Load(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    ready_ = ahead_.valid() ? ahead_.get() : device && Make(device);
  }
  return ready_;
}

bool NightTextures::Make(IRenderDevice* device) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("diligent night textures"));  // (see NOTICE)
  stars_ = MakeStars(device);
  moon_ = MakeMap(device, "moon", "WeatherSphere Moon");
  SamplerDesc s;
  s.Name = "WeatherSphere stars' sampler";
  s.MinFilter = s.MagFilter = s.MipFilter = FILTER_TYPE_POINT;
  s.AddressU = s.AddressV = s.AddressW = TEXTURE_ADDRESS_CLAMP;
  device->CreateSampler(s, &point_);
  s.Name = "WeatherSphere night sky maps' sampler";
  s.MinFilter = s.MagFilter = s.MipFilter = FILTER_TYPE_LINEAR;
  s.AddressU = TEXTURE_ADDRESS_WRAP;
  device->CreateSampler(s, &linear_);
  auto bind = [&](RefCntAutoPtr<ITexture>& texture, ISampler* sampler, TEXTURE_FORMAT format) {
    if (!View(texture)) {
      const uint16_t zero[4] = {};
      TextureSubResData sub{zero, format == TEX_FORMAT_RGBA16_FLOAT ? 8u : 4u};
      texture = Make2D(device, "WeatherSphere neutral night sky", format, 1, 1, &sub, 1);
    }
    ITextureView* view = View(texture);
    if (!view || !sampler) return false;
    view->SetSampler(sampler);
    return true;
  };
  const bool stars = bind(stars_, point_, TEX_FORMAT_RGBA16_FLOAT);
  const bool moon = bind(moon_, linear_, TEX_FORMAT_RGBA8_UNORM_SRGB);
  if (stars && moon)
    say("night sky: stars {} wide, Moon {} wide (1: neutral)", stars_->GetDesc().Width, moon_->GetDesc().Width);
  else
    fail("night sky: could not make both views and their samplers");
  return stars && moon;
}

ITextureView* NightTextures::Stars() const { return View(stars_); }
ITextureView* NightTextures::Moon() const { return View(moon_); }

}  // namespace bf::render::weather
