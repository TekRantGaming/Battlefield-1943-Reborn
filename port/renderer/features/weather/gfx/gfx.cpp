// The device half of the GPU layer (gfx.h): what makes the objects, what a shader binds, and what is destroyed when.
#include "gfx.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bf::render::gfx {
namespace {

constexpr VkImageUsageFlags kCopies = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

uint32_t texel_bytes(TEXTURE_FORMAT format) {
  switch (format) {
    case TEX_FORMAT_R8_UNORM: return 1;
    case TEX_FORMAT_RG8_UNORM:
    case TEX_FORMAT_R16_SNORM:
    case TEX_FORMAT_R16_UNORM:
    case TEX_FORMAT_R16_FLOAT:
    case TEX_FORMAT_D16_UNORM: return 2;
    case TEX_FORMAT_RGBA16_FLOAT:
    case TEX_FORMAT_RGBA16_UNORM:
    case TEX_FORMAT_RG32_FLOAT: return 8;
    case TEX_FORMAT_RGBA32_FLOAT: return 16;
    default: return 4;
  }
}

VkImageAspectFlags aspects_of(TEXTURE_FORMAT format) {
  switch (format) {
    case TEX_FORMAT_D32_FLOAT:
    case TEX_FORMAT_D16_UNORM: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case TEX_FORMAT_D24_UNORM_S8_UINT:
    case TEX_FORMAT_D32_FLOAT_S8X24_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
  }
}

uint32_t chain_length(uint32_t width, uint32_t height) {
  uint32_t levels = 1;
  for (uint32_t size = std::max(width, height); size > 1; size >>= 1) ++levels;
  return levels;
}

VkCompareOp compare_op(COMPARISON_FUNCTION function) { return VkCompareOp(uint32_t(function)); }  // the same order
static_assert(uint32_t(COMPARISON_FUNC_GREATER_EQUAL) == uint32_t(VK_COMPARE_OP_GREATER_OR_EQUAL) &&
              uint32_t(COMPARISON_FUNC_NOT_EQUAL) == uint32_t(VK_COMPARE_OP_NOT_EQUAL) &&
              uint32_t(COMPARISON_FUNC_ALWAYS) == uint32_t(VK_COMPARE_OP_ALWAYS));

VkBlendFactor blend_factor(BLEND_FACTOR factor) {
  switch (factor) {
    case BLEND_FACTOR_ZERO: return VK_BLEND_FACTOR_ZERO;
    case BLEND_FACTOR_ONE: return VK_BLEND_FACTOR_ONE;
    case BLEND_FACTOR_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR;
    case BLEND_FACTOR_INV_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case BLEND_FACTOR_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case BLEND_FACTOR_INV_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case BLEND_FACTOR_DEST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case BLEND_FACTOR_INV_DEST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case BLEND_FACTOR_DEST_COLOR: return VK_BLEND_FACTOR_DST_COLOR;
    case BLEND_FACTOR_INV_DEST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
  }
  return VK_BLEND_FACTOR_ONE;
}

VkBlendOp blend_op(BLEND_OPERATION operation) {
  switch (operation) {
    case BLEND_OPERATION_ADD: return VK_BLEND_OP_ADD;
    case BLEND_OPERATION_SUBTRACT: return VK_BLEND_OP_SUBTRACT;
    case BLEND_OPERATION_REV_SUBTRACT: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case BLEND_OPERATION_MIN: return VK_BLEND_OP_MIN;
    case BLEND_OPERATION_MAX: return VK_BLEND_OP_MAX;
  }
  return VK_BLEND_OP_ADD;
}

VkSamplerAddressMode address_mode(TEXTURE_ADDRESS_MODE mode) {
  switch (mode) {
    case TEXTURE_ADDRESS_WRAP: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case TEXTURE_ADDRESS_MIRROR: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case TEXTURE_ADDRESS_CLAMP: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case TEXTURE_ADDRESS_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
  }
  return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}

VkShaderStageFlags stage_flags(SHADER_TYPE type) {
  return (type & SHADER_TYPE_VERTEX ? VK_SHADER_STAGE_VERTEX_BIT : 0) |
         (type & SHADER_TYPE_PIXEL ? VK_SHADER_STAGE_FRAGMENT_BIT : 0) |
         (type & SHADER_TYPE_COMPUTE ? VK_SHADER_STAGE_COMPUTE_BIT : 0);
}

VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) { return (value + alignment - 1) / alignment * alignment; }

bool is_volume(const TextureDesc& desc) { return desc.Type == RESOURCE_DIM_TEX_3D; }
uint32_t layers_of(const TextureDesc& desc) {
  if (is_volume(desc)) return 1;
  return desc.Type == RESOURCE_DIM_TEX_CUBE ? std::max(desc.ArraySize, 6u) : std::max(desc.ArraySize, 1u);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Textures.

ITexture::ITexture(IRenderDevice& device, const TextureDesc& desc)
    : IDeviceObject(Kind::kTexture), device_(device), desc_(desc), name_(desc.Name ? desc.Name : "") {
  desc_.Name = name_.c_str();
  aspects_ = aspects_of(desc.Format);
}

ITexture::~ITexture() {
  for (ITextureView* view : views_) delete view;
  if (memory_.handle) {
    device_.held_bytes_ -= memory_.memory.size;
    --device_.held_textures_;
    device_.let_go([allocator = device_.allocator_, image = memory_]() mutable { allocator->destroy(image); });
  }
  for (Copy& copy : copies_)
    if (copy.buffer.handle)
      device_.let_go([allocator = device_.allocator_, buffer = copy.buffer]() mutable { allocator->destroy(buffer); });
}

ITextureView::ITextureView(IRenderDevice& device, ITexture* texture, const TextureViewDesc& desc, bool own)
    : IDeviceObject(Kind::kTextureView), device_(device), texture_(texture), desc_(desc), id_(device.next_id()) {
  if (own) {
    owner_ = texture;
  } else {
    hold_ = static_cast<IObject*>(texture);
  }
  const TextureDesc& of = texture->desc_;
  if (desc_.TextureDim == RESOURCE_DIM_UNDEFINED) desc_.TextureDim = of.Type;
  if (desc_.Format == TEX_FORMAT_UNKNOWN) desc_.Format = of.Format;
  const bool reads = desc_.ViewType == TEXTURE_VIEW_SHADER_RESOURCE;
  if (!desc_.NumMipLevels) desc_.NumMipLevels = reads ? of.MipLevels - desc_.MostDetailedMip : 1;
  const uint32_t slices = is_volume(of) ? std::max(of.Depth >> desc_.MostDetailedMip, 1u) : layers_of(of);
  if (!desc_.NumArraySlices) desc_.NumArraySlices = slices - desc_.FirstArraySlice;
}

ITextureView::~ITextureView() {
  device_.forget_view(id_);
  if (handle_ && !foreign_)
    device_.let_go([device = device_.device_, view = handle_] { device->fn.vkDestroyImageView(device->handle, view, nullptr); });
}

void ITexture::CreateView(const TextureViewDesc& desc, ITextureView** out) {
  if (!out) return;
  *out = nullptr;
  if (!image_) return;
  auto* view = new ITextureView(device_, this, desc, false);
  view->AddRef();
  const TextureViewDesc& d = view->desc_;
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = image_;
  info.format = VkFormat(d.Format);
  const bool reads = d.ViewType == TEXTURE_VIEW_SHADER_RESOURCE;
  if (reads) info.components = d.Swizzle;
  if (is_volume(desc_)) {
    info.viewType = VK_IMAGE_VIEW_TYPE_3D;
  } else if (d.TextureDim == RESOURCE_DIM_TEX_CUBE && reads) {
    info.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
  } else if (d.TextureDim == RESOURCE_DIM_TEX_2D) {
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  } else {
    info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  }
  info.subresourceRange.aspectMask =
      aspects_ == VK_IMAGE_ASPECT_COLOR_BIT || d.ViewType == TEXTURE_VIEW_DEPTH_STENCIL ? aspects_
                                                                                         : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT);
  info.subresourceRange.baseMipLevel = d.MostDetailedMip;
  info.subresourceRange.levelCount = d.NumMipLevels;
  info.subresourceRange.baseArrayLayer = is_volume(desc_) ? 0 : d.FirstArraySlice;
  info.subresourceRange.layerCount = is_volume(desc_) ? 1 : info.viewType == VK_IMAGE_VIEW_TYPE_2D ? 1 : d.NumArraySlices;
  // The view asks for no more of the image than its kind needs: a format may not allow every use of the image.
  VkImageViewUsageCreateInfo usage{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
  usage.usage = reads                                            ? VK_IMAGE_USAGE_SAMPLED_BIT
                : d.ViewType == TEXTURE_VIEW_RENDER_TARGET       ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                : d.ViewType == TEXTURE_VIEW_DEPTH_STENCIL       ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                                                 : VK_IMAGE_USAGE_STORAGE_BIT;
  info.pNext = &usage;
  backend::Device& device = *device_.device_;
  const VkResult result = device.note(device.fn.vkCreateImageView(device.handle, &info, nullptr, &view->handle_), "vkCreateImageView");
  if (result != VK_SUCCESS) {
    backend::log(2, "weather: no view of %s (%s)", name_.c_str(), backend::result_name(result));
    view->Release();
    return;
  }
  *out = view;
}

void IRenderDevice::CreateTexture(const TextureDesc& desc, const TextureData* data, ITexture** out) {
  if (!out) return;
  *out = nullptr;
  TextureDesc d = desc;
  if (!d.MipLevels) d.MipLevels = chain_length(d.Width, d.Height);
  if (!d.Width || !d.Height || d.Format == TEX_FORMAT_UNKNOWN) {
    backend::log(2, "weather: a texture of no size or format (%s)", desc.Name ? desc.Name : "");
    return;
  }
  auto* texture = new ITexture(*this, d);
  texture->AddRef();
  const uint32_t bytes = texel_bytes(d.Format);
  if (d.Usage == USAGE_STAGING) {
    // Read by the CPU: made as copies come (IDeviceContext::CopyTexture).
    texture->stride_ = Uint64(d.Width) * bytes;
    texture->slice_stride_ = texture->stride_ * d.Height;
    *out = texture;
    return;
  }
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  if (d.Type == RESOURCE_DIM_TEX_CUBE) info.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
  info.imageType = is_volume(d) ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
  info.format = VkFormat(d.Format);
  info.extent = {d.Width, d.Height, is_volume(d) ? std::max(d.Depth, 1u) : 1u};
  info.mipLevels = d.MipLevels;
  info.arrayLayers = layers_of(d);
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = kCopies;
  if (d.BindFlags & BIND_SHADER_RESOURCE) info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
  if (d.BindFlags & BIND_RENDER_TARGET) info.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  if (d.BindFlags & BIND_DEPTH_STENCIL) info.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
  if (d.BindFlags & BIND_UNORDERED_ACCESS) info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, texture->memory_)) {
    backend::log(2, "weather: no memory for the texture %s (%ux%u)", texture->name_.c_str(), d.Width, d.Height);
    texture->Release();
    return;
  }
  texture->image_ = texture->memory_.handle;
  held_bytes_ += texture->memory_.memory.size;
  ++held_textures_;
  device_->name(VK_OBJECT_TYPE_IMAGE, uint64_t(texture->image_), texture->name_.c_str());
  const std::pair<uint32_t, TEXTURE_VIEW_TYPE> kinds[] = {{BIND_SHADER_RESOURCE, TEXTURE_VIEW_SHADER_RESOURCE},
                                                          {BIND_RENDER_TARGET, TEXTURE_VIEW_RENDER_TARGET},
                                                          {BIND_DEPTH_STENCIL, TEXTURE_VIEW_DEPTH_STENCIL},
                                                          {BIND_UNORDERED_ACCESS, TEXTURE_VIEW_UNORDERED_ACCESS}};
  for (const auto& [flag, type] : kinds) {
    if (!(d.BindFlags & flag)) continue;
    TextureViewDesc view;
    view.ViewType = type;
    ITextureView* made = nullptr;
    texture->CreateView(view, &made);
    if (!made) {
      texture->Release();
      return;
    }
    // The texture's own view: it lives with the texture and shares its count.
    made->owner_ = texture;
    made->hold_.Release();
    texture->views_[type] = made;
  }
  if (data && data->pSubResources && data->NumSubresources) {
    Upload upload;
    upload.texture = texture;
    const uint32_t layers = layers_of(d);
    VkDeviceSize total = 0;
    for (uint32_t layer = 0; layer < layers; ++layer)
      for (uint32_t mip = 0; mip < d.MipLevels; ++mip) {
        if (layer * d.MipLevels + mip >= data->NumSubresources) break;
        const uint32_t w = std::max(d.Width >> mip, 1u), h = std::max(d.Height >> mip, 1u);
        const uint32_t z = is_volume(d) ? std::max(d.Depth >> mip, 1u) : 1u;
        VkBufferImageCopy region{};
        region.bufferOffset = total;
        region.imageSubresource = {texture->aspects_, mip, layer, 1};
        region.imageExtent = {w, h, z};
        upload.regions.push_back(region);
        total = align_up(total + VkDeviceSize(w) * h * z * bytes, 16);
      }
    if (!allocator_->make_buffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, upload.staging)) {
      backend::log(2, "weather: no memory for the contents of %s", texture->name_.c_str());
      upload.texture.Release();
      texture->Release();
      return;
    }
    for (const VkBufferImageCopy& region : upload.regions) {
      const TextureSubResData& from =
          data->pSubResources[region.imageSubresource.baseArrayLayer * d.MipLevels + region.imageSubresource.mipLevel];
      const size_t row = size_t(region.imageExtent.width) * bytes;
      const Uint64 depth_stride = from.DepthStride ? from.DepthStride : from.Stride * region.imageExtent.height;
      uint8_t* to = upload.staging.data() + region.bufferOffset;
      for (uint32_t z = 0; z < region.imageExtent.depth; ++z)
        for (uint32_t y = 0; y < region.imageExtent.height; ++y, to += row)
          std::memcpy(to, static_cast<const uint8_t*>(from.pData) + depth_stride * z + from.Stride * y, row);
    }
    allocator_->flush(upload.staging.memory);
    std::lock_guard lock(uploads_lock_);
    uploads_.push_back(std::move(upload));
    uploads_waiting_.store(true, std::memory_order_release);
  }
  *out = texture;
}

void IRenderDevice::Import(const ImportedImage& image, ITexture** out) {
  if (!out) return;
  *out = nullptr;
  if (!image.image && (!image.sampled || image.bind != BIND_SHADER_RESOURCE)) return;
  TextureDesc d;
  d.Name = image.name;
  d.Type = image.cube ? RESOURCE_DIM_TEX_CUBE : image.array ? RESOURCE_DIM_TEX_2D_ARRAY : RESOURCE_DIM_TEX_2D;
  d.Width = image.width, d.Height = image.height;
  d.ArraySize = image.layers;
  d.Format = TEXTURE_FORMAT(image.format);
  d.MipLevels = image.mips;
  d.SampleCount = image.samples;
  d.BindFlags = image.bind;
  auto* texture = new ITexture(*this, d);
  texture->AddRef();
  texture->image_ = image.image;
  const std::pair<uint32_t, TEXTURE_VIEW_TYPE> kinds[] = {{BIND_SHADER_RESOURCE, TEXTURE_VIEW_SHADER_RESOURCE},
                                                          {BIND_RENDER_TARGET, TEXTURE_VIEW_RENDER_TARGET},
                                                          {BIND_DEPTH_STENCIL, TEXTURE_VIEW_DEPTH_STENCIL}};
  for (const auto& [flag, type] : kinds) {
    if (!(image.bind & flag)) continue;
    const VkImageView given = type == TEXTURE_VIEW_SHADER_RESOURCE ? image.sampled : image.attachment;
    TextureViewDesc view;
    view.ViewType = type;
    ITextureView* made = nullptr;
    if (given) {
      made = new ITextureView(*this, texture, view, true);
      made->handle_ = given;
      made->foreign_ = true;
    } else {
      texture->CreateView(view, &made);
      if (!made) {
        texture->Release();
        return;
      }
      made->owner_ = texture;
      made->hold_.Release();
    }
    texture->views_[type] = made;
  }
  *out = texture;
}

ITextureView* IRenderDevice::nothing(VkImageViewType type) {
  const int which = type == VK_IMAGE_VIEW_TYPE_2D_ARRAY ? 1 : type == VK_IMAGE_VIEW_TYPE_3D ? 2 : type == VK_IMAGE_VIEW_TYPE_CUBE ? 3 : 0;
  std::lock_guard lock(nothing_lock_);
  if (!nothing_[which]) {
    static const float zero[4] = {};
    TextureDesc d;
    d.Name = "weather: nothing";
    d.Type = which == 1 ? RESOURCE_DIM_TEX_2D_ARRAY : which == 2 ? RESOURCE_DIM_TEX_3D : which == 3 ? RESOURCE_DIM_TEX_CUBE : RESOURCE_DIM_TEX_2D;
    d.Width = d.Height = 1;
    d.ArraySize = which == 3 ? 6 : 1;
    d.Format = TEX_FORMAT_RGBA8_UNORM;
    d.Usage = USAGE_IMMUTABLE;
    d.BindFlags = BIND_SHADER_RESOURCE;
    const TextureSubResData texel{zero, 4, 4};
    const TextureSubResData texels[6] = {texel, texel, texel, texel, texel, texel};
    TextureData data(texels, which == 3 ? 6u : 1u);
    CreateTexture(d, &data, &nothing_[which]);
  }
  return nothing_[which] ? nothing_[which]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

// ---------------------------------------------------------------------------------------------------------------
// Buffers.

IBufferView::IBufferView(IBuffer* buffer) : IDeviceObject(Kind::kBufferView), buffer_(buffer) {
  owner_ = buffer;
}

IBuffer::IBuffer(IRenderDevice& device, const BufferDesc& desc)
    : IDeviceObject(Kind::kBuffer), device_(device), desc_(desc), name_(desc.Name ? desc.Name : "") {
  desc_.Name = name_.c_str();
  if (desc.BindFlags & BIND_SHADER_RESOURCE) read_view_ = new IBufferView(this);
  if (desc.BindFlags & BIND_UNORDERED_ACCESS) write_view_ = new IBufferView(this);
}

IBuffer::~IBuffer() {
  delete read_view_;
  delete write_view_;
  for (Block& block : blocks_)
    device_.let_go([allocator = device_.allocator_, buffer = block.buffer]() mutable { allocator->destroy(buffer); });
}

bool IBuffer::grow() {
  const VkPhysicalDeviceLimits& limits = device_.device_->properties.limits;
  if (!step_) {
    const VkDeviceSize alignment = std::max({VkDeviceSize(16), limits.minUniformBufferOffsetAlignment,
                                             limits.minStorageBufferOffsetAlignment, limits.nonCoherentAtomSize});
    step_ = align_up(std::max<VkDeviceSize>(desc_.Size, 4), alignment);
  }
  const bool many = desc_.Usage == USAGE_DYNAMIC || desc_.Usage == USAGE_STAGING;
  const uint32_t count = many ? (blocks_.empty() ? 4u : std::min<uint32_t>(uint32_t(pieces_.size()), 64u)) : 1u;
  VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  if (desc_.BindFlags & BIND_UNIFORM_BUFFER) usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
  if (desc_.BindFlags & (BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS)) usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  const backend::MemoryUse use = desc_.Usage == USAGE_DYNAMIC   ? backend::MemoryUse::kUpload
                                 : desc_.Usage != USAGE_STAGING ? backend::MemoryUse::kDevice
                                 : desc_.CPUAccessFlags & CPU_ACCESS_READ ? backend::MemoryUse::kReadback
                                                                          : backend::MemoryUse::kUpload;
  Block block;
  if (!device_.allocator_->make_buffer(step_ * count, usage, use, block.buffer)) {
    backend::log(2, "weather: no memory for the buffer %s", name_.c_str());
    return false;
  }
  block.id = device_.next_id();
  device_.device_->name(VK_OBJECT_TYPE_BUFFER, uint64_t(block.buffer.handle), name_.c_str());
  const uint32_t index = uint32_t(blocks_.size());
  blocks_.push_back(block);
  for (uint32_t i = 0; i < count; ++i) pieces_.push_back({index, step_ * i, 0});
  device_.stats.pieces += count;
  return true;
}

IBuffer::Piece& IBuffer::take(uint64_t open_epoch) {
  // The next piece the GPU is done with, round from the one now in use.
  const int32_t count = int32_t(pieces_.size());
  for (int32_t i = 1; i <= count; ++i) {
    const int32_t at = (current_ + i) % count;
    Piece& piece = pieces_[size_t(at)];
    if (at != current_ && (!piece.epoch || device_.passed(piece.epoch))) {
      current_ = at;
      piece.epoch = open_epoch;
      return piece;
    }
  }
  if (grow()) {
    current_ = count;
  }
  Piece& piece = pieces_[size_t(std::max(current_, 0))];
  piece.epoch = open_epoch;
  return piece;
}

void IRenderDevice::CreateBuffer(const BufferDesc& desc, const BufferData* data, IBuffer** out) {
  if (!out) return;
  *out = nullptr;
  auto* buffer = new IBuffer(*this, desc);
  buffer->AddRef();
  if (!buffer->grow()) {
    buffer->Release();
    return;
  }
  buffer->current_ = 0;
  if (data && data->pData && data->DataSize && desc.Usage != USAGE_STAGING) {
    const VkDeviceSize size = std::min<VkDeviceSize>(data->DataSize, desc.Size);
    if (uint8_t* to = buffer->data(buffer->now())) {
      std::memcpy(to, data->pData, size);
      allocator_->flush(buffer->blocks_[0].buffer.memory);
    } else {
      Upload upload;
      upload.buffer = buffer;
      upload.size = size;
      if (!allocator_->make_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, upload.staging)) {
        upload.buffer.Release();
        buffer->Release();
        return;
      }
      std::memcpy(upload.staging.data(), data->pData, size);
      allocator_->flush(upload.staging.memory);
      std::lock_guard lock(uploads_lock_);
      uploads_.push_back(std::move(upload));
      uploads_waiting_.store(true, std::memory_order_release);
    }
  }
  *out = buffer;
}

// ---------------------------------------------------------------------------------------------------------------
// Samplers.

VkSampler IRenderDevice::sampler(const SamplerDesc& desc, uint64_t* id) {
  SamplerKey key{};
  const bool anisotropic = desc.MinFilter == FILTER_TYPE_ANISOTROPIC && device_->features.sampler_anisotropy;
  key.words = {desc.MinFilter, desc.MagFilter, desc.MipFilter, desc.AddressU, desc.AddressV, desc.AddressW, 0, 0, 0,
               anisotropic ? desc.MaxAnisotropy : 0};
  std::memcpy(&key.words[6], &desc.MipLODBias, 4);
  std::memcpy(&key.words[7], &desc.MinLOD, 4);
  std::memcpy(&key.words[8], &desc.MaxLOD, 4);
  std::lock_guard lock(samplers_lock_);
  const auto found = samplers_.find(key);
  if (found != samplers_.end()) {
    if (id) *id = found->second.second;
    return found->second.first;
  }
  VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  info.magFilter = desc.MagFilter == FILTER_TYPE_POINT ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
  info.minFilter = desc.MinFilter == FILTER_TYPE_POINT ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
  info.mipmapMode = desc.MipFilter == FILTER_TYPE_POINT ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
  info.addressModeU = address_mode(desc.AddressU);
  info.addressModeV = address_mode(desc.AddressV);
  info.addressModeW = address_mode(desc.AddressW);
  info.mipLodBias = desc.MipLODBias;
  info.anisotropyEnable = anisotropic;
  info.maxAnisotropy = anisotropic ? std::clamp(float(desc.MaxAnisotropy), 1.0f, device_->properties.limits.maxSamplerAnisotropy) : 1.0f;
  info.minLod = desc.MinLOD;
  info.maxLod = std::min(desc.MaxLOD, 1000.0f);
  info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
  VkSampler made = VK_NULL_HANDLE;
  const VkResult result = device_->note(device_->fn.vkCreateSampler(device_->handle, &info, nullptr, &made), "vkCreateSampler");
  if (result != VK_SUCCESS) return device_->fallback_sampler("weather");
  const uint64_t given = next_id();
  samplers_[key] = {made, given};
  if (id) *id = given;
  return made;
}

void IRenderDevice::CreateSampler(const SamplerDesc& desc, ISampler** out) {
  if (!out) return;
  uint64_t id = 0;
  const VkSampler handle = sampler(desc, &id);
  *out = new ISampler(handle, id);
  (*out)->AddRef();
}

// ---------------------------------------------------------------------------------------------------------------
// What a shader binds, read from its SPIR-V: the names (OpName), the numbers (OpDecorate), the types.

bool IShader::reflect(std::string* error) {
  const std::vector<uint32_t>& w = words_;
  if (w.size() < 5 || w[0] != 0x07230203u) {
    *error = "not SPIR-V";
    return false;
  }
  const uint32_t bound = w[3];
  struct Id {
    std::string name;
    uint32_t op = 0;            // the type's or the constant's instruction
    uint32_t a = 0, b = 0;      // its operands of use here
    uint32_t dim = 0, arrayed = 0, sampled = 0;
    uint32_t binding_word = 0, set_word = 0, spec_id = 0;
    bool has_spec = false, buffer_block = false, not_writable = false, used = false, member_not_writable = false;
  };
  std::vector<Id> ids(bound);
  struct Variable {
    uint32_t id, type, storage;
  };
  std::vector<Variable> variables;
  bool in_function = false;
  for (size_t at = 5; at < w.size();) {
    const uint32_t op = w[at] & 0xFFFFu, count = w[at] >> 16;
    if (!count || at + count > w.size()) {
      *error = "SPIR-V cut short";
      return false;
    }
    const uint32_t* o = &w[at];
    auto id = [&](uint32_t n) -> Id& {
      static Id none;
      return n < bound ? ids[n] : none;
    };
    switch (op) {
      case 5:  // OpName
        id(o[1]).name = reinterpret_cast<const char*>(o + 2);
        break;
      case 71:  // OpDecorate
        if (o[2] == 33 && count > 3) id(o[1]).binding_word = uint32_t(at + 3);
        if (o[2] == 34 && count > 3) id(o[1]).set_word = uint32_t(at + 3);
        if (o[2] == 1 && count > 3) id(o[1]).spec_id = o[3], id(o[1]).has_spec = true;
        if (o[2] == 3) id(o[1]).buffer_block = true;
        if (o[2] == 24) id(o[1]).not_writable = true;
        break;
      case 72:  // OpMemberDecorate
        if (o[3] == 24) id(o[1]).member_not_writable = true;
        break;
      case 25:  // OpTypeImage: result, sampled type, dim, depth, arrayed, multisampled, sampled, format
        id(o[1]).op = op, id(o[1]).dim = o[3], id(o[1]).arrayed = o[5], id(o[1]).sampled = o[7];
        break;
      case 27:  // OpTypeSampledImage
        id(o[1]).op = op, id(o[1]).a = o[2];
        break;
      case 28:  // OpTypeArray: result, element, length
        id(o[1]).op = op, id(o[1]).a = o[2], id(o[1]).b = o[3];
        break;
      case 30:  // OpTypeStruct
        id(o[1]).op = op;
        break;
      case 32:  // OpTypePointer: result, storage class, type
        id(o[1]).op = op, id(o[1]).a = o[3];
        break;
      case 43:  // OpConstant: type, result, value
        id(o[2]).op = op, id(o[2]).a = o[3];
        break;
      case 54:  // OpFunction
        in_function = true;
        break;
      case 59:  // OpVariable: type, result, storage class
        if (!in_function) variables.push_back({o[2], o[1], o[3]});
        break;
      default:
        break;
    }
    // A variable a function's code never names is not used. (A number that only looks like its id counts as a use:
    // then a thing bound to it is asked for that is not read, no more.)
    if (in_function)
      for (uint32_t i = 1; i < count; ++i)
        if (o[i] < bound) ids[o[i]].used = true;
    at += count;
  }
  for (const Variable& v : variables) {
    if (v.id >= bound || v.type >= bound) continue;
    const Id& variable = ids[v.id];
    if (!variable.binding_word || !variable.used) continue;
    uint32_t type = ids[v.type].a;
    ShaderBinding binding;
    if (type < bound && ids[type].op == 28) {
      binding.count = ids[type].b < bound ? ids[ids[type].b].a : 1;
      type = ids[type].a;
    }
    if (type >= bound) continue;
    const Id& t = ids[type];
    binding.name = variable.name;
    binding.binding_word = variable.binding_word;
    binding.set_word = variable.set_word;
    const Id* image = nullptr;
    if (t.op == 27) {
      binding.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      image = &ids[t.a];
    } else if (t.op == 25) {
      binding.type = t.sampled == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      binding.writes = t.sampled == 2 && !variable.not_writable;
      image = &t;
    } else if (t.op == 30) {
      // A block goes by the block's name, not its variable's.
      binding.name = t.name;
      const bool storage = v.storage == 12 || t.buffer_block;
      binding.type = storage ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
      binding.writes = storage && !variable.not_writable && !t.member_not_writable;
    } else {
      continue;
    }
    if (image) {
      binding.view = image->dim == 2   ? VK_IMAGE_VIEW_TYPE_3D
                     : image->dim == 3 ? VK_IMAGE_VIEW_TYPE_CUBE
                     : image->arrayed  ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                       : VK_IMAGE_VIEW_TYPE_2D;
    }
    bindings_.push_back(std::move(binding));
  }
  for (const Id& i : ids)
    if (i.has_spec) specializations_.push_back({i.name, i.spec_id});
  return true;
}

void IRenderDevice::CreateShader(const ShaderCreateInfo& info, IShader** out) {
  if (!out) return;
  *out = nullptr;
  if (!info.ByteCode || info.ByteCodeSize < 20) return;
  auto* shader = new IShader();
  shader->AddRef();
  shader->desc_ = info.Desc;
  shader->name_ = info.Desc.Name ? info.Desc.Name : "";
  shader->desc_.Name = shader->name_.c_str();
  shader->words_.resize(info.ByteCodeSize / 4);
  std::memcpy(shader->words_.data(), info.ByteCode, shader->words_.size() * 4);
  if (on_program) on_program(shader->words_);
  std::string error;
  if (!shader->reflect(&error)) {
    backend::log(2, "weather: the shader %s: %s", shader->name_.c_str(), error.c_str());
    shader->Release();
    return;
  }
  *out = shader;
}

// ---------------------------------------------------------------------------------------------------------------
// Programs.

void IShaderResourceVariable::SetArray(IDeviceObject* const* objects, Uint32 first, Uint32 count) {
  if (!slots_ || !objects) return;
  for (Uint32 i = 0; i < count && first + i < count_; ++i) (*slots_)[first_ + first + i] = objects[i];
}
void IShaderResourceVariable::GetResourceDesc(ShaderResourceDesc& desc) const {
  desc.Name = name_;
  desc.ArraySize = count_;
}

IShaderResourceBinding::IShaderResourceBinding(IPipelineState* pipeline)
    : IDeviceObject(Kind::kOther), pipeline_(pipeline), slots_(pipeline->static_slots_), variables_(pipeline->static_variables_) {
  for (IShaderResourceVariable& v : variables_) v.slots_ = &slots_;
}
IShaderResourceBinding::~IShaderResourceBinding() = default;

namespace {
// The bindings are in the order of their names.
template <typename Bindings>
int find_binding(const Bindings& bindings, SHADER_TYPE type, const char* name) {
  size_t low = 0, high = bindings.size();
  while (low < high) {
    const size_t middle = (low + high) / 2;
    const int order = bindings[middle].name.compare(name);
    if (!order) return bindings[middle].stages & stage_flags(type) ? int(middle) : -1;
    if (order < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return -1;
}
}  // namespace

IShaderResourceVariable* IShaderResourceBinding::GetVariableByName(SHADER_TYPE type, const char* name) {
  const int at = name ? find_binding(pipeline_->bindings_, type, name) : -1;
  return at < 0 ? nullptr : &variables_[size_t(at)];
}
Uint32 IShaderResourceBinding::GetVariableCount(SHADER_TYPE) const { return Uint32(variables_.size()); }
IShaderResourceVariable* IShaderResourceBinding::GetVariableByIndex(SHADER_TYPE, Uint32 index) {
  return index < variables_.size() ? &variables_[index] : nullptr;
}
void IShaderResourceBinding::CopyFrom(const IShaderResourceBinding* from) {
  // Both programs' bindings are in the order of their names.
  const auto& theirs = from->pipeline_->bindings_;
  const auto& ours = pipeline_->bindings_;
  for (size_t i = 0, j = 0; i < theirs.size() && j < ours.size();) {
    const int order = theirs[i].name.compare(ours[j].name);
    if (order < 0) {
      ++i;
    } else if (order > 0) {
      ++j;
    } else {
      for (uint32_t e = 0; e < std::min(theirs[i].count, ours[j].count); ++e)
        if (from->slots_[theirs[i].first_slot + e]) slots_[ours[j].first_slot + e] = from->slots_[theirs[i].first_slot + e];
      ++i, ++j;
    }
  }
}

void IPipelineState::CreateShaderResourceBinding(IShaderResourceBinding** out, bool) {
  if (!out) return;
  *out = new IShaderResourceBinding(this);
  (*out)->AddRef();
}
IShaderResourceVariable* IPipelineState::GetStaticVariableByName(SHADER_TYPE type, const char* name) {
  const int at = name ? find_binding(bindings_, type, name) : -1;
  return at < 0 ? nullptr : &static_variables_[size_t(at)];
}

IPipelineState::~IPipelineState() {
  const VkPipelineLayout own = things_ ? VK_NULL_HANDLE : layout_;
  device_.let_go([device = device_.device_, pipeline = handle_, layout = own, set_layout = set_layout_, pools = pools_] {
    if (pipeline) device->fn.vkDestroyPipeline(device->handle, pipeline, nullptr);
    for (VkDescriptorPool pool : pools) device->fn.vkDestroyDescriptorPool(device->handle, pool, nullptr);
    if (layout) device->fn.vkDestroyPipelineLayout(device->handle, layout, nullptr);
    if (set_layout) device->fn.vkDestroyDescriptorSetLayout(device->handle, set_layout, nullptr);
  });
}

bool IPipelineState::grow() {
  constexpr uint32_t kSets = 8;
  std::map<VkDescriptorType, uint32_t> counts;
  for (const Binding& b : bindings_) counts[b.type] += b.count * kSets;
  std::vector<VkDescriptorPoolSize> sizes;
  for (const auto& [type, count] : counts) sizes.push_back({type, count});
  VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  info.maxSets = kSets;
  info.poolSizeCount = uint32_t(sizes.size());
  info.pPoolSizes = sizes.data();
  backend::Device& device = *device_.device_;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  if (device.note(device.fn.vkCreateDescriptorPool(device.handle, &info, nullptr, &pool), "vkCreateDescriptorPool") != VK_SUCCESS)
    return false;
  VkDescriptorSetLayout layouts[kSets];
  std::fill(std::begin(layouts), std::end(layouts), set_layout_);
  VkDescriptorSet made[kSets] = {};
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = pool;
  allocate.descriptorSetCount = kSets;
  allocate.pSetLayouts = layouts;
  if (device.note(device.fn.vkAllocateDescriptorSets(device.handle, &allocate, made), "vkAllocateDescriptorSets") != VK_SUCCESS) {
    device.fn.vkDestroyDescriptorPool(device.handle, pool, nullptr);  // else each draw that asks again leaves one behind
    return false;
  }
  pools_.push_back(pool);
  for (VkDescriptorSet set : made) sets_.push_back({{}, set, 0});
  return true;
}

VkDescriptorSet IPipelineState::known_set(const std::vector<uint64_t>& key, uint64_t open_epoch) {
  for (size_t n = 0; n < sets_.size(); ++n) {
    const size_t i = (last_set_ + n) % sets_.size();  // mostly the last one again, or the one after it
    if (!sets_[i].epoch || sets_[i].key != key) continue;
    last_set_ = i;
    sets_[i].epoch = open_epoch;
    return sets_[i].handle;
  }
  return VK_NULL_HANDLE;
}

VkDescriptorSet IPipelineState::new_set(const std::vector<uint64_t>& key, const VkWriteDescriptorSet* writes, uint32_t count,
                                        uint64_t open_epoch) {
  // The one longest unused, once the GPU is done with it; else a new one.
  size_t oldest = 0;
  for (size_t i = 1; i < sets_.size(); ++i)
    if (sets_[i].epoch < sets_[oldest].epoch) oldest = i;
  if (sets_.empty() || (sets_[oldest].epoch && !device_.passed(sets_[oldest].epoch))) {
    oldest = sets_.size();
    if (!grow() || oldest >= sets_.size()) return VK_NULL_HANDLE;
  }
  Set& set = sets_[oldest];
  set.key = key;
  set.epoch = open_epoch;
  last_set_ = oldest;
  std::vector<VkWriteDescriptorSet> mine(writes, writes + count);
  for (VkWriteDescriptorSet& write : mine) write.dstSet = set.handle;
  backend::Device& device = *device_.device_;
  device.fn.vkUpdateDescriptorSets(device.handle, count, mine.data(), 0, nullptr);
  ++device_.stats.sets_written;
  return set.handle;
}

bool IRenderDevice::finish_pipeline(IPipelineState& pipeline, IShader* const* shaders, uint32_t count,
                                    const PipelineStateDesc& desc, IPipelineState* things,
                                    std::vector<std::vector<uint32_t>>& words) {
  // One binding for each name of the stages together, in the order of the names; the SPIR-V then takes those numbers.
  struct Merged {
    const ShaderBinding* binding;
    VkShaderStageFlags stages;
  };
  std::map<std::string, Merged> merged;
  for (uint32_t s = 0; s < count; ++s)
    for (const ShaderBinding& b : shaders[s]->bindings_) {
      const VkShaderStageFlags stage = stage_flags(shaders[s]->desc_.ShaderType);
      const auto [at, fresh] = merged.try_emplace(b.name, Merged{&b, stage});
      if (fresh) continue;
      if (at->second.binding->type != b.type || at->second.binding->count != b.count) {
        backend::log(2, "weather: %s of %s is two things in its stages", b.name.c_str(), pipeline.name_.c_str());
        return false;
      }
      at->second.stages |= stage;
    }
  std::vector<VkDescriptorSetLayoutBinding> layout;
  std::vector<std::vector<VkSampler>> samplers;
  samplers.reserve(merged.size());
  std::map<std::string, uint32_t> numbers;
  for (const auto& [name, m] : merged) {
    IPipelineState::Binding b;
    b.name = name;
    b.type = m.binding->type;
    b.count = std::max(m.binding->count, 1u);
    b.stages = m.stages;
    b.view = m.binding->view;
    b.first_slot = pipeline.slot_count_;
    for (uint32_t s = 0; s < count; ++s)
      for (const ShaderBinding& each : shaders[s]->bindings_)
        if (each.name == name) b.writes |= each.writes;
    VkDescriptorSetLayoutBinding l{};
    l.binding = uint32_t(layout.size());
    l.descriptorType = b.type;
    l.descriptorCount = b.count;
    l.stageFlags = b.stages;
    if (b.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
      b.own_sampler = true;
      for (Uint32 i = 0; i < desc.ResourceLayout.NumImmutableSamplers; ++i) {
        const ImmutableSamplerDesc& given = desc.ResourceLayout.ImmutableSamplers[i];
        if (!given.SamplerOrTextureName || name != given.SamplerOrTextureName || !(stage_flags(given.ShaderStages) & b.stages))
          continue;
        const VkSampler one = sampler(given.Desc, nullptr);
        if (!one) return false;  // (refused, and the fallback too: drivers end the program at a null one here)
        samplers.emplace_back(b.count, one);
        l.pImmutableSamplers = samplers.back().data();
        b.own_sampler = false;
        break;
      }
    }
    numbers[name] = l.binding;
    layout.push_back(l);
    pipeline.slot_count_ += b.count;
    pipeline.bindings_.push_back(std::move(b));
  }
  words.clear();
  for (uint32_t s = 0; s < count; ++s) {
    words.push_back(shaders[s]->words_);
    for (const ShaderBinding& b : shaders[s]->bindings_) {
      words.back()[b.binding_word] = numbers[b.name];
      if (b.set_word) words.back()[b.set_word] = 0;
    }
  }
  if (things) {  // (the same names give the same numbers)
    pipeline.things_ = things;
    pipeline.layout_ = things->layout_;
    const auto same = [](const IPipelineState::Binding& a, const IPipelineState::Binding& b) {
      return a.name == b.name && a.type == b.type && a.count == b.count && a.stages == b.stages;
    };
    if (std::equal(pipeline.bindings_.begin(), pipeline.bindings_.end(), things->bindings_.begin(), things->bindings_.end(), same))
      return true;
    backend::log(2, "weather: %s has other things than %s", pipeline.name_.c_str(), things->name_.c_str());
    return false;
  }
  pipeline.static_slots_.resize(pipeline.slot_count_);
  pipeline.static_variables_.resize(pipeline.bindings_.size());
  for (size_t i = 0; i < pipeline.bindings_.size(); ++i) {
    IShaderResourceVariable& v = pipeline.static_variables_[i];
    v.slots_ = &pipeline.static_slots_;
    v.first_ = pipeline.bindings_[i].first_slot;
    v.count_ = pipeline.bindings_[i].count;
    v.name_ = pipeline.bindings_[i].name.c_str();
  }
  VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  set.bindingCount = uint32_t(layout.size());
  set.pBindings = layout.data();
  if (device_->note(device_->fn.vkCreateDescriptorSetLayout(device_->handle, &set, nullptr, &pipeline.set_layout_),
                    "vkCreateDescriptorSetLayout") != VK_SUCCESS)
    return false;
  VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  info.setLayoutCount = 1;
  info.pSetLayouts = &pipeline.set_layout_;
  return device_->note(device_->fn.vkCreatePipelineLayout(device_->handle, &info, nullptr, &pipeline.layout_),
                       "vkCreatePipelineLayout") == VK_SUCCESS;
}

namespace {

// One stage of a program: its module, and the values of its specialization constants.
struct Stage {
  VkShaderModule module = VK_NULL_HANDLE;
  std::vector<VkSpecializationMapEntry> entries;
  std::vector<uint32_t> values;
  VkSpecializationInfo special{};
  VkPipelineShaderStageCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};

  bool make(backend::Device& device, VkShaderStageFlagBits stage, const std::vector<uint32_t>& words,
            const std::vector<ShaderSpecialization>& known, const SpecializationConstant* given, uint32_t count) {
    VkShaderModuleCreateInfo m{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    m.codeSize = words.size() * 4;
    m.pCode = words.data();
    if (device.note(device.fn.vkCreateShaderModule(device.handle, &m, nullptr, &module), "vkCreateShaderModule") != VK_SUCCESS)
      return false;
    for (uint32_t i = 0; i < count; ++i)
      for (const ShaderSpecialization& k : known)
        if (given[i].Name && k.name == given[i].Name) {
          entries.push_back({k.id, uint32_t(values.size() * 4), 4});
          values.push_back(given[i].Value);
        }
    special = {uint32_t(entries.size()), entries.data(), values.size() * 4, values.data()};
    info.stage = stage;
    info.module = module;
    info.pName = "main";
    info.pSpecializationInfo = entries.empty() ? nullptr : &special;
    return true;
  }
  void destroy(backend::Device& device) {
    if (module) device.fn.vkDestroyShaderModule(device.handle, module, nullptr);
    module = VK_NULL_HANDLE;
  }
};

}  // namespace

void IRenderDevice::make(const GraphicsPipelineStateCreateInfo& info, IPipelineState** out) {
  auto* pipeline = new IPipelineState(*this);
  pipeline->AddRef();
  pipeline->name_ = info.PSODesc.Name ? info.PSODesc.Name : "";
  pipeline->desc_.Name = pipeline->name_.c_str();
  IShader* const shaders[] = {info.pVS, info.pPS};
  std::vector<std::vector<uint32_t>> words;
  Stage stages[2];
  bool ok = finish_pipeline(*pipeline, shaders, 2, info.PSODesc, info.ThingsOf, words) &&
            stages[0].make(*device_, VK_SHADER_STAGE_VERTEX_BIT, words[0], info.pVS->specializations_,
                           info.pSpecializationConstants, info.NumSpecializationConstants) &&
            stages[1].make(*device_, VK_SHADER_STAGE_FRAGMENT_BIT, words[1], info.pPS->specializations_,
                           info.pSpecializationConstants, info.NumSpecializationConstants);
  const GraphicsPipelineDesc& g = info.GraphicsPipeline;
  const VkRenderPass pass =
      ok ? render_pass(g.RTVFormats, g.NumRenderTargets, g.DSVFormat, 0, g.SmplDesc.Count) : VK_NULL_HANDLE;
  ok = ok && pass;
  if (ok) {
    const VkPipelineShaderStageCreateInfo both[] = {stages[0].info, stages[1].info};
    const VkPipelineVertexInputStateCreateInfo vertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = g.PrimitiveTopology == PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
                        : g.PrimitiveTopology == PRIMITIVE_TOPOLOGY_POINT_LIST   ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                                                                                 : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.depthClampEnable = !g.RasterizerDesc.DepthClipEnable && device_->features.depth_clamp;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = g.RasterizerDesc.CullMode == CULL_MODE_FRONT  ? VK_CULL_MODE_FRONT_BIT
                      : g.RasterizerDesc.CullMode == CULL_MODE_BACK ? VK_CULL_MODE_BACK_BIT
                                                                    : VK_CULL_MODE_NONE;
    raster.frontFace = g.RasterizerDesc.FrontCounterClockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VkSampleCountFlagBits(g.SmplDesc.Count);
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = g.DepthStencilDesc.DepthEnable && g.DSVFormat != TEX_FORMAT_UNKNOWN;
    depth.depthWriteEnable = depth.depthTestEnable && g.DepthStencilDesc.DepthWriteEnable;
    depth.depthCompareOp = compare_op(g.DepthStencilDesc.DepthFunc);
    VkPipelineColorBlendAttachmentState blends[kMaxRenderTargets] = {};
    for (uint32_t i = 0; i < g.NumRenderTargets; ++i) {
      const RenderTargetBlendDesc& b = g.BlendDesc.RenderTargets[g.BlendDesc.IndependentBlendEnable ? i : 0];
      blends[i].blendEnable = b.BlendEnable;
      blends[i].srcColorBlendFactor = blend_factor(b.SrcBlend);
      blends[i].dstColorBlendFactor = blend_factor(b.DestBlend);
      blends[i].colorBlendOp = blend_op(b.BlendOp);
      blends[i].srcAlphaBlendFactor = blend_factor(b.SrcBlendAlpha);
      blends[i].dstAlphaBlendFactor = blend_factor(b.DestBlendAlpha);
      blends[i].alphaBlendOp = blend_op(b.BlendOpAlpha);
      blends[i].colorWriteMask = b.RenderTargetWriteMask;
    }
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = g.NumRenderTargets;
    blend.pAttachments = blends;
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo make{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    make.stageCount = 2;
    make.pStages = both;
    make.pVertexInputState = &vertices;
    make.pInputAssemblyState = &assembly;
    make.pViewportState = &viewport;
    make.pRasterizationState = &raster;
    make.pMultisampleState = &samples;
    make.pDepthStencilState = &depth;
    make.pColorBlendState = &blend;
    make.pDynamicState = &dynamic;
    make.layout = pipeline->layout_;
    make.renderPass = pass;
    const VkResult result = device_->note(
        device_->fn.vkCreateGraphicsPipelines(device_->handle, VK_NULL_HANDLE, 1, &make, nullptr, &pipeline->handle_),
        "vkCreateGraphicsPipelines");
    ok = result == VK_SUCCESS;
    if (ok) device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(pipeline->handle_), pipeline->name_.c_str());
    if (!ok) backend::log(2, "weather: the program %s: %s", pipeline->name_.c_str(), backend::result_name(result));
  }
  for (Stage& stage : stages) stage.destroy(*device_);
  if (!ok) {
    pipeline->Release();
    return;
  }
  *out = pipeline;
}

void IRenderDevice::make(const ComputePipelineStateCreateInfo& info, IPipelineState** out) {
  auto* pipeline = new IPipelineState(*this);
  pipeline->AddRef();
  pipeline->compute_ = true;
  pipeline->name_ = info.PSODesc.Name ? info.PSODesc.Name : "";
  pipeline->desc_.Name = pipeline->name_.c_str();
  pipeline->desc_.PipelineType = PIPELINE_TYPE_COMPUTE;
  IShader* const shaders[] = {info.pCS};
  std::vector<std::vector<uint32_t>> words;
  Stage stage;
  bool ok = finish_pipeline(*pipeline, shaders, 1, info.PSODesc, nullptr, words) &&
            stage.make(*device_, VK_SHADER_STAGE_COMPUTE_BIT, words[0], info.pCS->specializations_,
                       info.pSpecializationConstants, info.NumSpecializationConstants);
  if (ok) {
    VkComputePipelineCreateInfo make{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    if (info.FromAnyGroup) make.flags = VK_PIPELINE_CREATE_DISPATCH_BASE;
    make.stage = stage.info;
    make.layout = pipeline->layout_;
    const VkResult result = device_->note(
        device_->fn.vkCreateComputePipelines(device_->handle, VK_NULL_HANDLE, 1, &make, nullptr, &pipeline->handle_),
        "vkCreateComputePipelines");
    ok = result == VK_SUCCESS;
    if (ok) device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(pipeline->handle_), pipeline->name_.c_str());
    if (!ok) backend::log(2, "weather: the program %s: %s", pipeline->name_.c_str(), backend::result_name(result));
  }
  stage.destroy(*device_);
  if (!ok) {
    pipeline->Release();
    return;
  }
  *out = pipeline;
}

// ---------------------------------------------------------------------------------------------------------------
// Render passes and framebuffers.

VkRenderPass IRenderDevice::render_pass(const TEXTURE_FORMAT* colors, uint32_t count, TEXTURE_FORMAT depth, uint32_t loads,
                                        uint32_t samples) {
  PassKey key{};
  for (uint32_t i = 0; i < count; ++i) key.words[i] = colors[i];
  key.words[kMaxRenderTargets] = depth;
  key.words[kMaxRenderTargets + 1] = count;
  key.words[kMaxRenderTargets + 2] = loads;
  key.words[kMaxRenderTargets + 3] = samples;
  std::lock_guard lock(passes_lock_);
  const auto found = passes_.find(key);
  if (found != passes_.end()) return found->second;
  VkAttachmentDescription attachments[kMaxRenderTargets + 1] = {};
  VkAttachmentReference references[kMaxRenderTargets] = {}, depth_reference{};
  const auto load = [&](uint32_t bit) {
    const uint32_t how = (loads >> (bit * 2)) & 3u;
    return how == 1 ? VK_ATTACHMENT_LOAD_OP_CLEAR : how == 2 ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
  };
  uint32_t total = 0;
  for (uint32_t i = 0; i < count; ++i) {
    VkAttachmentDescription& a = attachments[total];
    a.format = VkFormat(colors[i]);
    a.samples = VkSampleCountFlagBits(samples);
    a.loadOp = load(i);
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    references[i] = {total++, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  }
  if (depth != TEX_FORMAT_UNKNOWN) {
    VkAttachmentDescription& a = attachments[total];
    a.format = VkFormat(depth);
    a.samples = VkSampleCountFlagBits(samples);
    a.loadOp = a.stencilLoadOp = load(kMaxRenderTargets);
    a.storeOp = a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_reference = {total++, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
  }
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = count;
  subpass.pColorAttachments = references;
  subpass.pDepthStencilAttachment = depth != TEX_FORMAT_UNKNOWN ? &depth_reference : nullptr;
  VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  info.attachmentCount = total;
  info.pAttachments = attachments;
  info.subpassCount = 1;
  info.pSubpasses = &subpass;
  VkRenderPass made = VK_NULL_HANDLE;
  if (device_->note(device_->fn.vkCreateRenderPass(device_->handle, &info, nullptr, &made), "vkCreateRenderPass") != VK_SUCCESS)
    return VK_NULL_HANDLE;
  passes_[key] = made;
  return made;
}

VkFramebuffer IRenderDevice::framebuffer(ITextureView* const* colors, uint32_t count, ITextureView* depth, uint32_t width,
                                         uint32_t height) {
  FramebufferKey key{};
  TEXTURE_FORMAT formats[kMaxRenderTargets] = {};
  VkImageView views[kMaxRenderTargets + 1] = {};
  uint32_t total = 0;
  for (uint32_t i = 0; i < count; ++i) {
    key.views[i] = colors[i]->id();
    formats[i] = colors[i]->GetDesc().Format;
    views[total++] = colors[i]->handle();
  }
  if (depth) {
    key.views[kMaxRenderTargets] = depth->id();
    views[total++] = depth->handle();
  }
  const uint32_t samples = count ? colors[0]->GetTexture()->GetDesc().SampleCount
                           : depth ? depth->GetTexture()->GetDesc().SampleCount : 1;
  const VkRenderPass pass = render_pass(formats, count, depth ? depth->GetDesc().Format : TEX_FORMAT_UNKNOWN, 0, samples);
  std::lock_guard lock(passes_lock_);
  const auto found = framebuffers_.find(key);
  if (found != framebuffers_.end()) return found->second;
  VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  info.renderPass = pass;
  info.attachmentCount = total;
  info.pAttachments = views;
  info.width = width;
  info.height = height;
  info.layers = 1;
  VkFramebuffer made = VK_NULL_HANDLE;
  if (device_->note(device_->fn.vkCreateFramebuffer(device_->handle, &info, nullptr, &made), "vkCreateFramebuffer") != VK_SUCCESS)
    return VK_NULL_HANDLE;
  framebuffers_[key] = made;
  return made;
}

void IRenderDevice::forget_view(uint64_t id) {
  std::lock_guard lock(passes_lock_);
  for (auto at = framebuffers_.begin(); at != framebuffers_.end();) {
    if (std::find(at->first.views.begin(), at->first.views.end(), id) == at->first.views.end()) {
      ++at;
      continue;
    }
    let_go([device = device_, framebuffer = at->second] { device->fn.vkDestroyFramebuffer(device->handle, framebuffer, nullptr); });
    at = framebuffers_.erase(at);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Timers.

void IRenderDevice::CreateQuery(const QueryDesc&, IQuery** out) {
  if (!out) return;
  *out = nullptr;
  if (!device_->features.timestamps) return;
  auto* query = new IQuery(*this);
  query->AddRef();
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = IQuery::kPairs * 2;
  if (device_->note(device_->fn.vkCreateQueryPool(device_->handle, &info, nullptr, &query->pool_), "vkCreateQueryPool") != VK_SUCCESS) {
    query->Release();
    return;
  }
  *out = query;
}

IQuery::~IQuery() {
  if (pool_)
    device_.let_go([device = device_.device_, pool = pool_] { device->fn.vkDestroyQueryPool(device->handle, pool, nullptr); });
}

bool IQuery::GetData(void* data, Uint32 size, bool) {
  if (!data || size < sizeof(QueryDataDuration)) return false;
  uint32_t best = kPairs;
  for (uint32_t i = 0; i < kPairs; ++i)
    if (epochs_[i] && device_.passed(epochs_[i]) && (best == kPairs || epochs_[i] >= epochs_[best])) best = i;
  if (best == kPairs) return false;
  uint64_t ticks[2] = {};
  backend::Device& device = *device_.device_;
  if (device.fn.vkGetQueryPoolResults(device.handle, pool_, best * 2, 2, sizeof(ticks), ticks, 8, VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
    return false;
  const uint32_t bits = device.graphics.timestamp_bits;
  const uint64_t mask = bits >= 64 ? ~uint64_t(0) : (uint64_t(1) << bits) - 1;
  auto* out = static_cast<QueryDataDuration*>(data);
  out->Duration = (ticks[1] - ticks[0]) & mask;
  out->Frequency = uint64_t(1e9 / double(device.properties.limits.timestampPeriod));
  return true;
}

RenderDeviceInfo IRenderDevice::GetDeviceInfo() const {
  RenderDeviceInfo info;
  info.Features.DurationQueries = device_ && device_->features.timestamps ? DEVICE_FEATURE_STATE_ENABLED : DEVICE_FEATURE_STATE_DISABLED;
  return info;
}

// ---------------------------------------------------------------------------------------------------------------
// The device itself, and what waits for the GPU.

void IRenderDevice::create(backend::Device& device, backend::Allocator& allocator, backend::Queue& queue) {
  device_ = &device;
  allocator_ = &allocator;
  queue_ = &queue;
}

void IRenderDevice::shutdown() {
  if (!device_) return;
  stop_ahead();
  for (auto& each : nothing_) each.Release();
  {
    std::lock_guard lock(uploads_lock_);
    for (Upload& upload : uploads_) allocator_->destroy(upload.staging);
    uploads_.clear();
  }
  for (;;) {
    std::deque<Gone> gone;
    {
      std::lock_guard lock(gone_lock_);
      gone.swap(gone_);
    }
    if (gone.empty()) break;
    for (Gone& each : gone) each.destroy();
  }
  for (auto& [key, framebuffer] : framebuffers_) device_->fn.vkDestroyFramebuffer(device_->handle, framebuffer, nullptr);
  framebuffers_.clear();
  for (auto& [key, pass] : passes_) device_->fn.vkDestroyRenderPass(device_->handle, pass, nullptr);
  passes_.clear();
  for (auto& [key, made] : samplers_) device_->fn.vkDestroySampler(device_->handle, made.first, nullptr);
  samplers_.clear();
  device_ = nullptr;
}

void IRenderDevice::let_go(std::function<void()> destroy) {
  std::lock_guard lock(gone_lock_);
  gone_.push_back({open_epoch(), std::move(destroy)});
}

void IRenderDevice::submitted(uint64_t point) {
  {
    std::lock_guard lock(epochs_lock_);
    submitted_.emplace_back(open_epoch(), point);
    open_.fetch_add(1, std::memory_order_acq_rel);
  }
  collect();
}

bool IRenderDevice::passed(uint64_t epoch) {
  if (epoch <= passed_.load(std::memory_order_acquire)) return true;
  if (epoch >= open_epoch()) return false;
  std::lock_guard lock(epochs_lock_);
  while (!submitted_.empty() && queue_->passed(submitted_.front().second)) {
    passed_.store(submitted_.front().first, std::memory_order_release);
    submitted_.pop_front();
  }
  return epoch <= passed_.load(std::memory_order_acquire);
}

void IRenderDevice::collect() {
  std::vector<Gone> now;
  {
    std::lock_guard lock(gone_lock_);
    while (!gone_.empty() && passed(gone_.front().epoch)) {
      now.push_back(std::move(gone_.front()));
      gone_.pop_front();
    }
  }
  for (Gone& each : now) each.destroy();
}

}  // namespace bf::render::gfx
