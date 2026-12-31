#include "texture_image.h"

namespace bf::render::draw {

namespace {

using resources::Dimension;

// DiligentCore's Vulkan format of the typeless format NativeXRenderer gives a texture with a signed reading (its
// TexFormatToVkFormat of R8, RG8, RGBA8, R16, RG16 and RGBA16 TYPELESS), or VK_FORMAT_UNDEFINED when NativeXRenderer
// keeps the format (CreateTexture's switch).
VkFormat typeless_image_format(VkFormat host) {
  switch (host) {
    case VK_FORMAT_R8_UNORM: return VK_FORMAT_R8_UNORM;
    case VK_FORMAT_R8G8_UNORM: return VK_FORMAT_R8G8_UNORM;
    case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_R16_UNORM: return VK_FORMAT_R16_SFLOAT;
    case VK_FORMAT_R16G16_UNORM: return VK_FORMAT_R16G16_SFLOAT;
    case VK_FORMAT_R16G16B16A16_UNORM: return VK_FORMAT_R16G16B16A16_SFLOAT;
    default: return VK_FORMAT_UNDEFINED;
  }
}

// The loads host_textures.cpp writes: T-0042's load_texture gives their host bytes.
bool load_written(TextureLoad load) {
  switch (load) {
    case TextureLoad::k8bpb:
    case TextureLoad::k16bpb:
    case TextureLoad::k32bpb:
    case TextureLoad::k64bpb:
    case TextureLoad::k128bpb:
    case TextureLoad::kR5G6B5ToRGBA8:
      return true;
    default:
      return false;
  }
}

}  // namespace

uint32_t host_block_bytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8_UNORM:
    case VK_FORMAT_R8_SNORM:
      return 1;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R8G8_SNORM:
    case VK_FORMAT_R16_UNORM:
    case VK_FORMAT_R16_SNORM:
    case VK_FORMAT_R16_SFLOAT:
    case VK_FORMAT_A1R5G5B5_UNORM_PACK16:
    case VK_FORMAT_B5G6R5_UNORM_PACK16:
    case VK_FORMAT_R5G6B5_UNORM_PACK16:
    case VK_FORMAT_R4G4B4A4_UNORM_PACK16:
    case VK_FORMAT_B4G4R4A4_UNORM_PACK16:
      return 2;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16_SNORM:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R32_UINT:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT:
      return 4;
    case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R16G16B16A16_SNORM:
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
    case VK_FORMAT_BC4_UNORM_BLOCK:
      return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
    case VK_FORMAT_BC2_UNORM_BLOCK:
    case VK_FORMAT_BC3_UNORM_BLOCK:
    case VK_FORMAT_BC5_UNORM_BLOCK:
      return 16;
    default:
      return 0;
  }
}

TextureImageDesc texture_image_desc(const resources::TextureKey& key, bool block_compression, bool loads_written) {
  TextureImageDesc d;
  if (!key.valid) {
    d.reason = "no texture";
    return d;
  }
  d.host = texture_host_format(uint32_t(key.format), key.width, key.height, block_compression);
  if (d.host.format == VK_FORMAT_UNDEFINED || d.host.load == TextureLoad::kUnknown) {
    d.reason = "no host format";
    return d;
  }
  if (loads_written && !load_written(d.host.load)) {
    d.reason = "load not written";
    return d;
  }
  switch (key.dimension) {
    case Dimension::k3D:
      d.type = VK_IMAGE_TYPE_3D;
      d.flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;  // DiligentCore's, with 2D views of 3D textures supported
      d.extent = {key.width, key.height, key.depth_or_array_size};
      d.layers = 1;
      d.view_type = VK_IMAGE_VIEW_TYPE_3D;
      d.dimension = ViewDimension::k3D;
      break;
    case Dimension::kCube:
      if (key.width != key.height) {  // the game has none; Vulkan allows none, and a driver may do anything with one
        d.reason = "a cube that is not square";
        return d;
      }
      d.type = VK_IMAGE_TYPE_2D;
      d.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
      d.extent = {key.width, key.height, 1};
      d.layers = 6;
      d.view_type = VK_IMAGE_VIEW_TYPE_CUBE;
      d.dimension = ViewDimension::kCube;
      break;
    default:  // 1D (height 1) and 2D or stacked: 2D arrays
      d.type = VK_IMAGE_TYPE_2D;
      d.extent = {key.width, key.height, 1};
      d.layers = key.depth_or_array_size;
      d.view_type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
      d.dimension = ViewDimension::k2DArray;
      break;
  }
  d.mips = key.mip_max_level + 1;
  d.format = d.host.format;
  d.view_format = d.host.format;
  const VkFormat typeless = d.host.signed_format != VK_FORMAT_UNDEFINED ? typeless_image_format(d.host.format)
                                                                        : VK_FORMAT_UNDEFINED;
  if (typeless != VK_FORMAT_UNDEFINED) {
    d.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    d.format = typeless;
    d.signed_view_format = d.host.signed_format;
  }
  d.ok = true;
  return d;
}

VkImageCreateInfo texture_image_create_info(const TextureImageDesc& d) {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.flags = d.flags;
  info.imageType = d.type;
  info.format = d.format;
  info.extent = d.extent;
  info.mipLevels = d.mips;
  info.arrayLayers = d.layers;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  return info;
}

}  // namespace bf::render::draw
