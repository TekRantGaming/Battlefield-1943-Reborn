// The host formats of the guest textures and the swizzles a draw's shaders apply (task T-0041, item 4 of
// docs/renderer-draw.md "What is left", the first part of the texture half).
//
// The table is NativeXRenderer's (GuestTextures::kHostFormats and GetHostFormat in guest_textures.cpp): for each of
// the 64 Xenos texture formats, the host format, the load that fills it, whether the host keeps the guest's blocks,
// the swizzle from the guest's components to the host's, and the format the same bits are read in by a signed binding
// (its D85). The host formats are in Vulkan's values as DiligentCore's Vulkan backend gives them for NativeXRenderer's
// formats (VulkanTypeConversions.cpp, with NativeXRenderer's patches 0002 and 0008: BC1 with one bit alpha, and
// B5G5R5A1 as A1R5G5B5). A block compressed format whose size is not a whole number of blocks, or on a device without
// the BC formats, is decompressed instead.
//
// The swizzles are the SDK's (TextureCache::GuestToHostSwizzle and texture_util::SwizzleSigns): what the shaders get
// in the system constants for each used texture.
//
// Plain C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstdint>

#include "../../backend/vk.h"

namespace bf::render::draw {

// The loads of the SDK's load shaders, by their names there (TextureCache::LoadShaderIndex less its prefix).
enum class TextureLoad : uint8_t {
  kUnknown,
  k8bpb,
  k16bpb,
  k32bpb,
  k64bpb,
  k128bpb,
  kR5G5B5A1ToB5G5R5A1,
  kR5G6B5ToRGBA8,
  kR5G5B6ToB5G6R5WithRBGASwizzle,
  kRGBA4ToRGBA8,
  kGBGR8ToRGB8,
  kBGRG8ToRGB8,
  kR10G11B11ToRGBA16,
  kR11G11B10ToRGBA16,
  kDXT1ToRGBA8,
  kDXT3ToRGBA8,
  kDXT5ToRGBA8,
  kDXNToRG8,
  kDXT3A,
  kDXT5AToR8,
  kCTX1,
  kDepthUnorm,
  kDepthFloat,
};
const char* texture_load_name(TextureLoad load);  // the SDK's name less "kLoadShaderIndex"

struct TextureHostFormat {
  VkFormat format;  // VK_FORMAT_UNDEFINED: no host format, the texture is not made
  TextureLoad load;
  bool block_compressed;  // the host keeps the guest's blocks
  uint32_t swizzle;       // guest components to host components, 3 bits each
  VkFormat signed_format = VK_FORMAT_UNDEFINED;  // the same bits read as signed (D85), or none
};

// The host format of a texture of this format (the texture key's) and size. `block_compression`: the device has the
// BC formats.
const TextureHostFormat& texture_host_format(uint32_t format, uint32_t width, uint32_t height, bool block_compression);

// The swizzle the shaders apply: each guest component through the host format's swizzle; the constants 0 and 1 kept,
// and the values 6 and 7 taken as 0 and 1.
uint32_t guest_to_host_swizzle(uint32_t guest_swizzle, uint32_t host_format_swizzle);
// The sign of each swizzled component (2 bits each) from the fetch constant's signs and swizzle (dword 0 and 3).
uint8_t swizzle_signs(const uint32_t fetch[6]);

}  // namespace bf::render::draw
