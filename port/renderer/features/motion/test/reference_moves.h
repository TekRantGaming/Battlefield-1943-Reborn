// NativeXRenderer's DrawPath as far as its moves in the view need it (draw.h): run.py takes the functions' text from its
// draw.cpp into the build folder, and nxr_moves.cc builds them on this.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <utility>

#include <camera_vote.h>

namespace native_x_renderer {

struct GtaoProjection {
  float px = 0.0f, py = 0.0f, cx = 0.0f, cy = 0.0f, a = 0.0f, b = 0.0f;
  float near_plane() const;
  float far_plane() const;
  bool valid() const;
  static bool FromMatrix(const Mat4d& clip_from_position, GtaoProjection& out);
};

void RecordWeaponLayerMove(const float* move, float fov_degrees);
void RecordAttachedCameraMove(const float* position, const float* move, const float* placed);

struct Device {
  uint64_t frames_presented() const { return 0; }
};

class DrawPath {
 public:
  // `regs`: the register file, the vertex shader's float constants from `first` on; `mapped`: those it reads, packed.
  void MoveAttached(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, uint8_t* mapped);
  void MoveWeaponLayer(const uint32_t* regs, uint32_t first, const uint64_t* float_bitmap, uint8_t* mapped);

  uint64_t draw_vertex_shader_ = 0;
  uint64_t attached_seen_ = 0, attached_moved_ = 0;
  // Its D2104: whether a record is recent is asked again only for a newer record, or in another frame.
  uint64_t attached_records_seen_ = ~0ull, attached_checked_frame_ = ~0ull;
  bool attached_recent_ = false;
  Device* device_ = nullptr;
};

}  // namespace native_x_renderer
