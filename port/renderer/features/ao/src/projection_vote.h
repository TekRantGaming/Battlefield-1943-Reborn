// The vote for the scene's projection (DrawPath::Draw with SetProjectionVote, and TakeProjection; NativeXRenderer
// 0.4.8.12, MIT, Copyright (c) 2026 Gustavo Garcia): each depth writing draw of the main view offers the projection in
// its camera matrix, and the one most draws agree on is the scene's. The first person weapon has one of its own, so
// one draw is not enough.
//
// It runs for up to a few thousand draws a frame, so it is one pass over the matrix, where find_camera,
// projection_from_matrix and Projection's planes read it three times: the same sums in the same order and precision,
// so the same answer to the bit. game/test/test_hooks.cpp checks it against those.
//   - The shader's row comes from a table by the hash's low bits (matrices.inc is searched by halves otherwise).
//   - A draw with the matrix of the draw before it votes as that one did.
//   - The planes of what was voted for are kept.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <vector>

#include "../../game/matrices.h"

namespace bf::render::features::ao {

// matrix_registers(hash) without the search: open addressing by the hash's low bits (they are XXH3 hashes).
class MatrixIndex {
 public:
  constexpr MatrixIndex() {
    for (size_t i = 0; i < std::size(kMatrixTable); ++i) {
      size_t at = kMatrixTable[i].hash & kMask;
      while (slots_[at]) at = (at + 1) & kMask;
      slots_[at] = uint16_t(i + 1);
    }
  }
  constexpr const MatrixRegisters* find(uint64_t hash) const {
    for (size_t at = hash & kMask; slots_[at]; at = (at + 1) & kMask) {
      const MatrixRegisters& row = kMatrixTable[slots_[at] - 1];
      if (row.hash == hash) return &row;
    }
    return nullptr;
  }

 private:
  static constexpr size_t kSlots = 1024, kMask = kSlots - 1;
  static_assert(std::size(kMatrixTable) * 2 < kSlots);
  std::array<uint16_t, kSlots> slots_{};
};
inline constexpr MatrixIndex kMatrixIndex;

class ProjectionVote {
 public:
  // TakeProjection's list is full: no draw is offered any more.
  bool full() const { return entries_.size() >= 64; }
  // One draw: its vertex shader, the 256 float constants, those the shader reads, and its depth range. True when it
  // voted: its matrix holds a projection.
  bool offer(uint64_t vertex_hash, const float* file, const uint64_t (&bitmap)[4], float z_min, float z_max) {
    if (!file) return false;
    const MatrixRegisters* row = kMatrixIndex.find(vertex_hash);
    if (!row) return offer_unlisted(vertex_hash, file, bitmap, z_min, z_max);
    const uint32_t reg = row->camera;
    if (reg == kNoRegister || !reads(bitmap, reg)) return false;
    const float* matrix = file + size_t(reg) * 4;
    if (seen_ && std::memcmp(matrix, last_, sizeof(last_)) == 0) {
      if (last_entry_ < 0) return false;
      ++entries_[size_t(last_entry_)].count;
      return true;
    }
    std::memcpy(last_, matrix, sizeof(last_));
    seen_ = true;
    last_entry_ = -1;
    Projection p;
    float near_plane, far_plane;
    // The rows first, then the columns: the first that looks like a perspective is the matrix, whether or not its
    // projection is a usable one (find_camera).
    const Read read = read_matrix(last_, false, p, near_plane, far_plane);
    if (read == Read::kNo ? read_matrix(last_, true, p, near_plane, far_plane) != Read::kProjection
                          : read != Read::kProjection) {
      return false;
    }
    last_entry_ = int(count(p, near_plane, far_plane, z_min, z_max));
    return true;
  }
  // The projection most draws agreed on with its depth range, and the list cleared. False when fewer than 3 agreed.
  bool take(Projection& out, float& z_min, float& z_max) {
    uint32_t best = 0;
    for (const Entry& e : entries_) {
      if (e.count > best) best = e.count, out = e.projection, z_min = e.z_min, z_max = e.z_max;
    }
    entries_.clear();
    seen_ = false;
    return best >= 3;
  }

 private:
  struct Entry {
    Projection projection;
    float near_plane = 0.0f, far_plane = 0.0f, z_min = 0.0f, z_max = 0.0f;
    uint32_t count = 0;
  };
  enum class Read : uint8_t { kNo, kPerspective, kProjection };

  static bool reads(const uint64_t (&bitmap)[4], uint32_t reg) {
    for (uint32_t i = reg; i < reg + 4; ++i) {
      if (i > 255 || !((bitmap[i >> 6] >> (i & 63)) & 1)) return false;
    }
    return true;
  }

  // looks_like_perspective, matrix_at, projection_from_matrix and Projection::valid in one. kNo: no perspective;
  // kPerspective: one whose projection is refused.
  static Read read_matrix(const float (&v)[16], bool transposed, Projection& p, float& near_plane, float& far_plane) {
    const int across = transposed ? 4 : 1, down = transposed ? 1 : 4;
    auto at = [&](int r, int c) { return v[r * down + c * across]; };
    const float fzw = at(2, 0) * at(3, 0) + at(2, 1) * at(3, 1) + at(2, 2) * at(3, 2);
    const float fww = at(3, 0) * at(3, 0) + at(3, 1) * at(3, 1) + at(3, 2) * at(3, 2);
    if (std::isfinite(fzw) && std::isfinite(fww) && !(fzw > 0.7f * fww && fzw < 1.35f * fww)) return Read::kNo;
    const double x[3] = {at(0, 0), at(0, 1), at(0, 2)}, y[3] = {at(1, 0), at(1, 1), at(1, 2)};
    const double z[3] = {at(2, 0), at(2, 1), at(2, 2)}, w[3] = {at(3, 0), at(3, 1), at(3, 2)};
    auto dot = [](const double (&a)[3], const double (&b)[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const double ww = dot(w, w), xx = dot(x, x), yy = dot(y, y);
    if (!(ww > 1e-8) || !(xx > 1e-8) || !(yy > 1e-8)) return Read::kNo;
    const double k = dot(z, w) / ww;
    if (!(k > 0.8 && k < 1.25)) return Read::kNo;
    double residual = 0.0;
    for (int i = 0; i < 3; ++i) residual += (z[i] - k * w[i]) * (z[i] - k * w[i]);
    if (!(residual <= 0.0025 * ww)) return Read::kNo;
    const double cx = dot(x, w) / ww, cy = dot(y, w) / ww;
    const double px2 = xx / ww - cx * cx, py2 = yy / ww - cy * cy;
    if (!(px2 > 0.0) || !(py2 > 0.0)) return Read::kPerspective;
    p.px = float(std::sqrt(px2)), p.py = float(std::sqrt(py2));
    p.cx = float(cx), p.cy = float(cy);
    p.a = float(k), p.b = float(double(at(2, 3)) - k * double(at(3, 3)));
    // Projection's planes: the depths where z / w is 0 and 1.
    constexpr float kInfinity = std::numeric_limits<float>::infinity();
    float w0 = p.a != 0.0f ? -p.b / p.a : kInfinity, w1 = p.a != 1.0f ? p.b / (1.0f - p.a) : kInfinity;
    if (!(w0 > 0.0f)) w0 = kInfinity;
    if (!(w1 > 0.0f)) w1 = kInfinity;
    near_plane = std::min(w0, w1), far_plane = std::max(w0, w1);
    if (!std::isfinite(near_plane)) near_plane = 0.0f;
    if (!std::isfinite(far_plane)) far_plane = 0.0f;
    const bool valid = p.px > 0.0f && p.py > 0.0f && std::isfinite(p.px) && std::isfinite(p.py) &&
                       std::isfinite(p.a) && std::isfinite(p.b) && p.b != 0.0f && near_plane > 0.0f;
    return valid ? Read::kProjection : Read::kPerspective;
  }

  // The entry within 1% of the larger in px, py and both planes, or a new one.
  size_t count(const Projection& p, float near_plane, float far_plane, float z_min, float z_max) {
    auto close = [](float a, float b) { return std::abs(a - b) <= 0.01f * std::max(std::abs(a), std::abs(b)); };
    for (size_t i = 0; i < entries_.size(); ++i) {
      Entry& e = entries_[i];
      if (close(e.projection.px, p.px) && close(e.projection.py, p.py) && close(e.near_plane, near_plane) &&
          close(e.far_plane, far_plane)) {
        ++e.count;
        return i;
      }
    }
    entries_.push_back({p, near_plane, far_plane, z_min, z_max, 1});
    return entries_.size() - 1;
  }

  // A shader the table does not list: its constants are searched for a perspective.
  bool offer_unlisted(uint64_t vertex_hash, const float* file, const uint64_t (&bitmap)[4], float z_min, float z_max) {
    uint32_t reg = 0;
    bool transposed = false;
    if (!find_camera(vertex_hash, file, bitmap, scratch_, reg, transposed)) return false;
    float values[16];
    std::memcpy(values, file + size_t(reg) * 4, sizeof(values));
    Projection p;
    float near_plane, far_plane;
    if (read_matrix(values, transposed, p, near_plane, far_plane) != Read::kProjection) return false;
    count(p, near_plane, far_plane, z_min, z_max);
    return true;
  }

  std::vector<Entry> entries_;
  float last_[16] = {};    // the matrix of the last listed draw
  bool seen_ = false;      // there is one since the last take
  int last_entry_ = -1;    // what it voted for; below 0: nothing
  VertexConstants scratch_;
};

}  // namespace bf::render::features::ao
