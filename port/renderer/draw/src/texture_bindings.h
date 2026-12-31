// What each of the 32 texture fetch constants binds (task T-0041, item 4 of docs/renderer-draw.md "What is left"):
// the SDK's TextureCache bindings as NativeXRenderer uses them (RequestTextures, BindingInfoFromFetchConstant,
// GetActiveTextureHostSwizzle and GetActiveTextureSwizzledSigns in the SDK's texture/cache.cpp; GuestTextures::
// RequestTextures and GetView in guest_textures.cpp), and the guest and placeholder half of Textures::FindView and
// FindSwizzle (textures.cpp).
//
// A used fetch constant whose six words differ from the last ones seen gets its binding again: the texture key of
// T-0042 (no key when the constant names no texture), the swizzled signs (texture_util::SwizzleSigns, only with a
// key) and the host swizzle (the guest swizzle through the host format's). A binding whose key, host swizzle, or
// classes of signs (any not signed, any signed) changed is reported changed. NativeXRenderer has no separate signed
// texture (IsSignedVersionSeparateForFormat is the SDK's false), so a binding has one texture, found or made when its
// key changes.
//
// The resolved textures that FindView and FindSwizzle look at first are in texture_views.h, which calls this file for
// the guest half.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstdint>

#include "../../resources/src/fetch.h"
#include "host_textures.h"

namespace bf::render::draw {

constexpr uint8_t kSwizzledSignsUnsigned = 0;  // TextureSign::kUnsigned (0) for each of the four components
constexpr uint32_t kSwizzle0000 = 0x924;       // XE_GPU_TEXTURE_SWIZZLE_0000: each component the constant 0 (value 4)

struct FetchBinding {
  resources::TextureKey key{};  // key.valid false: the fetch constant has no texture
  uint8_t swizzled_signs = kSwizzledSignsUnsigned;
  uint32_t host_swizzle = kSwizzle0000;
  HostTexture* texture = nullptr;  // null: no image for the key
};

// The SDK's texture_util::IsAnySignNotSigned and IsAnySignSigned (kSigned is 1).
constexpr bool any_sign_not_signed(uint8_t signs) { return signs != 0x55; }
constexpr bool any_sign_signed(uint8_t signs) {
  const uint32_t x = signs ^ 0x55u;
  return ((x | (x >> 1)) & 0x55u) != 0x55u;
}

// Where a view of a binding came from (NativeXRenderer's Stats kinds).
enum class ViewKind : uint8_t { kResolved = 0, kGuest = 1, kPlaceholder = 2, kOtherDimension = 3 };

class TextureBindings {
 public:
  // `textures`: where the bindings find and make their textures; null for a test of the bindings alone (no texture).
  // `block_compression`: the device has the BC formats (for the host format's swizzle).
  void init(HostTextures* textures, bool block_compression) {
    textures_ = textures;
    block_compression_ = block_compression;
  }

  // Before a draw binds its textures. `fetch`: the 32 fetch constants, six words each, as the device holds them.
  // Returns the mask of the bindings that changed (the SDK's UpdateTextureBindingsImpl mask).
  uint32_t request(uint32_t used_mask, const uint32_t (&fetch)[32][6]);
  // The same for one constant, whose words are `words`. Whether its binding changed.
  bool request(uint32_t fetch_constant, const uint32_t (&words)[6]);
  // The SDK's ResetTextureBindings: every binding with a key is reset and computed again at its next request.
  // Returns the mask of those reset.
  uint32_t reset();

  // Marks the guest texture of each requested constant used in `frame`, whether its view or a resolved texture's is
  // sampled then: the SDK's RequestTextures does the same (MarkAsUsed). Without it HostTextures::evict let the ones
  // under a resolved texture go at the end of every frame from its first eviction on, and each next frame made them
  // again.
  void mark_used(uint32_t used_mask, uint64_t frame) const;

  // The SDK's GetValidTextureBinding: null when the fetch constant has no key.
  const FetchBinding* valid(uint32_t fetch_constant) const {
    const FetchBinding& b = bindings_[fetch_constant];
    return b.key.valid ? &b : nullptr;
  }
  uint32_t host_swizzle(uint32_t fetch_constant) const {
    const FetchBinding* b = valid(fetch_constant);
    return b ? b->host_swizzle : kSwizzle0000;
  }
  uint8_t swizzled_signs(uint32_t fetch_constant) const {
    const FetchBinding* b = valid(fetch_constant);
    return b ? b->swizzled_signs : kSwizzledSignsUnsigned;
  }

  // GuestTextures::GetView: the texture a binding of this dimension samples, or null when the fetch constant has no
  // texture or (`other_dimension`) one of another dimension. A signed binding gets the signed view when there is one.
  // Marks the texture used in `frame`.
  VkImageView guest_view(uint32_t fetch_constant, ViewDimension dimension, bool is_signed, uint64_t frame,
                         bool& other_dimension) const;
  // Textures::FindView without the resolved textures: the guest texture, else the placeholder of the dimension.
  VkImageView view(uint32_t fetch_constant, ViewDimension dimension, bool is_signed, uint64_t frame,
                   ViewKind* kind = nullptr) const;

  const FetchBinding& binding(uint32_t fetch_constant) const { return bindings_[fetch_constant]; }
  HostTextures* textures() const { return textures_; }
  // The placeholder of a dimension, or none without textures.
  VkImageView placeholder(ViewDimension dimension) const {
    return textures_ ? textures_->placeholder(dimension) : VK_NULL_HANDLE;
  }

 private:
  // The SDK's part of a request, for a binding that is not in sync.
  bool compute(uint32_t index, const uint32_t (&words)[6]);

  HostTextures* textures_ = nullptr;
  bool block_compression_ = true;
  FetchBinding bindings_[32];
  uint32_t seen_[32][6] = {};
  uint32_t seen_mask_ = 0;  // NativeXRenderer's seen_mask_: the constants whose words are in seen_
  uint32_t in_sync_ = 0;    // the SDK's texture_bindings_in_sync_
};

}  // namespace bf::render::draw
