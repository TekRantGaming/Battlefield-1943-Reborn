// See texture_copy.h.
#include "texture_copy.h"

namespace bf::render::weather {

using namespace gfx;

namespace {

constexpr VkPipelineStageFlags kDrawStages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

}  // namespace

Picture Picture::of(const draw::HostTexture& texture) {
  const draw::TextureImageDesc& d = texture.desc;
  Picture p;
  if (!texture.image.handle || !texture.own_view || d.type != VK_IMAGE_TYPE_2D || d.layers != 1) return p;
  p.image = texture.image.handle, p.view = texture.own_view;
  p.format = d.view_format;
  p.width = d.extent.width, p.height = d.extent.height, p.levels = d.mips;
  return p;
}

bool picture_drawn(const draw::HostTexture& texture, VkImageView view, PictureOf others, Picture& out) {
  if (view != texture.own_view) return others && others(view, out);
  out = Picture::of(texture);
  return out.image != VK_NULL_HANDLE;
}

ITextureView* TextureCopy::source(IRenderDevice& device, const Picture& picture) {
  if (!picture.image || !picture.view) return nullptr;
  if (!picture_ || !of_.same(picture)) {
    picture_.Release();
    from_.Release();
    ImportedImage image;
    image.name = "a picture the draws sample";
    image.image = picture.image;
    image.format = picture.format;
    image.width = picture.width, image.height = picture.height, image.mips = picture.levels;
    image.array = true;
    image.sampled = picture.view;
    device.Import(image, &from_);
    if (!from_) return nullptr;
    TextureViewDesc plain;
    plain.ViewType = TEXTURE_VIEW_SHADER_RESOURCE;
    plain.TextureDim = RESOURCE_DIM_TEX_2D;
    from_->CreateView(plain, &picture_);
    if (!picture_) return nullptr;
    of_ = picture;
  }
  // The draw path leaves its textures so.
  from_->set_usage({VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kDrawStages, VK_ACCESS_SHADER_READ_BIT});
  return picture_;
}

ITexture* TextureCopy::target(IRenderDevice& device, uint32_t width, uint32_t height, TEXTURE_FORMAT format,
                              const char* name) {
  if (copy_) {
    const TextureDesc& d = copy_->GetDesc();
    if (d.Width == width && d.Height == height && d.Format == format) return copy_;
    copy_.Release();
    ready_ = false;
  }
  TextureDesc d;
  d.Name = name;
  d.Type = RESOURCE_DIM_TEX_2D_ARRAY;
  d.Width = width, d.Height = height;
  d.ArraySize = 1;
  d.Format = format;
  d.MipLevels = 0;  // all of them
  d.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
  d.MiscFlags = MISC_TEXTURE_FLAG_GENERATE_MIPS;
  device.CreateTexture(d, nullptr, &copy_);
  return copy_;
}

void TextureCopy::finish(IDeviceContext& context) {
  if (!copy_) return;
  context.use(copy_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kDrawStages, VK_ACCESS_SHADER_READ_BIT);
  ready_ = true;
}

VkImageView TextureCopy::view() const {
  return ready_ ? copy_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)->handle() : VK_NULL_HANDLE;
}

void TextureCopy::forget(VkImage image) {
  if (!image || image != of_.image) return;
  picture_.Release();
  from_.Release();
  of_ = {};
}

void TextureCopy::release() {
  forget(of_.image);
  copy_.Release();
  ready_ = false;
}

}  // namespace bf::render::weather
