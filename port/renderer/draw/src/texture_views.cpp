#include "texture_views.h"

#include "texture_formats.h"

namespace bf::render::draw {

namespace {

constexpr uint32_t kFetchTexture = 2;  // xenos::FetchConstantType::kTexture
constexpr uint32_t kData1D = 0, kData2DOrStacked = 1, kDataCube = 3;
constexpr uint32_t kFormat8888 = 6, kFormat24_8 = 22, kFormat24_8Float = 23;
// The swizzle of a host format with one, two or four components: what the guest swizzle goes through.
constexpr uint32_t kSwizzleRRRR = 0x000, kSwizzleRGGG = 0x248, kSwizzleRGBA = 0x688;

// NativeXRenderer's MayReadResolve: a fetch of a texture, in a format a resolve writes (D70).
bool may_read_resolve(const FetchLookup& f) { return f.type == kFetchTexture && resolvable_format(f.format); }

// NativeXRenderer's ReadsPackedWords: the fetch reads a depth resolve's memory as k_8_8_8_8 (D64).
bool reads_packed_words(const ResolvedTexture& t, const FetchLookup& f, bool cube) {
  return !cube && f.format == kFormat8888 && (t.guest_format == kFormat24_8 || t.guest_format == kFormat24_8Float);
}

uint32_t resolved_format_swizzle(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8_UNORM:
    case VK_FORMAT_R16_UNORM:
    case VK_FORMAT_R16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT:
      return kSwizzleRRRR;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
      return kSwizzleRGGG;
    default:
      return kSwizzleRGBA;
  }
}

}  // namespace

FetchLookup fetch_lookup(const uint32_t (&words)[6]) {
  FetchLookup f;
  f.type = words[0] & 3;
  f.format = words[1] & 0x3F;
  f.address = (words[1] >> 12) << 12;
  f.dimension = (words[5] >> 9) & 3;
  f.swizzle = (words[3] >> 1) & 0xFFF;
  return f;
}

ResolvedTexture* TextureViews::newest(const FetchLookup& f, bool cube) {
  if (!resolved_) return nullptr;
  return resolved_->find_newest(f.address, cube);
}

ResolvedTexture* TextureViews::resolved_for(const FetchLookup& f, ViewDimension dimension, bool& packed) {
  const bool cube = dimension == ViewDimension::kCube;
  if ((dimension != ViewDimension::k2DArray && !cube) || !may_read_resolve(f)) return nullptr;
  ResolvedTexture* t = newest(f, cube);
  if (!t) return nullptr;
  packed = reads_packed_words(*t, f, cube);
  return packed || t->made ? t : nullptr;
}

VkImageView TextureViews::view(uint32_t fetch_constant, const uint32_t (&words)[6], ViewDimension dimension,
                               bool is_signed, uint64_t frame, ViewKind* kind) {
  const FetchLookup f = fetch_lookup(words);
  ViewKind found = ViewKind::kPlaceholder;
  VkImageView result = VK_NULL_HANDLE;
  bool packed = false;
  if (ResolvedTexture* t = resolved_for(f, dimension, packed)) {
    resolved_->mark_used(t);
    if (packed) {
      // Depth resolves into it write the words from now on; until one has, zero words and no stencil (D64).
      t->read_packed = true;
      if (t->packed_written && t->packed_made) {
        found = ViewKind::kResolved;
        packed_read_ = t->address;
        result = t->packed_array_view;
        note_viewed(t, true);
      } else {
        HostTextures* textures = bindings_ ? bindings_->textures() : nullptr;
        result = textures ? textures->placeholder_packed() : VK_NULL_HANDLE;
      }
    } else {
      // A cube binding found a cube and the others a texture that is not one: the view of its slices or faces.
      ResolvedTexture& read = as_read(*t, words);
      found = ViewKind::kResolved;
      result = read.view();
      note_viewed(&read, false);
    }
  } else {
    bool other_dimension = false;
    if (bindings_) bindings_->request(fetch_constant, words);
    VkImageView guest = bindings_ ? bindings_->guest_view(fetch_constant, dimension, is_signed, frame, other_dimension)
                                  : VK_NULL_HANDLE;
    if (guest) {
      found = ViewKind::kGuest;
      result = guest;
    } else {
      found = other_dimension ? ViewKind::kOtherDimension : ViewKind::kPlaceholder;
      result = bindings_ ? bindings_->placeholder(dimension) : VK_NULL_HANDLE;
    }
  }
  switch (found) {
    case ViewKind::kResolved:
      ++stats_.resolved;
      break;
    case ViewKind::kGuest:
      ++stats_.guest;
      break;
    case ViewKind::kPlaceholder:
      ++stats_.placeholders;
      break;
    case ViewKind::kOtherDimension:
      ++stats_.other_dimension;
      break;
  }
  if (kind) *kind = found;
  const bool kept = resolved_ && found != ViewKind::kResolved && resolved_->any_at(f.address);
  if ((found == ViewKind::kPlaceholder || found == ViewKind::kOtherDimension || kept) && notes_.size() < 64) {
    bool seen = false;
    for (const Note& n : notes_) {
      bool same = n.dimension == dimension;
      for (uint32_t i = 0; same && i < 6; ++i) same = n.words[i] == words[i];
      seen = seen || same;
    }
    if (!seen) {
      Note n{};
      for (uint32_t i = 0; i < 6; ++i) n.words[i] = words[i];
      n.dimension = dimension;
      n.kind = found;
      n.resolved_kept = kept;
      notes_.push_back(n);
    }
  }
  return result;
}

void TextureViews::note_viewed(ResolvedTexture* texture, bool packed) {
  for (const Viewed& v : viewed_) {
    if (v.texture == texture && v.packed == packed) return;
  }
  viewed_.push_back({texture, packed});
}

void TextureViews::host_swizzle(uint32_t fetch_constant, const uint32_t (&words)[6], uint32_t& swizzle,
                                uint8_t& signs) {
  const FetchLookup f = fetch_lookup(words);
  const bool flat = f.dimension == kData1D || f.dimension == kData2DOrStacked;
  const bool cube = f.dimension == kDataCube;
  if ((flat || cube) && may_read_resolve(f)) {
    if (ResolvedTexture* t = newest(f, cube)) {
      const bool packed = reads_packed_words(*t, f, cube);
      if (packed || t->made) {
        const uint32_t host = packed ? kSwizzleRGBA : resolved_format_swizzle(t->format);
        swizzle = guest_to_host_swizzle(f.swizzle, host);
        signs = swizzle_signs(words);
        return;
      }
    }
  }
  if (bindings_) {
    bindings_->request(fetch_constant, words);
    swizzle = bindings_->host_swizzle(fetch_constant);
    signs = bindings_->swizzled_signs(fetch_constant);
  } else {
    swizzle = kSwizzle0000;
    signs = kSwizzledSignsUnsigned;
  }
}

ResolvedTexture* TextureViews::find(const uint32_t (&words)[6]) {
  const FetchLookup f = fetch_lookup(words);
  const bool flat = f.dimension == kData1D || f.dimension == kData2DOrStacked;
  if (!flat || !may_read_resolve(f)) return nullptr;
  ResolvedTexture* t = newest(f, false);
  return t && t->made ? t : nullptr;
}

bool TextureViews::is_resolved(const uint32_t (&words)[6]) {
  const ResolvedTexture* t = find(words);
  return t && !t->data && !t->full;
}

bool TextureViews::reads_packed(const uint32_t (&words)[6]) {
  const FetchLookup f = fetch_lookup(words);
  if (f.format != kFormat8888 || f.dimension != kData2DOrStacked || !may_read_resolve(f)) return false;
  ResolvedTexture* t = newest(f, false);
  return t && reads_packed_words(*t, f, false);
}

void texture_constants(TextureViews& views, uint32_t used_mask, const uint32_t (&fetch)[32][6], bool scaled,
                       TextureConstants& out) {
  out.used = used_mask;
  out.resolution_scaled = 0;
  for (uint32_t used = used_mask; used; used &= used - 1) {
    const uint32_t index = uint32_t(__builtin_ctz(used));
    uint32_t swizzle = 0;
    uint8_t signs = 0;
    views.host_swizzle(index, fetch[index], swizzle, signs);
    out.swizzle[index] = uint16_t(swizzle);
    out.signs[index] = signs;
  }
  if (!scaled) return;
  for (uint32_t used = used_mask; used; used &= used - 1) {
    const uint32_t index = uint32_t(__builtin_ctz(used));
    if (views.is_resolved(fetch[index])) out.resolution_scaled |= 1u << index;
  }
}

}  // namespace bf::render::draw
