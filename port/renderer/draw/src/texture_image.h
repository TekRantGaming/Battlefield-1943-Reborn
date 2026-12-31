// The image of a guest texture on the host (task T-0041, item 4 of docs/renderer-draw.md "What is left"): what
// NativeXRenderer's GuestTextures::CreateTexture (guest_textures.cpp) makes for a texture key, as DiligentCore's
// TextureVkImpl gives it to Vulkan, and its views (GuestTextures::HostTexture). host_textures.h has the rules.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstdint>

#include "../../backend/vk.h"
#include "../../resources/src/fetch.h"
#include "texture_formats.h"

namespace bf::render::draw {

// The view dimension a texture binding of the translated shaders samples (the SDK's FetchOpDimension: 1D and 2D
// bindings sample 2D arrays, 3D and stacked bindings 3D images, cube bindings cubes).
enum class ViewDimension : uint8_t { k2DArray = 0, k3D = 1, kCube = 2 };

// What the image of a texture key is made with.
struct TextureImageDesc {
  bool ok = false;           // false: no image (no host format, or a load not written yet)
  const char* reason = "";   // when not ok
  TextureHostFormat host;    // texture_host_format of the key
  VkImageType type = VK_IMAGE_TYPE_2D;
  VkImageCreateFlags flags = 0;  // cube compatible for cubes, mutable format with a signed reading
  VkFormat format = VK_FORMAT_UNDEFINED;  // the image's own format
  VkExtent3D extent{1, 1, 1};
  uint32_t mips = 1;
  uint32_t layers = 1;
  VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  ViewDimension dimension = ViewDimension::k2DArray;
  VkFormat view_format = VK_FORMAT_UNDEFINED;         // the view every unsigned binding gets
  VkFormat signed_view_format = VK_FORMAT_UNDEFINED;  // the signed view (D85), or none
};

// The image NativeXRenderer makes for a key: its CreateTexture through DiligentCore. `block_compression`: the device
// has the BC formats. `loads_written`: false gives the image whatever its load (for the comparison with
// NativeXRenderer); true refuses the loads this file does not write yet.
TextureImageDesc texture_image_desc(const resources::TextureKey& key, bool block_compression, bool loads_written = true);
VkImageCreateInfo texture_image_create_info(const TextureImageDesc& desc);
// Bytes of one host block (one texel for formats that are not block compressed), 0 when unknown.
uint32_t host_block_bytes(VkFormat format);

}  // namespace bf::render::draw
