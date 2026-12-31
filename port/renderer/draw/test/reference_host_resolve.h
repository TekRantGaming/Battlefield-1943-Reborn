// The meeting point of test_host_resolve.cpp (ours) and nxr_host_resolve.cc (NativeXRenderer's ExecuteResolve and
// ResolveClears, taken from local/reborn by run.py): plain values only, so neither side sees the other's types.
#pragma once
#include <cstdint>

namespace reference {

struct Rect {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
};

struct ResolveIn {
  // The call (NativeXRenderer's Command).
  uint32_t flags = 0, level = 0, slice = 0;
  bool has_texture = false, has_source_rect = false, has_dest_point = false, has_color = false;
  int32_t source_rect[4] = {};
  int32_t dest_point[2] = {};
  uint32_t fetch[6] = {};
  uint32_t dest_info = 0;
  // The source surface.
  uint32_t surface_width = 0, surface_height = 0, surface_format = 0;
  bool surface_depth = false;
  // Its host target.
  bool has_source = false;
  uint32_t source_guest_width = 0, source_guest_height = 0, source_width = 0, source_height = 0;
  float source_scale_x = 1.0f, source_scale_y = 1.0f;
  bool source_depth = false, source_reduced = false, source_shadow = false, source_float24 = false;
  bool source_stencil = false;
  // The host target of the depth surface bound (flag 0x200).
  bool has_depth = false, depth_is_depth = false;
  // What the registry gives for the destination.
  bool texture_view = false;  // a render target view of the slice
  uint32_t texture_guest_width = 0, texture_guest_height = 0, texture_width = 0, texture_height = 0;
  float texture_scale_x = 1.0f, texture_scale_y = 1.0f;
  bool texture_read_packed = false, texture_packed_view = false;
  bool fixed16 = true;  // Fixed16Range
};

struct Copy {
  int kind = 0;  // NativeXRenderer's Blitter::Source
  bool packed = false;  // into the packed copy
  Rect from, to;
  bool swap = false, float_7e3 = false, fixed16 = false, float24 = false;
  float scale = 1.0f;
};

struct Clear {
  bool color = false;   // else depth and stencil
  bool source = false;  // the source target, else the depth target
  Rect rect;
};

struct ResolveOut {
  bool skipped = false;
  bool asked = false;  // GetOrCreate was called
  uint32_t address = 0, format = 0, width = 0, height = 0, slices = 0, slice = 0;
  bool cube = false, shadow = false;
  int copies = 0;
  Copy copy[2];
  bool touched = false, packed_written = false;
  bool layout = false;  // D155's layout was set
  uint32_t layout_address = 0, layout_width = 0, layout_height = 0, layout_pitch = 0, layout_format = 0;
  uint32_t layout_endian = 0, layout_slice = 0;
  bool layout_tiled = false;
  float layout_scale_x = 0.0f, layout_scale_y = 0.0f;
  int clears = 0;
  Clear clear[2];
};

void nxr_execute_resolve(const ResolveIn& in, ResolveOut& out);

}  // namespace reference
