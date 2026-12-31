// The reference side of the test of the resolve registry (task T-0041): NativeXRenderer's own ResolvedTextures,
// HostTextureFormat, ResolvableFormat and ResolveGuestBytes, built by run.py from local/ (nxr_resolved_textures.cc
// and nxr_resolve_formats.cc), behind plain types so that the test needs none of their headers.
#pragma once
#include <cstdint>

namespace ref_resolved {

struct Key {
  uint32_t address, format, width, height, slices;
  bool cube, shadow;
};

// What the test compares of a texture. found false: a null pointer.
struct State {
  bool found = false;
  Key key{};
  uint32_t width = 0, height = 0, slices = 0, guest_width = 0, guest_height = 0, guest_format = 0, address = 0;
  uint32_t guest_bytes = 0;
  float scale_x = 0, scale_y = 0;
  bool cube = false, shadow = false, invalidated = false, watched = false;
  uint64_t last_resolve = 0, last_used = 0, last_resolve_frame = 0, recheck_frame = 0;
};

using Allocated = bool (*)(uint32_t first, uint32_t last);

void reset(float scale_x, float scale_y);
void set_shadow_scale(float scale_x, float scale_y);
// The guest memory the hashes read and the allocation the recheck asks for; `memory` nullptr: no watch.
void watch(const uint8_t* memory, uint64_t size, Allocated allocated);
// The memory's invalidation callback, as the SDK calls it: `exact` for an allocation, release, protection change or
// file read, else a CPU write.
void event(uint32_t start, uint32_t length, bool exact);
State get_or_create(const Key& key);
State find(const Key& key);
State find_newest(uint32_t address, int cube);  // 0 not cubes, 1 cubes, 2 any
// Touch, MarkUsed and the packed view of the texture Find gives for the key (false when none).
bool touch(const Key& key, uint32_t guest_bytes);
bool mark_used(const Key& key);
bool packed_view(const Key& key, uint32_t slice);
bool slice_view(const Key& key, uint32_t slice);
State vertex_source(uint32_t begin, uint32_t size);
void end_frame(uint64_t unused_frames, uint64_t keep_bytes, uint32_t& count, uint64_t& bytes);
uint64_t generation();
uint64_t bytes();
uint64_t count();
uint64_t frame();

uint32_t guest_bytes(uint32_t fetch0, uint32_t fetch5, uint32_t format, uint32_t width, uint32_t height,
                     uint32_t slices, bool cube);
bool resolvable(uint32_t format);
// nxr_resolve_formats.cc: HostTextureFormat through DiligentCore's TexFormatToVkFormat, as a VkFormat value.
uint32_t host_vk_format(uint32_t format);

}  // namespace ref_resolved
