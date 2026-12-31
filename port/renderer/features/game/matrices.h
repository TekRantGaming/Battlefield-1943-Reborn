// Where the vertex shaders of the game keep their matrices (docs/r2d/core.md H13), as NativeXRenderer 0.4.8.12 knows
// it (camera_vote.cpp, its D310; MIT, Copyright (c) 2026 Gustavo Garcia).
//
// The game names its matrices in its shaders' constant tables, so a shader of the table is not guessed: its camera
// matrix is at the register the table says, or it has none. A shader the table does not list is searched for four
// registers in a row that hold a perspective (frame.h find_perspective).
//
// Host C++20, no Vulkan. All of it in this header, so that a build that has frame.cpp needs no other source. test/
// checks it against NativeXRenderer's own text.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>

#include "frame.h"

namespace bf::render::features {

constexpr uint8_t kNoRegister = 255;

struct MatrixRegisters {
  uint64_t hash = 0;            // of the vertex shader's microcode
  uint8_t camera = kNoRegister;  // the first of the camera matrix's four float constants
  uint8_t kind = 0;              // 1 world, view and projection in one; 2 view and projection; 0 none
  uint8_t world = kNoRegister;   // the first of the world matrix's three (rows)
  uint8_t bones = kNoRegister;   // the first of the bones'
};

// The table, sorted by hash.
inline constexpr MatrixRegisters kMatrixTable[] = {
#include "matrices.inc"
};

constexpr bool matrix_table_sorted() {
  for (size_t i = 1; i < std::size(kMatrixTable); ++i) {
    if (!(kMatrixTable[i - 1].hash < kMatrixTable[i].hash)) return false;
  }
  return true;
}
static_assert(matrix_table_sorted(), "matrices.inc is sorted by hash");

// The table's row of a vertex shader (NativeXRenderer's ListedMatrices), null when it is not listed.
inline const MatrixRegisters* matrix_registers(uint64_t vertex_hash) {
  const MatrixRegisters* const end = std::end(kMatrixTable);
  const MatrixRegisters* row =
      std::lower_bound(std::begin(kMatrixTable), end, vertex_hash,
                       [](const MatrixRegisters& a, uint64_t hash) { return a.hash < hash; });
  return row != end && row->hash == vertex_hash ? row : nullptr;
}

// The camera matrix of a draw (FindCameraMatrix): the first of its four registers in the vertex shader's float
// constants, and whether they hold its columns. `file` is the 256 vec4, `float_bitmap` those the shader reads. False
// when the shader names none, does not read all four, or they hold no perspective (a shadow map's view). `scratch` is
// used for a shader the table does not list. matrix_at(file, reg, transposed) (frame.h) reads the matrix.
// `row` is the table's row of the shader, null when it has none.
inline bool find_camera(const MatrixRegisters* row, const float* file, const uint64_t (&float_bitmap)[4],
                        VertexConstants& scratch, uint32_t& reg, bool& transposed) {
  if (!file) return false;
  if (row) {
    if (row->camera == kNoRegister) return false;
    for (uint32_t i = row->camera; i < uint32_t(row->camera) + 4; ++i) {
      if (i > 255 || !((float_bitmap[i >> 6] >> (i & 63)) & 1)) return false;
    }
    const auto* bytes = reinterpret_cast<const uint8_t*>(file + size_t(row->camera) * 4);
    for (bool columns : {false, true}) {
      if (looks_like_perspective(bytes, columns)) {
        reg = row->camera;
        transposed = columns;
        return true;
      }
    }
    return false;
  }
  pack_vertex_constants(file, float_bitmap, scratch);
  uint32_t index = 0;
  if (!find_perspective(scratch.values.data(), scratch.registers.data(), uint32_t(scratch.registers.size()), index,
                        transposed)) {
    return false;
  }
  reg = scratch.registers[index];
  return true;
}
inline bool find_camera(uint64_t vertex_hash, const float* file, const uint64_t (&float_bitmap)[4],
                        VertexConstants& scratch, uint32_t& reg, bool& transposed) {
  return find_camera(matrix_registers(vertex_hash), file, float_bitmap, scratch, reg, transposed);
}

// clip = m x position for the rows a matrix's registers hold. The product a x b (Mat4dMultiply).
inline Mat4d multiply(const Mat4d& a, const Mat4d& b) {
  Mat4d out{};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      double sum = 0.0;
      for (int k = 0; k < 4; ++k) sum += a[r * 4 + k] * b[k * 4 + c];
      out[r * 4 + c] = sum;
    }
  }
  return out;
}

// The inverse (Mat4dInvert: Gauss and Jordan with the largest pivot of each column); false when there is none.
inline bool invert(const Mat4d& m, Mat4d& out) {
  double a[4][8];
  double scale = 0.0;
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      a[r][c] = m[r * 4 + c];
      a[r][c + 4] = r == c ? 1.0 : 0.0;
      scale = std::max(scale, std::abs(m[r * 4 + c]));
    }
  }
  if (!(scale > 0.0)) return false;
  for (int c = 0; c < 4; ++c) {
    int pivot = c;
    for (int r = c + 1; r < 4; ++r) {
      if (std::abs(a[r][c]) > std::abs(a[pivot][c])) pivot = r;
    }
    if (!(std::abs(a[pivot][c]) > 1e-12 * scale)) return false;
    if (pivot != c) std::swap(a[pivot], a[c]);
    const double inverse = 1.0 / a[c][c];
    for (int k = 0; k < 8; ++k) a[c][k] *= inverse;
    for (int r = 0; r < 4; ++r) {
      if (r == c) continue;
      const double factor = a[r][c];
      for (int k = 0; k < 8; ++k) a[r][k] -= factor * a[c][k];
    }
  }
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r][c + 4];
  }
  return true;
}

}  // namespace bf::render::features
