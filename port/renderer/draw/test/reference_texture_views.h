// The reference side of the test of the texture views (task T-0041): NativeXRenderer's own Textures look ups (View,
// HostSwizzle, IsResolved, Resolved, ReadsPacked, with their kept look ups) over NativeXRenderer's own
// ResolvedTextures, built by run.py from local/ (nxr_texture_views.cc), behind plain types so that the test needs none
// of their headers. The registry is driven through reference_resolved_textures.h. The guest textures are a stand in
// that asks the test (our TextureBindings, whose rules test_textures.cpp checks).
#pragma once
#include <cstdint>

#include "reference_resolved_textures.h"

namespace ref_views {

// What the stand in of GuestTextures asks: GetView (a view as a number, 0 for none), and the active binding's host
// swizzle and swizzled signs. `dimension` is the translator's FetchOpDimension (0 1D, 1 2D, 2 3D or stacked, 3 cube).
struct Guest {
  void* context = nullptr;
  uint64_t (*view)(void* context, uint32_t fetch_constant, uint32_t dimension, bool is_signed, bool* other) = nullptr;
  uint32_t (*host_swizzle)(void* context, uint32_t fetch_constant) = nullptr;
  uint8_t (*signs)(void* context, uint32_t fetch_constant) = nullptr;
};

// A new Textures over the registry of ref_resolved::reset (call that first) and the guest stand in.
void init(const Guest& guest);
// GuestTextures::UpdateTextureBindingsImpl: the bindings of the mask were computed again or reset.
void guest_changed(uint32_t mask);
// GuestTextures::BeginFrame's generation, then Textures::BeginFrame.
void begin_frame();

struct View {
  uint64_t view = 0;  // the pointer View returned
  uint32_t kind = 0;  // the Stats counter it counted in: 0 resolved, 1 guest, 2 placeholders, 3 other dimension
};
View view(uint32_t fetch_constant, const uint32_t words[6], uint32_t dimension, bool is_signed);
void host_swizzle(uint32_t fetch_constant, const uint32_t words[6], uint32_t& swizzle, uint8_t& signs);
bool is_resolved(uint32_t fetch_constant, const uint32_t words[6]);
// Resolved: false for null, else the texture's key.
bool resolved(const uint32_t words[6], ref_resolved::Key& key);
bool reads_packed(uint32_t fetch_constant, const uint32_t words[6]);
uint32_t take_packed_read();

// The views of the texture of a key (0 when none): its array or cube view, and its packed copy's view.
uint64_t texture_view(const ref_resolved::Key& key);
uint64_t packed_view(const ref_resolved::Key& key);
// The placeholders: 0 2D array, 1 3D, 2 cube, 3 the packed zero words.
uint64_t placeholder(uint32_t which);
// The texture's read_packed flag (false when there is none).
bool read_packed(const ref_resolved::Key& key);
// A depth resolve into the texture as ExecuteResolve does it for D64: when read_packed, its packed slice view is made
// and packed_written set. Returns whether it wrote the words.
bool write_packed(const ref_resolved::Key& key, uint32_t slice);

}  // namespace ref_views
