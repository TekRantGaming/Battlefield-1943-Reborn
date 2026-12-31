// What a texture binding of a draw samples, with the resolved textures (task T-0041, item 4 of docs/renderer-draw.md
// "What is left", the resolved half): NativeXRenderer's Textures look ups (View, HostSwizzle, IsResolved, Resolved and
// ReadsPacked in textures.cpp), on our TextureBindings (the guest textures) and our ResolvedTextures (the resolve
// registry).
//
// For each texture binding, in this order:
// - A 1D, 2D or cube binding of a fetch of type texture, in a format a resolve can write (resolvable_format), takes
//   the newest valid texture resolved to the fetch's base address, among the cubes for a cube binding and among the
//   others for the rest. A depth resolve (k_24_8, k_24_8_FLOAT) read as k_8_8_8_8 by a binding that is not a cube
//   reads its depth and stencil words (D64): the texture is marked `read_packed`, so that the resolves into it write
//   the words from now on, and its packed copy is bound once a resolve wrote it, else the zero placeholder.
// - Else the guest texture of the binding (TextureBindings::guest_view), else the placeholder of the dimension.
//
// The swizzle and signs the shaders get (HostSwizzle) follow the fetch's own dimension: for a resolved texture, the
// guest swizzle through its host format's (one component RRRR, two RGGG, else RGBA; RGBA8 for the packed words) and
// the fetch's swizzled signs; else the guest binding's. IsResolved and Resolved: a 1D or 2D fetch that reads a
// resolved texture. ReadsPacked: a 2D fetch as k_8_8_8_8 of a depth resolve, sampled at the nearest texel (D113).
//
// Left out, on purpose: NativeXRenderer keeps what each look up found for the fetch constant's words until the
// resolved textures or the guest bindings change, or a frame begins (D83). Ours looks up every time: only the time
// differs (the test runs both side by side). What the draws found is kept by draw_textures.h. Also left out:
// NoteGuestRead, which only feeds NativeXRenderer's log.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. Threads: one at a time.
#pragma once
#include <cstdint>
#include <vector>

#include "constants.h"
#include "resolved_textures.h"
#include "texture_bindings.h"

namespace bf::render::draw {

// The fields of a fetch constant the look ups read.
struct FetchLookup {
  uint32_t type;       // dword 0 bits 0 and 1: 2 is a texture
  uint32_t format;     // dword 1 bits 0 to 5
  uint32_t address;    // dword 1 bits 12 to 31, as a GPU address (the base page times 4096)
  uint32_t dimension;  // dword 5 bits 9 and 10: 0 1D, 1 2D or stacked, 2 3D, 3 cube
  uint32_t swizzle;    // dword 3 bits 1 to 12
};
FetchLookup fetch_lookup(const uint32_t (&words)[6]);

class TextureViews {
 public:
  // `resolved` null: no resolved textures (every binding takes the guest texture or a placeholder).
  void init(TextureBindings* bindings, ResolvedTextures* resolved) {
    bindings_ = bindings;
    resolved_ = resolved;
  }
  TextureBindings* bindings() const { return bindings_; }

  // The view a texture binding of `dimension` and sign samples for fetch constant `fetch_constant`, whose words are
  // `words`. The guest binding of the constant is requested here when it was not for these words. Marks the texture it
  // finds used (the resolved ones in the registry's frame, the guest ones in `frame`). VK_NULL_HANDLE only without
  // placeholders.
  VkImageView view(uint32_t fetch_constant, const uint32_t (&words)[6], ViewDimension dimension, bool is_signed,
                   uint64_t frame, ViewKind* kind = nullptr);
  // The resolved texture a binding of this dimension reads: `view` gives it, its packed copy, or the packed
  // placeholder until a resolve wrote that. Null: `view` takes the guest texture. Marks nothing.
  ResolvedTexture* source(const uint32_t (&words)[6], ViewDimension dimension) {
    bool packed = false;
    return resolved_for(fetch_lookup(words), dimension, packed);
  }
  // Whether there is one: the guest texture's data is not read then.
  bool takes_resolve(const uint32_t (&words)[6], ViewDimension dimension) { return source(words, dimension) != nullptr; }
  // The swizzle (12 bits) and swizzled signs the shaders apply for that fetch constant.
  void host_swizzle(uint32_t fetch_constant, const uint32_t (&words)[6], uint32_t& swizzle, uint8_t& signs);
  // Whether a binding of a 1D or 2D fetch reads a resolved texture kept at the render scale (D37), and not numbers at
  // the guest's size (ResolvedTexture::data).
  bool is_resolved(const uint32_t (&words)[6]);
  // The resolved texture such a fetch reads, or null: its host and guest sizes (D93).
  const ResolvedTexture* resolved(const uint32_t (&words)[6]) { return find(words); }
  ResolvedTexture* find(const uint32_t (&words)[6]);
  // Whether a 2D fetch as k_8_8_8_8 reads a depth resolve's words: its samplers take the nearest texel (D113).
  bool reads_packed(const uint32_t (&words)[6]);

  // The resolved textures (or their packed copies) the views handed out since the last call, in order, each once a
  // call: a draw records their barriers into the shaders' layout before its render pass (resolved_use).
  struct Viewed {
    ResolvedTexture* texture;
    bool packed;
  };
  std::vector<Viewed> take_viewed() {
    std::vector<Viewed> out;
    out.swap(viewed_);
    return out;
  }
  // The same without a new list at every draw: read it, then forget it.
  const std::vector<Viewed>& viewed() const { return viewed_; }
  void forget_viewed() { viewed_.clear(); }

  // The address of the depth resolve whose words a view looked up since the last call read, 0 if none (D113).
  uint32_t take_packed_read() {
    const uint32_t address = packed_read_;
    packed_read_ = 0;
    return address;
  }
  struct Stats {
    uint32_t resolved = 0, guest = 0, placeholders = 0, other_dimension = 0;
  };
  // A diagnosis of the glue: the look ups since the last take that bound a placeholder or another dimension, or the
  // guest texture at an address the registry keeps a texture for, each set of words once, up to 64.
  struct Note {
    uint32_t words[6];
    ViewDimension dimension;
    ViewKind kind;
    bool resolved_kept;  // the registry keeps a texture at the address
  };
  std::vector<Note> take_notes() {
    std::vector<Note> out;
    out.swap(notes_);
    return out;
  }
  const Stats& stats() const { return stats_; }
  Stats take_stats() {
    const Stats stats = stats_;
    stats_ = Stats();
    return stats;
  }
  // The look ups a draw did not repeat, since what an earlier one found is still right: by ViewKind.
  void count(const uint16_t (&kinds)[4]) {
    stats_.resolved += kinds[0], stats_.guest += kinds[1], stats_.placeholders += kinds[2];
    stats_.other_dimension += kinds[3];
  }

 private:
  // The newest valid resolved texture a fetch may read, or null.
  ResolvedTexture* newest(const FetchLookup& f, bool cube);
  // The resolved texture a binding of this dimension samples in place of the guest texture, or null. `packed`: it reads
  // a depth resolve's packed words.
  ResolvedTexture* resolved_for(const FetchLookup& f, ViewDimension dimension, bool& packed);

  TextureBindings* bindings_ = nullptr;
  ResolvedTextures* resolved_ = nullptr;
  void note_viewed(ResolvedTexture* texture, bool packed);
  uint32_t packed_read_ = 0;
  std::vector<Viewed> viewed_;
  Stats stats_;
  std::vector<Note> notes_;
};

// What the textures of a draw give the system constants (NativeXRenderer's loops in FillSystemConstants): for each
// used fetch constant its swizzle and signs, and with `scaled` (the render scale is not 1) the ones that read a
// resolved texture.
void texture_constants(TextureViews& views, uint32_t used_mask, const uint32_t (&fetch)[32][6], bool scaled,
                       TextureConstants& out);

}  // namespace bf::render::draw
