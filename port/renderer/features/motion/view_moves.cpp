// What is moved in the view after the game has placed it (view_moves.h).
#include "view_moves.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bf::render::features::motion {

namespace {

const uint8_t* bytes(const float* file) { return reinterpret_cast<const uint8_t*>(file); }

// A matrix back in the way its four registers held it.
void put_rows(const Mat4d& m, bool transposed, float (&out)[16]) {
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) out[transposed ? c * 4 + r : r * 4 + c] = float(m[r * 4 + c]);
  }
}

bool reads(const uint64_t (&float_bitmap)[4], uint32_t first, uint32_t count) {
  for (uint32_t i = first; i < first + count; ++i) {
    if (i > 255 || !((float_bitmap[i >> 6] >> (i & 63)) & 1)) return false;
  }
  return true;
}

// The eye in the space a camera matrix takes: where clip x, y and w are 0. False: no such place.
bool eye_of(const Mat4d& a, double (&eye)[3]) {
  const double m3[3][3] = {{a[0], a[1], a[2]}, {a[4], a[5], a[6]}, {a[12], a[13], a[14]}};
  const double right[3] = {-a[3], -a[7], -a[15]};
  const double det = m3[0][0] * (m3[1][1] * m3[2][2] - m3[1][2] * m3[2][1]) -
                     m3[0][1] * (m3[1][0] * m3[2][2] - m3[1][2] * m3[2][0]) +
                     m3[0][2] * (m3[1][0] * m3[2][1] - m3[1][1] * m3[2][0]);
  if (std::abs(det) < 1e-12) return false;
  for (int c = 0; c < 3; ++c) {
    double m[3][3];
    for (int r = 0; r < 3; ++r) {
      for (int k = 0; k < 3; ++k) m[r][k] = k == c ? right[r] : m3[r][k];
    }
    eye[c] = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
              m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0])) /
             det;
  }
  return true;
}

constexpr double kAtCamera = 0.005;       // metres between the eye and a recorded camera
constexpr double kPlacedWithin = 0.5;     // between a model's origin and the camera it was placed from, in its own units
constexpr double kNearEye = 25.0;         // of a model's origin to the eye, in its own units

}  // namespace

void ViewMoves::set_weapon(const double* move, float py) {
  weapon_on_ = move != nullptr;
  if (!move) return;
  std::memcpy(weapon_.data(), move, sizeof(weapon_));
  weapon_py_ = py;
}

void ViewMoves::add_camera(const float (&position)[3], const float (&placed)[3], const double (&move)[16]) {
  if (cameras_ == records_.size()) return;
  Camera& c = records_[cameras_];
  std::memcpy(c.position, position, sizeof(c.position));
  std::memcpy(c.placed, placed, sizeof(c.placed));
  std::memcpy(c.move.data(), move, sizeof(move));
  for (int i = 0; i < 3; ++i) {
    low_[i] = cameras_ ? std::min(low_[i], placed[i]) : placed[i];
    high_[i] = cameras_ ? std::max(high_[i], placed[i]) : placed[i];
  }
  ++cameras_;
}

const MatrixRegisters* ViewMoves::row_of(uint64_t vertex_hash) {
  Known& known = known_[size_t(vertex_hash ^ (vertex_hash >> 32)) % known_.size()];
  if (known.hash != vertex_hash) known = {vertex_hash, matrix_registers(vertex_hash)};
  return known.row;
}

// MoveWeaponLayer. clip = P x view, with clip w = view z: P and its inverse come from the projection's terms, and the
// draw's matrix becomes P x move x P^-1 x itself.
bool ViewMoves::move_weapon(const MatrixRegisters* row, const float* file, const uint64_t (&float_bitmap)[4],
                            MovedDraw& out) {
  uint32_t reg = 0;
  bool transposed = false;
  if (!find_camera(row, file, float_bitmap, scratch_, reg, transposed)) return false;
  const Mat4d camera = matrix_at(bytes(file), reg, transposed);
  Projection p;
  if (!projection_from_matrix(camera, p)) return false;
  // The weapon's view is told by its field of view. The world's camera has planes as near as the weapon's.
  const float near_plane = p.near_plane();
  if (!(std::abs(p.py - weapon_py_) <= 0.01f * weapon_py_) || !(near_plane > 0.0f && near_plane < 1.0f) ||
      std::abs(p.b) < 1e-9f) {
    return false;
  }
  const double px = p.px, py = p.py, cx = p.cx, cy = p.cy, a = p.a, b = p.b;
  const Mat4d projection = {px, 0, cx, 0, 0, py, cy, 0, 0, 0, a, b, 0, 0, 1, 0};
  const Mat4d inverse = {1 / px, 0, 0, -cx / px, 0, 1 / py, 0, -cy / py, 0, 0, 0, 1, 0, 0, 1 / b, -a / b};
  put_rows(multiply(multiply(multiply(projection, weapon_), inverse), camera), transposed, out.camera_rows);
  out.camera = uint8_t(reg);
  return true;
}

// Whether three rows can be the world matrix of a model that has a recorded camera near its origin, looked at alone: by
// row, that camera is no further from the row's fourth value than half the row's length. It costs next to nothing and
// refuses none that move_model takes (the slack is for the rounding).
bool ViewMoves::may_hold_camera(const float* rows) const {
  constexpr float kHalf = float(kPlacedWithin * kPlacedWithin) * 1.04f;
  for (int i = 0; i < 3; ++i) {
    const float* r = rows + 4 * i;
    const float off = std::max(low_[i] - r[3], r[3] - high_[i]);
    if (off > 0.0f && off * off > kHalf * (r[0] * r[0] + r[1] * r[1] + r[2] * r[2]) + 1e-4f) return false;
  }
  return true;
}

// The second half of MoveAttached: `rows` are three rows of world = W x position, `eye` the eye in the model's space.
bool ViewMoves::move_model(const Mat4d& camera, const double (&eye)[3], const float* rows, Mat4d& new_camera,
                           Mat4d& new_world) const {
  float r[3][4];
  std::memcpy(r, rows, sizeof(r));
  double at[3];
  for (int i = 0; i < 3; ++i) at[i] = r[i][0] * eye[0] + r[i][1] * eye[1] + r[i][2] * eye[2] + r[i][3];
  const auto distance = [&](const Camera& c) {
    double sum = 0;
    for (int i = 0; i < 3; ++i) sum += (at[i] - c.position[i]) * (at[i] - c.position[i]);
    return sum;
  };
  const Camera* const end = records_.data() + cameras_;
  if (std::none_of(records_.data(), end, [&](const Camera& c) { return distance(c) <= kAtCamera * kAtCamera; })) {
    return false;
  }
  double length[3];
  for (int i = 0; i < 3; ++i) {
    length[i] = std::sqrt(double(r[i][0]) * r[i][0] + double(r[i][1]) * r[i][1] + double(r[i][2]) * r[i][2]);
    if (!(length[i] > 0.01 && length[i] < 100.0)) return false;
  }
  const auto dot = [&](int i, int j) {
    return (double(r[i][0]) * r[j][0] + double(r[i][1]) * r[j][1] + double(r[i][2]) * r[j][2]) / (length[i] * length[j]);
  };
  if (std::abs(dot(0, 1)) > 0.05 || std::abs(dot(0, 2)) > 0.05 || std::abs(dot(1, 2)) > 0.05) return false;
  const Mat4d world = {r[0][0], r[0][1], r[0][2], r[0][3], r[1][0], r[1][1], r[1][2], r[1][3],
                       r[2][0], r[2][1], r[2][2], r[2][3], 0.0,     0.0,     0.0,     1.0};
  Mat4d inverse;
  if (!invert(world, inverse)) return false;
  double best = kAtCamera * kAtCamera;
  const Camera* found = nullptr;
  for (const Camera* c = records_.data(); c != end; ++c) {
    const double d = distance(*c);
    if (d > best) continue;
    double off = 0;
    for (int i = 0; i < 3; ++i) {
      const double v = inverse[i * 4] * c->placed[0] + inverse[i * 4 + 1] * c->placed[1] +
                       inverse[i * 4 + 2] * c->placed[2] + inverse[i * 4 + 3];
      off += v * v;
    }
    if (off <= kPlacedWithin * kPlacedWithin) best = d, found = c;
  }
  if (!found) return false;
  new_world = multiply(found->move, world);
  new_camera = multiply(multiply(camera, inverse), new_world);
  return true;
}

// MoveAttached. NativeXRenderer tries every three registers in a row as the world matrix. A shader of the table names
// it, so only that one is tried: no other of the game's puts the eye at a camera. With a camera matrix that is the
// view's alone (kind 2) the eye is in the world's space, where no model has its origin at it.
bool ViewMoves::move_at_eye(const MatrixRegisters* row, const float* file, const uint64_t (&float_bitmap)[4],
                            MovedDraw& out) {
  const bool named = row && row->world != kNoRegister;
  if (row && row->kind != 1) return false;
  if (named && !(reads(float_bitmap, row->world, 3) && may_hold_camera(file + size_t(row->world) * 4))) return false;
  uint32_t reg = 0;
  bool transposed = false;
  if (!find_camera(row, file, float_bitmap, scratch_, reg, transposed)) return false;
  const Mat4d camera = matrix_at(bytes(file), reg, transposed);
  Projection p;
  if (!projection_from_matrix(camera, p) || !(p.near_plane() > 0.0f) || p.near_plane() >= 0.5f) return false;
  double eye[3];
  if (!eye_of(camera, eye)) return false;
  if (eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2] > kNearEye * kNearEye) return false;
  const auto move = [&](uint32_t world) {
    Mat4d new_camera, new_world;
    if (!move_model(camera, eye, file + size_t(world) * 4, new_camera, new_world)) return false;
    put_rows(new_camera, transposed, out.camera_rows);
    for (int i = 0; i < 12; ++i) out.world_rows[i] = float(new_world[i]);
    out.camera = uint8_t(reg);
    out.world = uint8_t(world);
    return true;
  };
  if (named) return move(row->world);
  // The first three of the registers it reads, beside the camera matrix, that are such a world matrix.
  for (uint32_t i = 0; i < 254; ++i) {
    if (!((float_bitmap[i >> 6] >> (i & 63)) & 1) || (i + 2 >= reg && i <= reg + 3)) continue;
    if (reads(float_bitmap, i, 3) && move(i)) return true;
  }
  return false;
}

bool ViewMoves::look(uint64_t vertex_hash, const float* file, const uint64_t (&float_bitmap)[4], MovedDraw& out) {
  out.camera = out.world = kNoRegister;
  if (!file || !any()) return false;
  const MatrixRegisters* const row = row_of(vertex_hash);
  bool moved = cameras_ && move_at_eye(row, file, float_bitmap, out);
  // Both begin with the game's own matrix, and the weapon's is put in last.
  if (weapon_on_) moved |= move_weapon(row, file, float_bitmap, out);
  return moved;
}

}  // namespace bf::render::features::motion
