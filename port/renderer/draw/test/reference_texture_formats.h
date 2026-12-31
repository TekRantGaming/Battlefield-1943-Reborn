// The interface between the test of the texture host formats (test_texture_formats.cpp, our side) and its reference
// (nxr_texture_formats.cc: NativeXRenderer's own kHostFormats and GetHostFormat, DiligentCore's own
// TexFormatToVkFormat, the SDK's own GuestToHostSwizzle and SwizzleSigns, taken by run.py from local/). Plain types
// only, so neither side sees the other's headers.
#pragma once
#include <cstdint>

namespace ref {

struct HostFormat {
  uint32_t format;         // VkFormat, through DiligentCore's TexFormatToVkFormat
  int32_t load;            // the SDK's LoadShaderIndex
  bool block_compressed;
  uint32_t swizzle;
  uint32_t signed_format;  // VkFormat
};

// NativeXRenderer's GetHostFormat for a texture key of this format and size, with its device's block compression.
HostFormat host_format(uint32_t format, uint32_t width, uint32_t height, bool block_compression);
// The SDK's LoadShaderIndex of "kLoadShaderIndex" + name, or -1 when there is none of that name.
int32_t load_index(const char* name);
uint32_t guest_to_host_swizzle(uint32_t guest_swizzle, uint32_t host_format_swizzle);
uint8_t swizzle_signs(const uint32_t fetch[6]);

// The image NativeXRenderer's CreateTexture makes for a texture key (its TextureDesc up to the call of the device), as
// DiligentCore's TextureDescToVkImageCreateInfo gives it to Vulkan, and the views of its HostTexture. Vulkan's values.
struct ImageDesc {
  bool ok;  // CreateTexture reaches the device
  uint32_t type, flags, format, width, height, depth, mips, layers;
  uint32_t view_type, view_format, signed_view_format;
};
// `dimension`: the SDK's DataDimension (0 1D, 1 2D or stacked, 2 3D, 3 cube).
ImageDesc image_desc(uint32_t format, uint32_t dimension, uint32_t width, uint32_t height, uint32_t depth_or_array_size,
                     uint32_t mip_max_level, bool block_compression);

}  // namespace ref
