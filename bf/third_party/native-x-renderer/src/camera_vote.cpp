// NativeXRenderer - see camera_vote.h.

#include "camera_vote.h"

#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <utility>

namespace native_x_renderer {

namespace {

// Clip z and w rows almost parallel (King Kong Recompiled's LooksLikePerspectiveRows): the x, y and w rows not zero,
// z = k w with 0.8 < k < 1.25 over the position's x, y and z, within 5 % of w's length.
bool LooksLikePerspective(const uint8_t* constants, bool transposed) {
  float v[16];
  std::memcpy(v, constants, sizeof(v));
  auto at = [&](int r, int c) { return transposed ? v[c * 4 + r] : v[r * 4 + c]; };
  const float fzw = at(2, 0) * at(3, 0) + at(2, 1) * at(3, 1) + at(2, 2) * at(3, 2);
  const float fww = at(3, 0) * at(3, 0) + at(3, 1) * at(3, 1) + at(3, 2) * at(3, 2);
  if (std::isfinite(fzw) && std::isfinite(fww) && !(fzw > 0.7f * fww && fzw < 1.35f * fww)) return false;
  double rows[4][3];
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 3; ++c) rows[r][c] = transposed ? v[c * 4 + r] : v[r * 4 + c];
  }
  auto dot3 = [](const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  const double* x = rows[0];
  const double* y = rows[1];
  const double* z = rows[2];
  const double* w = rows[3];
  const double ww = dot3(w, w);
  if (!(ww > 1e-8) || !(dot3(x, x) > 1e-8) || !(dot3(y, y) > 1e-8)) return false;
  const double k = dot3(z, w) / ww;
  if (!(k > 0.8 && k < 1.25)) return false;
  double residual = 0.0;
  for (int i = 0; i < 3; ++i) residual += (z[i] - k * w[i]) * (z[i] - k * w[i]);
  return residual <= 0.0025 * ww;
}

bool Close(const Mat4d& a, const Mat4d& b) {
  double scale = 0.0;
  for (int i = 0; i < 16; ++i) scale = std::max(scale, std::max(std::abs(a[i]), std::abs(b[i])));
  if (scale == 0.0) return true;
  for (int i = 0; i < 16; ++i) {
    if (std::abs(a[i] - b[i]) > CameraVote::kTolerance * scale) return false;
  }
  return true;
}

// D310: where each of Battlefield 1943's vertex shaders keeps its camera matrix (tools/matrix_constants.py).
struct MatrixRegisters {
  uint64_t hash;
  uint8_t camera;  // the first of its four registers; 255 none
  uint8_t kind;    // 1 worldViewProjMatrix, 2 viewProjMatrix, 0 none
  uint8_t world;   // worldMatrix's first register (three), 255 none
  uint8_t bones;   // boneMatrices' first register, 255 none
};
constexpr MatrixRegisters kMatrixRegisters[] = {
#include "bf_matrices.inc"
};

// 0 the table off (NXR_MATRIX_TABLE=0), 1 on, 2 on and checked against the guess (NXR_MATRIX_TABLE_CHECK=1).
int MatrixTableMode() {
  static const int mode = [] {
    const char* off = std::getenv("NXR_MATRIX_TABLE");
    if (off && off[0] == '0') return 0;
    const char* check = std::getenv("NXR_MATRIX_TABLE_CHECK");
    return check && check[0] && check[0] != '0' ? 2 : 1;
  }();
  return mode;
}

const MatrixRegisters* MatrixRow(uint64_t hash) {
  const MatrixRegisters* end = std::end(kMatrixRegisters);
  const MatrixRegisters* r = std::lower_bound(std::begin(kMatrixRegisters), end, hash,
                                              [](const MatrixRegisters& a, uint64_t h) { return a.hash < h; });
  return r != end && r->hash == hash ? r : nullptr;
}

// The named matrix among `registers`: its four registers in a row, holding a perspective one way or the other.
bool NamedMatrixAt(const MatrixRegisters& row, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                   uint32_t& index, bool& layout_transposed) {
  if (row.camera == 255) return false;
  for (uint32_t i = 0; i + 4 <= count; ++i) {
    if (registers[i] != row.camera) continue;
    if (registers[i + 3] != row.camera + 3) return false;
    for (bool transposed : {false, true}) {
      if (LooksLikePerspective(constants + size_t(i) * 16, transposed)) {
        index = i;
        layout_transposed = transposed;
        return true;
      }
    }
    return false;
  }
  return false;
}

// NXR_MATRIX_TABLE_CHECK: how the table's answers compared with the guess's, logged every 10 s, and the first 32
// shaders on which they differed.
struct MatrixCheck {
  std::atomic<uint64_t> same{0}, differ{0}, table_only{0}, guess_only{0}, neither{0}, unlisted{0};
  std::atomic<int64_t> said_ns{0};
  std::mutex mutex;
  std::set<std::tuple<uint64_t, int, int>> differed;
};
MatrixCheck g_matrix_check;

void CheckMatrix(uint64_t vertex_shader, const MatrixRegisters* row, bool named, uint32_t named_index,
                 const uint8_t* constants, const uint8_t* registers, uint32_t count) {
  MatrixCheck& c = g_matrix_check;
  uint32_t guess_index = 0;
  bool guess_transposed = false;
  const bool guessed = CameraVote::FindMatrix(constants, registers, count, guess_index, guess_transposed);
  if (!row) {
    ++c.unlisted;
  } else if (named && guessed) {
    if (named_index == guess_index) {
      ++c.same;
    } else {
      ++c.differ;
      std::lock_guard<std::mutex> lock(c.mutex);
      if (c.differed.size() < 32 &&
          c.differed.insert({vertex_shader, registers[named_index], registers[guess_index]}).second) {
        REXLOG_INFO("[native_x_renderer] matrix table (D310): vertex shader {:016X} names c{} ({}), the guess took c{}",
                    vertex_shader, registers[named_index], row->kind == 1 ? "worldViewProjMatrix" : "viewProjMatrix",
                    registers[guess_index]);
      }
    }
  } else if (named) {
    ++c.table_only;
  } else if (guessed) {
    ++c.guess_only;
    std::lock_guard<std::mutex> lock(c.mutex);
    if (c.differed.size() < 48 && c.differed.insert({vertex_shader, row->camera, registers[guess_index]}).second) {
      // The four registers from `at` (an index into `registers`), as stored.
      auto block = [&](uint32_t at) {
        std::string s;
        for (uint32_t k = at; k < at + 4 && k < count; ++k) {
          float f[4];
          std::memcpy(f, constants + size_t(k) * 16, sizeof(f));
          s += fmt::format(" c{}=({:.3f} {:.3f} {:.3f} {:.3f})", registers[k], f[0], f[1], f[2], f[3]);
        }
        return s;
      };
      uint32_t named_at = count;
      for (uint32_t k = 0; k < count; ++k)
        if (registers[k] == row->camera) named_at = k;
      REXLOG_INFO("[native_x_renderer] matrix table (D310): vertex shader {:016X} names {}, the guess took c{} ({} "
                  "registers from c{});{} | guess:{}",
                  vertex_shader, row->camera == 255 ? std::string("none") : fmt::format("c{} (not a perspective here)", row->camera),
                  registers[guess_index], count, count ? registers[0] : 0, named_at < count ? block(named_at) : std::string(" (absent)"),
                  block(guess_index));
    }
  } else {
    ++c.neither;
  }
  const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t said = c.said_ns.load(std::memory_order_relaxed);
  if (now - said >= 10'000'000'000 && c.said_ns.compare_exchange_strong(said, now)) {
    REXLOG_INFO("[native_x_renderer] matrix table (D310): since the last line, listed shaders: {} the same register as "
                "the guess, {} another, {} only the table found one, {} only the guess, {} neither; {} looks at "
                "shaders the table does not list (left to the guess)",
                c.same.exchange(0), c.differ.exchange(0), c.table_only.exchange(0), c.guess_only.exchange(0),
                c.neither.exchange(0), c.unlisted.exchange(0));
  }
}

}  // namespace

bool CameraVote::NamedCameraRegister(uint64_t vertex_shader, uint8_t& reg, uint8_t& kind) {
  if (!MatrixTableMode()) return false;
  const MatrixRegisters* row = MatrixRow(vertex_shader);
  if (!row) return false;
  reg = row->camera;
  kind = row->kind;
  return true;
}

bool CameraVote::ListedMatrices(uint64_t vertex_shader, uint8_t& camera, uint8_t& kind, uint8_t& world,
                                uint8_t& bones) {
  const MatrixRegisters* row = MatrixRow(vertex_shader);
  if (!row) return false;
  camera = row->camera, kind = row->kind, world = row->world, bones = row->bones;
  return true;
}

bool CameraVote::FindCameraMatrix(uint64_t vertex_shader, const uint8_t* constants, const uint8_t* registers,
                                  uint32_t count, uint32_t& index, bool& layout_transposed) {
  const int mode = MatrixTableMode();
  if (!mode) return FindMatrix(constants, registers, count, index, layout_transposed);
  const MatrixRegisters* row = MatrixRow(vertex_shader);
  if (!row) {
    if (mode == 2) CheckMatrix(vertex_shader, nullptr, false, 0, constants, registers, count);
    return FindMatrix(constants, registers, count, index, layout_transposed);
  }
  const bool named = NamedMatrixAt(*row, constants, registers, count, index, layout_transposed);
  if (mode == 2) CheckMatrix(vertex_shader, row, named, index, constants, registers, count);
  return named;
}

Mat4d Mat4dMultiply(const Mat4d& a, const Mat4d& b) {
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

bool Mat4dInvert(const Mat4d& m, Mat4d& out) {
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
    double inverse = 1.0 / a[c][c];
    for (int k = 0; k < 8; ++k) a[c][k] *= inverse;
    for (int r = 0; r < 4; ++r) {
      if (r == c) continue;
      double factor = a[r][c];
      for (int k = 0; k < 8; ++k) a[r][k] -= factor * a[c][k];
    }
  }
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) out[r * 4 + c] = a[r][c + 4];
  }
  return true;
}

Mat4d CameraVote::MatrixAt(const uint8_t* constants, uint32_t index, bool layout_transposed) {
  float values[16];
  std::memcpy(values, constants + size_t(index) * 16, sizeof(values));
  Mat4d m;
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) m[r * 4 + c] = layout_transposed ? values[c * 4 + r] : values[r * 4 + c];
  }
  return m;
}

bool CameraVote::FindMatrix(const uint8_t* constants, const uint8_t* registers, uint32_t count, uint32_t& index,
                            bool& layout_transposed) {
  for (uint32_t i = 0; i + 4 <= count; ++i) {
    if (registers[i + 3] != registers[i] + 3) continue;  // four consecutive registers
    for (bool transposed : {false, true}) {
      if (LooksLikePerspective(constants + size_t(i) * 16, transposed)) {
        index = i;
        layout_transposed = transposed;
        return true;
      }
    }
  }
  return false;
}

bool CameraVote::FindMatrixHinted(const uint8_t* constants, const uint8_t* registers, uint32_t count, uint32_t hint,
                                  uint32_t& index, bool& layout_transposed) {
  if (hint != UINT32_MAX) {
    const uint32_t i = hint >> 1;
    const bool transposed = (hint & 1) != 0;
    if (i + 4 <= count && registers[i + 3] == registers[i] + 3 &&
        LooksLikePerspective(constants + size_t(i) * 16, transposed)) {
      index = i;
      layout_transposed = transposed;
      return true;
    }
  }
  return FindMatrix(constants, registers, count, index, layout_transposed);
}

void CameraVote::Begin() {
  candidates_.clear();
  offers_ = 0;
  last_valid_ = false;
}

const Mat4d* CameraVote::Offer(const Mat4d& current, const Mat4d& previous) {
  if (last_valid_ && current == last_current_ && previous == last_previous_) {
    if (!last_counted_) return nullptr;
    ++offers_;
    if (last_candidate_ >= 0) {
      Candidate& candidate = candidates_[size_t(last_candidate_)];
      ++candidate.votes;
      for (int i = 0; i < 16; ++i) candidate.sum[i] += last_r_[i];
    }
    return &last_r_;
  }
  last_valid_ = true;
  last_current_ = current;
  last_previous_ = previous;
  last_counted_ = false;
  last_candidate_ = -1;
  Mat4d inverse;
  if (!Mat4dInvert(current, inverse)) return nullptr;
  Mat4d r = Mat4dMultiply(previous, inverse);
  // D833: this draw's projection's a and b (GtaoProjection::FromMatrix's, in double: b is a small difference of large
  // translations). Its far plane beyond 20 m: the world's; else, with the world's known and the two apart, the
  // reprojection taken into the world's clip space: C r C^-1, C the world's z row from this one's (x, y and w are
  // the same in both). Its z row then made from its w row and the point's homogeneous 1, which a rigid motion keeps
  // (the conversion multiplies this row's rounding by b's ratio, about 500).
  {
    const double* z = current.data() + 8;
    const double* w = current.data() + 12;
    const double ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
    const double a = ww > 1e-12 ? (z[0] * w[0] + z[1] * w[1] + z[2] * w[2]) / ww : 0.0;
    const double b = z[3] - a * w[3];
    const double far_plane = std::abs(1.0 - a) > 1e-9 ? b / (1.0 - a) : 0.0;
    if (a > 0.8 && a < 1.25 && std::abs(b) > 1e-9) {
      if (far_plane > 20.0) {
        world_known_ = true, world_a_ = a, world_b_ = b;
      } else if (world_known_ && std::abs(b - world_b_) > 0.01 * std::abs(world_b_)) {
        const double ratio = world_b_ / b, offset = world_a_ - a * ratio;
        // The source's scale (its homogeneous 1 after the motion: 1 for exact matrices).
        const double s = r[10] - a * r[14];
        Mat4d c = r;
        for (int row = 0; row < 4; ++row) {  // r C^-1: column 2 scaled by 1 / ratio, column 3 less its offset
          const double col2 = r[row * 4 + 2];
          c[row * 4 + 2] = col2 / ratio;
          c[row * 4 + 3] = r[row * 4 + 3] - col2 * offset / ratio;
        }
        for (int col = 0; col < 4; ++col) c[8 + col] = world_a_ * c[12 + col];  // C (r C^-1): z row rebuilt
        c[10] += s;
        c[11] -= s * world_a_;
        r = c;
      }
    }
  }
  // The homogeneous scale kept at r[15] = 1 where it can be, so that equal reprojections compare equal.
  if (std::abs(r[15]) > 1e-9) {
    double scale = 1.0 / r[15];
    for (double& v : r) v *= scale;
  }
  ++offers_;
  last_counted_ = true;
  last_r_ = r;
  for (size_t k = 0; k < candidates_.size(); ++k) {
    Candidate& candidate = candidates_[k];
    if (!Close(candidate.first, r)) continue;
    // The members' mean: each draw's matrix carries the rounding of its float constants (worst far from the world's
    // origin), which averages out.
    ++candidate.votes;
    for (int i = 0; i < 16; ++i) candidate.sum[i] += r[i];
    last_candidate_ = int(k);
    return &last_r_;
  }
  if (candidates_.size() < 16) {
    candidates_.push_back({r, r, 1});
    last_candidate_ = int(candidates_.size() - 1);
  }
  return &last_r_;
}

double CameraVote::DistancePx(const Mat4d& a, const Mat4d& b, double width, double height) {
  double largest = 0.0;
  for (double z : {0.5, 0.9, 0.99, 0.999, 0.9999}) {
    for (double y : {-0.75, 0.0, 0.75}) {
      for (double x : {-0.75, 0.0, 0.75}) {
        const double p[4] = {x, y, z, 1.0};
        double qa[4] = {}, qb[4] = {};
        for (int r = 0; r < 4; ++r) {
          for (int k = 0; k < 4; ++k) {
            qa[r] += a[r * 4 + k] * p[k];
            qb[r] += b[r * 4 + k] * p[k];
          }
        }
        if (!(qa[3] > 1e-9) || !(qb[3] > 1e-9)) continue;
        double dx = (qa[0] / qa[3] - qb[0] / qb[3]) * 0.5 * width;
        double dy = (qa[1] / qa[3] - qb[1] / qb[3]) * 0.5 * height;
        largest = std::max(largest, std::sqrt(dx * dx + dy * dy));
      }
    }
  }
  return largest;
}

bool CameraVote::WithinPx(const Mat4d& a, const Mat4d& b, double width, double height, double limit) {
  static constexpr double kXy[5][2] = {{-0.75, -0.75}, {0.75, -0.75}, {0.0, 0.0}, {-0.75, 0.75}, {0.75, 0.75}};
  const double limit2 = limit * limit;
  for (double z : {0.5, 0.99, 0.9999}) {
    for (const auto& xy : kXy) {
      const double p[4] = {xy[0], xy[1], z, 1.0};
      double qa[4], qb[4];
      for (int r = 0; r < 4; ++r) {
        qa[r] = a[r * 4] * p[0] + a[r * 4 + 1] * p[1] + a[r * 4 + 2] * p[2] + a[r * 4 + 3];
        qb[r] = b[r * 4] * p[0] + b[r * 4 + 1] * p[1] + b[r * 4 + 2] * p[2] + b[r * 4 + 3];
      }
      if (!(qa[3] > 1e-9) || !(qb[3] > 1e-9)) continue;
      double dx = (qa[0] / qa[3] - qb[0] / qb[3]) * 0.5 * width;
      double dy = (qa[1] / qa[3] - qb[1] / qb[3]) * 0.5 * height;
      if (!(dx * dx + dy * dy <= limit2)) return false;
    }
  }
  return true;
}

bool CameraVote::Result(Mat4d& reprojection, uint32_t& votes, uint32_t& offers) const {
  offers = offers_;
  votes = 0;
  if (candidates_.empty()) return false;
  const Candidate* best = &candidates_[0];
  for (const Candidate& candidate : candidates_) {
    if (candidate.votes > best->votes) best = &candidate;
  }
  for (int i = 0; i < 16; ++i) reprojection[i] = best->sum[i] / double(best->votes);
  votes = best->votes;
  return true;
}

}  // namespace native_x_renderer
