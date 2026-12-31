// The camera's motion from the draws of the view (camera_vote.h). The sums are NativeXRenderer's in their order, so the
// answers are the same to the bit.
#include "camera_vote.h"

#include <algorithm>
#include <cmath>

#include "../game/matrices.h"

namespace bf::render::features::motion {

namespace {

bool close(const Mat4d& a, const Mat4d& b) {
  double scale = 0.0;
  for (int i = 0; i < 16; ++i) scale = std::max(scale, std::max(std::abs(a[i]), std::abs(b[i])));
  if (scale == 0.0) return true;
  for (int i = 0; i < 16; ++i) {
    if (std::abs(a[i] - b[i]) > CameraVote::kTolerance * scale) return false;
  }
  return true;
}

}  // namespace

bool find_camera_among(uint64_t vertex_hash, const uint8_t* constants, const uint8_t* registers, uint32_t count,
                       uint32_t& index, bool& transposed) {
  const MatrixRegisters* row = matrix_registers(vertex_hash);
  if (!row) return find_perspective(constants, registers, count, index, transposed);
  if (row->camera == kNoRegister) return false;
  const uint8_t* const end = registers + count;
  const uint8_t* const at = std::lower_bound(registers, end, row->camera);  // the registers ascend
  if (end - at < 4 || at[0] != row->camera || at[3] != row->camera + 3) return false;
  const uint32_t i = uint32_t(at - registers);
  for (bool columns : {false, true}) {
    if (looks_like_perspective(constants + size_t(i) * 16, columns)) {
      index = i;
      transposed = columns;
      return true;
    }
  }
  return false;
}

void CameraVote::begin() {
  candidates_.clear();
  offers_ = 0;
  last_valid_ = false;
}

const Mat4d* CameraVote::offer(const Mat4d& current, const Mat4d& previous) {
  if (last_valid_ && current == last_current_ && previous == last_previous_) {
    if (!last_counted_) return nullptr;
    ++offers_;
    if (last_candidate_ >= 0) {
      Candidate& c = candidates_[size_t(last_candidate_)];
      ++c.votes;
      for (int i = 0; i < 16; ++i) c.sum[i] += last_move_[i];
    }
    return &last_move_;
  }
  last_valid_ = true;
  last_current_ = current;
  last_previous_ = previous;
  last_counted_ = false;
  last_candidate_ = -1;
  Mat4d inverse;
  if (!invert(current, inverse)) return nullptr;
  Mat4d m = multiply(previous, inverse);
  // D833: this draw's projection, clip z = a x view z + b. A far plane beyond 20 m is the world's. A nearer one, once the
  // world's is known and apart from it: C m C^-1, where C takes this partition's z row to the world's. The z row is then
  // made again from the w row and the point's own 1, which a move of a camera keeps.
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
        const double s = m[10] - a * m[14];  // the point's 1 after the move
        Mat4d c = m;
        for (int row = 0; row < 4; ++row) {  // m C^-1
          const double col2 = m[row * 4 + 2];
          c[row * 4 + 2] = col2 / ratio;
          c[row * 4 + 3] = m[row * 4 + 3] - col2 * offset / ratio;
        }
        for (int col = 0; col < 4; ++col) c[8 + col] = world_a_ * c[12 + col];
        c[10] += s;
        c[11] -= s * world_a_;
        m = c;
      }
    }
  }
  // The scale of a clip space matrix is free: the last value 1 where it can be, so that equal moves compare equal.
  if (std::abs(m[15]) > 1e-9) {
    const double scale = 1.0 / m[15];
    for (double& v : m) v *= scale;
  }
  ++offers_;
  last_counted_ = true;
  last_move_ = m;
  for (size_t k = 0; k < candidates_.size(); ++k) {
    Candidate& c = candidates_[k];
    if (!close(c.first, m)) continue;
    // The mean of all: each draw's matrix has the rounding of its float constants, which averages out.
    ++c.votes;
    for (int i = 0; i < 16; ++i) c.sum[i] += m[i];
    last_candidate_ = int(k);
    return &last_move_;
  }
  if (candidates_.size() < kCandidates) {
    candidates_.push_back({m, m, 1});
    last_candidate_ = int(candidates_.size() - 1);
  }
  return &last_move_;
}

bool CameraVote::result(Mat4d& m, uint32_t& votes, uint32_t& offers) const {
  offers = offers_;
  votes = 0;
  if (candidates_.empty()) return false;
  const Candidate* best = &candidates_[0];
  for (const Candidate& c : candidates_) {
    if (c.votes > best->votes) best = &c;
  }
  for (int i = 0; i < 16; ++i) m[i] = best->sum[i] / double(best->votes);
  votes = best->votes;
  return true;
}

double CameraVote::distance_px(const Mat4d& a, const Mat4d& b, double width, double height) {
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
        const double dx = (qa[0] / qa[3] - qb[0] / qb[3]) * 0.5 * width;
        const double dy = (qa[1] / qa[3] - qb[1] / qb[3]) * 0.5 * height;
        largest = std::max(largest, std::sqrt(dx * dx + dy * dy));
      }
    }
  }
  return largest;
}

bool CameraVote::within_px(const Mat4d& a, const Mat4d& b, double width, double height, double limit) {
  static constexpr double kXy[5][2] = {{-0.75, -0.75}, {0.75, -0.75}, {0.0, 0.0}, {-0.75, 0.75}, {0.75, 0.75}};
  const double limit2 = limit * limit;
  for (double z : {0.5, 0.99, 0.9999}) {
    for (const auto& xy : kXy) {
      double qa[4], qb[4];
      for (int r = 0; r < 4; ++r) {
        qa[r] = a[r * 4] * xy[0] + a[r * 4 + 1] * xy[1] + a[r * 4 + 2] * z + a[r * 4 + 3];
        qb[r] = b[r * 4] * xy[0] + b[r * 4 + 1] * xy[1] + b[r * 4 + 2] * z + b[r * 4 + 3];
      }
      if (!(qa[3] > 1e-9) || !(qb[3] > 1e-9)) continue;
      const double dx = (qa[0] / qa[3] - qb[0] / qb[3]) * 0.5 * width;
      const double dy = (qa[1] / qa[3] - qb[1] / qb[3]) * 0.5 * height;
      if (!(dx * dx + dy * dy <= limit2)) return false;
    }
  }
  return true;
}

}  // namespace bf::render::features::motion
