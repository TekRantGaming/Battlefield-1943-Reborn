// See sea_sky.h. The rule is NativeXRenderer 0.4.8.12's (SeaSkyView), the colours are of WeatherSphere's sky (NOTICE).
#include "sea_sky.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "../../game/frame.h"
#include "../common.h"

namespace bf::render::weather {

using namespace gfx;

namespace {

constexpr uint32_t kSide = 4, kFaces = 6;
constexpr float kStep = 0.004f;  // colours nearer than this to the cube's leave it as it is

}  // namespace

void SeaSky::present(bool on, const Sky& sky) {
  on_ = on;
  float zenith[3], horizon[3];
  if (!on || !sky.SeaSkyColours(zenith, horizon)) return;
  bool other = !cube_;
  for (int i = 0; i < 3; ++i) other |= std::abs(zenith[i] - zenith_[i]) > kStep || std::abs(horizon[i] - horizon_[i]) > kStep;
  if (!other) return;
  std::memcpy(zenith_, zenith, sizeof(zenith_));
  std::memcpy(horizon_, horizon, sizeof(horizon_));
  due_ = true;
}

void SeaSky::make(IRenderDevice& device, IDeviceContext& context) {
  due_ = false;
  std::vector<float> texels(kFaces * kSide * kSide * 4);
  TextureSubResData faces[kFaces];
  for (uint32_t f = 0; f < kFaces; ++f) {
    float* const face = &texels[f * kSide * kSide * 4];
    faces[f] = TextureSubResData(face, kSide * 4 * sizeof(float));
    for (uint32_t y = 0; y < kSide; ++y) {
      // Up and down whole; the sides from the zenith's way at their top to under the horizon at their foot.
      const float up = f == 2 ? 1.0f : f == 3 ? -1.0f : 0.75f - (float(y) + 0.5f) / float(kSide);
      const float high = std::sqrt(std::clamp(up, 0.0f, 1.0f)), below = up < 0.0f ? 1.0f + 0.4f * up : 1.0f;
      for (uint32_t x = 0; x < kSide; ++x) {
        float* const texel = face + (y * kSide + x) * 4;
        for (int c = 0; c < 3; ++c) texel[c] = (horizon_[c] + (zenith_[c] - horizon_[c]) * high) * below;
        texel[3] = 1.0f;
      }
    }
  }
  TextureDesc d;
  d.Name = "the sea's own sky";
  d.Type = RESOURCE_DIM_TEX_CUBE;
  d.Width = d.Height = kSide;
  d.ArraySize = kFaces;
  d.MipLevels = 1;
  d.Format = TEX_FORMAT_RGBA32_FLOAT;
  d.Usage = USAGE_IMMUTABLE;
  d.BindFlags = BIND_SHADER_RESOURCE;
  const TextureData data(faces, kFaces);
  const bool first = !cube_;
  RefCntAutoPtr<ITexture> made;
  device.CreateTexture(d, &data, &made);
  if (!made) return;  // the sea keeps the one it has
  context.contents();
  context.use(made, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  cube_ = made;
  if (first) {
    say("the sea reflects the weather's sky (zenith {:.2f} {:.2f} {:.2f}, horizon {:.2f} {:.2f} {:.2f})", zenith_[0],
        zenith_[1], zenith_[2], horizon_[0], horizon_[1], horizon_[2]);
  }
}

void SeaSky::release() {
  cube_.Release();
  on_ = due_ = false;
}

void SeaSky::before(const draw::DrawHookInfo& draw, draw::DrawEdit& edit) {
  draw::StageObjects* const objects = edit.objects[1];
  const draw::ShaderInfo* const stage = draw.stages[1];
  if (!objects || !stage || !draw.call || !features::is_sea_shader(draw.call->pixel_hash)) return;
  const VkImageView view = cube_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)->handle();
  const size_t count = std::min(stage->textures.size(), objects->views.size());
  for (size_t i = 0; i < count; ++i) {
    if (stage->textures[i].dimension == draw::TextureDimension::kCube && objects->views[i]) objects->views[i] = view, ++given_;
  }
}

}  // namespace bf::render::weather
