#include "texture_bindings.h"

#include <bit>
#include <cstring>

#include "texture_formats.h"

namespace bf::render::draw {

namespace {

bool same_key(const resources::TextureKey& a, const resources::TextureKey& b) {
  if (a.valid != b.valid) return false;
  if (!a.valid) return true;
  return a.base_page == b.base_page && a.mip_page == b.mip_page && a.dimension == b.dimension && a.width == b.width &&
         a.height == b.height && a.depth_or_array_size == b.depth_or_array_size && a.pitch_div_32 == b.pitch_div_32 &&
         a.mip_max_level == b.mip_max_level && a.tiled == b.tiled && a.packed_mips == b.packed_mips &&
         a.format == b.format && a.endian == b.endian;
}

}  // namespace

uint32_t TextureBindings::request(uint32_t used_mask, const uint32_t (&fetch)[32][6]) {
  uint32_t changed = 0;
  for (uint32_t left = used_mask; left; left &= left - 1) {
    const uint32_t index = uint32_t(std::countr_zero(left));
    if (request(index, fetch[index])) changed |= 1u << index;
  }
  return changed;
}

bool TextureBindings::request(uint32_t index, const uint32_t (&words)[6]) {
  // NativeXRenderer's GuestTextures::RequestTextures: a used constant whose words differ from the ones last seen
  // counts as written (TextureFetchConstantWritten), so its binding is computed again.
  const uint32_t bit = 1u << index;
  if (!(seen_mask_ & bit) || std::memcmp(seen_[index], words, sizeof(seen_[index]))) {
    std::memcpy(seen_[index], words, sizeof(seen_[index]));
    seen_mask_ |= bit;
    in_sync_ &= ~bit;
  }
  return !(in_sync_ & bit) && compute(index, words);
}

// The SDK's TextureCache::RequestTextures.
bool TextureBindings::compute(uint32_t index, const uint32_t (&fetch)[6]) {
  FetchBinding& binding = bindings_[index];
  const resources::TextureKey old_key = binding.key;
  const uint8_t old_signs = binding.swizzled_signs;
  resources::FetchWords words;
  std::memcpy(words.dword, fetch, sizeof(words.dword));
  // BindingInfoFromFetchConstant, with the SDK's cvar gpu_allow_invalid_fetch_constants off (NativeXRenderer's).
  const resources::TextureKey key = resources::texture_key(words, false);
  binding.key = key;
  binding.swizzled_signs = key.valid ? swizzle_signs(fetch) : kSwizzledSignsUnsigned;
  in_sync_ |= 1u << index;
  if (!key.valid) {
    binding = FetchBinding();
    return old_key.valid;
  }
  const uint32_t old_host_swizzle = binding.host_swizzle;
  const TextureHostFormat& host = texture_host_format(uint32_t(key.format), key.width, key.height, block_compression_);
  binding.host_swizzle = guest_to_host_swizzle((fetch[3] >> 1) & 0xFFF, host.swizzle);
  const bool key_changed = !same_key(key, old_key);
  if (key_changed) binding.texture = textures_ ? textures_->find_or_create(key) : nullptr;
  return key_changed || binding.host_swizzle != old_host_swizzle ||
         any_sign_not_signed(binding.swizzled_signs) != any_sign_not_signed(old_signs) ||
         any_sign_signed(binding.swizzled_signs) != any_sign_signed(old_signs);
}

void TextureBindings::mark_used(uint32_t used_mask, uint64_t frame) const {
  for (uint32_t left = used_mask; left; left &= left - 1) {
    const FetchBinding* binding = valid(uint32_t(std::countr_zero(left)));
    if (binding && binding->texture) HostTextures::use(*binding->texture, frame);
  }
}

uint32_t TextureBindings::reset() {
  uint32_t reset_mask = 0;
  for (uint32_t index = 0; index < 32; ++index) {
    if (!bindings_[index].key.valid) continue;
    bindings_[index] = FetchBinding();
    reset_mask |= 1u << index;
  }
  in_sync_ &= ~reset_mask;
  return reset_mask;
}

VkImageView TextureBindings::guest_view(uint32_t fetch_constant, ViewDimension dimension, bool is_signed,
                                        uint64_t frame, bool& other_dimension) const {
  other_dimension = false;
  const FetchBinding* binding = valid(fetch_constant);
  if (!binding || !binding->texture) return VK_NULL_HANDLE;
  HostTexture& texture = *binding->texture;
  if (texture.desc.dimension != dimension) {
    other_dimension = true;
    return VK_NULL_HANDLE;
  }
  HostTextures::use(texture, frame);
  if (is_signed && texture.signed_view) return texture.signed_view;
  return texture.view;
}

VkImageView TextureBindings::view(uint32_t fetch_constant, ViewDimension dimension, bool is_signed, uint64_t frame,
                                  ViewKind* kind) const {
  bool other_dimension = false;
  if (VkImageView v = guest_view(fetch_constant, dimension, is_signed, frame, other_dimension)) {
    if (kind) *kind = ViewKind::kGuest;
    return v;
  }
  if (kind) *kind = other_dimension ? ViewKind::kOtherDimension : ViewKind::kPlaceholder;
  return textures_ ? textures_->placeholder(dimension) : VK_NULL_HANDLE;
}

}  // namespace bf::render::draw
