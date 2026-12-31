// What moves by itself in the main view (moving.h).
#include "moving.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace bf::render::features::temporal {

namespace {

inline bool reads(const uint64_t* bitmap, uint32_t i) { return i < 256 && ((bitmap[i >> 6] >> (i & 63)) & 1); }

Mat4d affine(const float* rows) {
  Mat4d m{};
  for (int i = 0; i < 12; ++i) m[i] = rows[i];
  m[15] = 1.0;
  return m;
}

// A bone turns and places its vertices: its rows span a space. Meshes without bones run through the same shaders, and
// at the bones' registers they have colours, or what another draw left. The first of a model may be shrunk to nothing,
// to hide a part of it: so any of the first four says it.
inline bool are_bones(const float* m, uint32_t rows) {
  for (uint32_t i = 0; i + 3 <= std::min(rows, 12u); i += 3, m += 12) {
    const float det =
        m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
    if (std::abs(det) > 0.01f && std::abs(det) < 100.0f) return true;  // (never for what is no number)
  }
  return false;
}

// The quarter of a metre that a thing stands in, with its mesh.
inline uint32_t cell_of(uint64_t mesh, const float (&place)[3]) {
  uint64_t h = mesh;
  for (const float at : place) h = (h ^ uint64_t(int64_t(std::floor(at * 4.0f)))) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
  return uint32_t(h >> 32);
}

}  // namespace

const MatrixRegisters* Moving::row_of(uint64_t vertex_hash) {
  Known& known = known_[size_t(vertex_hash ^ (vertex_hash >> 32)) % known_.size()];
  if (known.hash != vertex_hash) known = {vertex_hash, matrix_registers(vertex_hash)};
  return known.row;
}

// The camera that a draw was drawn with, where its constants say it.
void Moving::read_camera(const Draw& d, const MatrixRegisters& row, View& out) const {
  if (row.camera == kNoRegister || !reads(d.float_bitmap, row.camera) || !reads(d.float_bitmap, row.camera + 3u))
    return;
  const auto* bytes = reinterpret_cast<const uint8_t*>(d.file);
  const bool transposed = !looks_like_perspective(bytes + size_t(row.camera) * 16, false);
  if (transposed && !looks_like_perspective(bytes + size_t(row.camera) * 16, true)) return;
  View v;
  v.camera = matrix_at(bytes, row.camera, transposed);
  if (row.kind == 1) {  // the model's place is in it
    Mat4d inverse;
    if (row.world == kNoRegister || !reads(d.float_bitmap, row.world)) return;
    if (!invert(affine(d.file + size_t(row.world) * 4), inverse)) return;
    v.camera = multiply(v.camera, inverse);
  }
  if (!projection_from_matrix(v.camera, v.projection)) return;
  v.known = true;
  v.transposed = transposed;
  v.z_min = d.z_min, v.z_max = d.z_max;
  out = v;
}

// The world's camera is that of the slice that reaches farthest, and of the planes that most of its draws have: the depth of
// each pixel is read with them. Until 30 December 2026 it was the first such draw's, one of a few whose depth is half a
// percent nearer: so all that stood got a motion half a percent off, and in motion the picture lay beside its history.
// Its matrix is that of a draw that has the camera by itself, of another group of the same slice if need be: worked out of
// a model's it is 0.00001 off, and that much each frame put a tank beside its history.
void Moving::settle(Frame& f) {
  const Slice& own = f.slices[f.slice];
  f.views[0] = own.view;
  for (uint32_t i = 0; own.derived && i < f.slice_count; ++i) {
    const Slice& s = f.slices[i];
    bool same = !s.derived && s.view.z_max == own.view.z_max;
    for (size_t k = 0; k < 16 && same; ++k) {
      same = std::abs(s.view.camera[k] - own.view.camera[k]) < 1e-3 + 1e-5 * std::abs(own.view.camera[k]);
    }
    if (!same) continue;
    f.views[0].camera = s.view.camera, f.views[0].projection = s.view.projection, f.views[0].transposed = s.view.transposed;
    return;
  }
}

void Moving::see_slice(const Draw& d, const MatrixRegisters& row) {
  Frame& f = now();
  uint32_t i = 0;
  while (i < f.slice_count && (f.slices[i].view.z_max != d.z_max || f.slices[i].view.z_min != d.z_min)) ++i;
  if (i == f.slice_count) {
    if (i == kSlices) return;
    View seen;
    read_camera(d, row, seen);
    if (!seen.known) return;
    f.slices[f.slice_count++] = {seen, 0, row.kind == 1};
    if (f.views[0].known && !f.slices[i].derived) settle(f);
  }
  Slice& s = f.slices[i];
  ++s.draws;
  if (s.derived && row.kind != 1) {
    View seen;
    read_camera(d, row, seen);
    if (seen.known) {
      s.view = seen, s.derived = false;
      if (f.views[0].known) settle(f);
    }
  }
  const View& w = f.views[0];
  static const bool first = std::getenv("BF_TEMPORAL_FIRST_CAMERA") != nullptr;  // as it was, to compare
  if (w.known && s.view.z_max > w.z_max) return;
  if (w.known && s.view.z_max == w.z_max && (first || i == f.slice || s.draws <= f.slices[f.slice].draws)) return;
  f.slice = i;
  settle(f);
}

void Moving::constants_written(uint64_t vertex_hash, const float* file, uint64_t groups, bool known) {
  if (!known) groups = ~0ull;
  const MatrixRegisters* const row = row_of(vertex_hash);
  if (row && row->bones != kNoRegister) {
    // The run of written groups from the first bone's on.
    const uint32_t from = row->bones, group = from / 4;
    if (const uint64_t behind = ~0ull >> group; behind & ~bone_groups_) {
      bone_groups_ |= behind;
      std::memset(before_.data(), 0xFF, 4096);  // nothing known: no draw has these numbers
    }
    const uint64_t left = groups << group;
    const uint32_t end = std::min(256u, 4 * (group + uint32_t(std::countl_one(left))));
    const auto same = [&](uint32_t reg) { return !std::memcmp(file + size_t(reg) * 4, &before_[size_t(reg) * 4], 48); };
    uint32_t count = end > from ? (end - from) / 3 * 3 : 0;
    if (count == 3 && end - from < 4 && same(from)) {
      // Only what shares the group with the first bone was written: the bones are those of the draw before.
    } else if (count) {
      // The last group may hold the end of one bone and a whole one that nobody wrote.
      if (count > 3 && end - from - count == 0 && same(from + count - 3)) count -= 3;
      bones_ = count;
    }
  }
  for (uint64_t left = groups & bone_groups_; left; left &= left - 1) {
    const size_t at = size_t(63 - std::countr_zero(left)) * 16;
    std::memcpy(&before_[at], file + at, 64);
  }
}

Moving::Found Moving::look(const Draw& d, const float*& previous) {
  previous = nullptr;
  ++stats_.draws;
  const MatrixRegisters* const row = row_of(d.vertex_hash);
  if (!row) {
    ++stats_.nothing;
    return Found::kNothing;
  }
  const int view = weapon_ ? 1 : 0;
  // On foot the first draw of the view is the held weapon's, with a lens of its own, long before the depth is cleared
  // for it. So the world's camera is that of the slice that reaches farthest: 0 is the depth at 6000 m.
  if (!weapon_) {
    see_slice(d, *row);
  } else if (!now().views[1].known) {
    read_camera(d, *row, now().views[1]);
  }
  if (watched_ && !weapon_) {
    Seen seen;
    read_camera(d, *row, seen.view);
    seen.vertex_hash = d.vertex_hash;
    if (row->world != kNoRegister && reads(d.float_bitmap, row->world)) {
      for (int i = 0; i < 3; ++i) seen.place[i] = d.file[(size_t(row->world) + size_t(i)) * 4 + 3];
    }
    if (seen.view.known) seen_.push_back(seen);
  }
  // Its own constants: the bones, or the world matrix where it has none.
  uint32_t from = row->bones, count = 0;
  if (from != kNoRegister && are_bones(d.file + size_t(from) * 4, std::min(bones_, 256u - from))) {
    count = std::min(bones_, 256u - from);
  } else if (row->world != kNoRegister && reads(d.float_bitmap, row->world)) {
    from = row->world, count = 3;
  }
  if (!count) {
    ++stats_.nothing;
    return Found::kNothing;
  }
  // A model with bones may have a world matrix as well.
  const bool both = from == row->bones && row->world != kNoRegister && reads(d.float_bitmap, row->world);
  Frame& f = now();
  Entry e;
  e.mesh = d.mesh | 1;
  e.own = uint32_t(f.own.size() / 4);
  e.count = count + (both ? 3 : 0);
  if (both) f.own.insert(f.own.end(), d.file + size_t(row->world) * 4, d.file + size_t(row->world) * 4 + 12);
  f.own.insert(f.own.end(), d.file + size_t(from) * 4, d.file + size_t(from + count) * 4);
  const float* const own = f.own.data() + size_t(e.own) * 4;
  for (int i = 0; i < 3; ++i) e.place[i] = own[4 * i + 3];
  const uint32_t cell = cell_of(e.mesh, e.place) % kCells;
  e.next = f.cells[cell];
  f.entries.push_back(e);
  f.meshes.push_back(uint32_t(e.mesh >> 32));
  f.cells[cell] = uint32_t(f.entries.size());

  Frame& l = last();
  const auto stood = [&](const Entry& was) {
    if (was.mesh != e.mesh) return false;
    if (was.count == e.count && !std::memcmp(&l.own[size_t(was.own) * 4], own, size_t(e.count) * 16)) return true;
    if (was.count > e.count + 3 || e.count > was.count + 3 || !trembles(was, e, own)) return false;
    ++stats_.trembled;
    return true;
  };
  Entry& mine = f.entries.back();
  if (next_ < l.entries.size() && stood(l.entries[next_])) {
    mine.stood = true;
    stands_[next_++] = 1, ++stats_.still, ++stats_.due;
    return Found::kStill;
  }
  for (uint32_t i = l.cells[cell]; i; i = l.entries[i - 1].next) {
    ++stats_.compared;
    if (!stood(l.entries[i - 1])) continue;
    mine.stood = true;
    stands_[i - 1] = 1, next_ = i, ++stats_.still;
    return Found::kStill;
  }
  const Entry* const best = nearest(e);
  if (!best) {
    ++stats_.fresh;
    return Found::kNew;
  }
  next_ = uint32_t(best - l.entries.data()) + 1;
  if (trembles(*best, e, own)) {  // over the border of a cell
    mine.stood = true;
    stands_[next_ - 1] = 1, ++stats_.still, ++stats_.trembled;
    return Found::kStill;
  }
  if (!l.views[view].known) {
    ++stats_.no_camera;
    return Found::kNew;
  }
  put_previous(d, *row, *best, e.count, view);
  previous = packed_[packed_used_ - 1].data();
  ++stats_.moved;
  return Found::kMoved;
}

float Moving::tremble(const Entry& e) const {
  if (weapon_) return 0.0f;
  if (!has_eye_) return kTremble;
  double sum = 0.0;
  for (int k = 0; k < 3; ++k) sum += (e.place[k] - eye_[k]) * (e.place[k] - eye_[k]);
  return std::min(kTremble, kTrembleShare * float(std::sqrt(sum)));
}

bool Moving::trembles(const Entry& was, const Entry& e, const float* own) const {
  const float* const were = last().own.data() + size_t(was.own) * 4;
  const float limit = tremble(e);
  bool small = true;
  for (uint32_t i = 0, n = std::min(was.count, e.count) * 4; i < n && small; ++i) {
    small = std::abs(were[i] - own[i]) <= limit;
  }
  return small;
}

const Moving::Entry* Moving::nearest(const Entry& e) {
  const Frame& l = last();
  const uint32_t mesh = uint32_t(e.mesh >> 32), count = uint32_t(l.meshes.size());
  const uint32_t* const meshes = l.meshes.data();
  const Entry* best = nullptr;
  double closest = kFarthest * kFarthest;
  constexpr uint32_t kBlock = 32;
  for (uint32_t begin = 0; begin < count; begin += kBlock) {
    const uint32_t end = std::min(begin + kBlock, count);
    uint32_t any = 0;
    for (uint32_t i = begin; i < end; ++i) any |= uint32_t(meshes[i] == mesh);
    if (!any) continue;
    for (uint32_t i = begin; i < end; ++i) {
      const Entry& was = l.entries[i];
      if (was.mesh != e.mesh) continue;
      ++stats_.compared;
      if (was.count > e.count + 3 || e.count > was.count + 3) continue;  // (its last bone may be in doubt)
      double sum = 0.0;
      for (int k = 0; k < 3; ++k) sum += double(was.place[k] - e.place[k]) * (was.place[k] - e.place[k]);
      if (was.stood && sum > kFromRest * kFromRest) continue;
      if (sum <= closest) closest = sum, best = &was;
    }
  }
  return best;
}

// The constants of a draw as they were in the last frame: today's, but its own matrices and the camera's.
void Moving::put_previous(const Draw& d, const MatrixRegisters& row, const Entry& was, uint32_t count, int view) {
  const Frame& l = last();
  if (packed_used_ == packed_.size()) packed_.emplace_back(1024);
  float* const packed = packed_[packed_used_++].data();
  float* to = packed;
  uint32_t before[4], packed_count = 0;  // the registers in the words before
  for (uint32_t w = 0; w < 4; ++w) {
    before[w] = packed_count;
    for (uint64_t bits = d.float_bitmap[w]; bits;) {
      const int from = std::countr_zero(bits), run = std::countr_one(bits >> from);
      std::memcpy(to, d.file + (size_t(w) * 64 + size_t(from)) * 4, size_t(run) * 16);
      to += size_t(run) * 4, packed_count += uint32_t(run);
      bits = from + run == 64 ? 0 : bits >> (from + run) << (from + run);
    }
  }
  const auto put = [&](uint32_t reg, const float* from, uint32_t registers) {
    for (const uint32_t end = reg + registers; reg < end; ++reg, from += 4) {
      const uint64_t word = d.float_bitmap[reg >> 6], bit = 1ull << (reg & 63);
      if (word & bit)
        std::memcpy(packed + size_t(before[reg >> 6] + uint32_t(std::popcount(word & (bit - 1)))) * 4, from, 16);
    }
  };
  const float* own = l.own.data() + size_t(was.own) * 4;
  uint32_t left = std::min(was.count, count);
  const float* world = nullptr;
  if (row.world != kNoRegister && reads(d.float_bitmap, row.world)) {
    world = own;
    put(row.world, own, 3);
    own += 12, left -= 3;
  }
  if (left) put(row.bones, own, left);
  if (row.camera != kNoRegister && reads(d.float_bitmap, row.camera)) {
    // As the camera lies there. Its own test of the draw's matrix knows no slice between 7.5 m and 21 m, whose depth
    // grows too steeply for it.
    const bool transposed = now().views[view].transposed;
    Mat4d m = l.views[view].camera;
    if (row.kind == 1 && world) m = multiply(m, affine(world));
    float rows[16];
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 4; ++c) rows[transposed ? c * 4 + r : r * 4 + c] = float(m[r * 4 + c]);
    }
    put(row.camera, rows, 4);
  }
}

bool Moving::camera(Mat4d& reprojection) const {
  const View &a = now().views[0], &b = last().views[0];
  Mat4d inverse;
  if (!a.known || !b.known || cut() || !invert(a.camera, inverse)) return false;
  reprojection = multiply(b.camera, inverse);
  return true;
}

// The eye is where clip x, y and w are 0. The way it looks is the w row.
bool Moving::cut() const {
  const View &a = now().views[0], &b = last().views[0];
  if (!a.known || !b.known) return true;
  double eye[2][3], look[2][3];
  const View* const views[2] = {&a, &b};
  for (int i = 0; i < 2; ++i) {
    const Mat4d& m = views[i]->camera;
    Mat4d rows = {m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[12], m[13], m[14], m[15], 0, 0, 0, 1}, inverse;
    if (!invert(rows, inverse)) return true;
    const double length = std::sqrt(m[12] * m[12] + m[13] * m[13] + m[14] * m[14]);
    for (int k = 0; k < 3; ++k) eye[i][k] = inverse[k * 4 + 3], look[i][k] = m[12 + k] / length;
  }
  double way = 0.0, along = 0.0;
  for (int k = 0; k < 3; ++k) {
    way += (eye[0][k] - eye[1][k]) * (eye[0][k] - eye[1][k]);
    along += look[0][k] * look[1][k];
  }
  // A plane makes 200 m in a second: 7 m at 30 frames a second. No player turns by 60 degrees within a frame.
  return way > 15.0 * 15.0 || along < 0.5;
}

void Moving::end_frame() {
  // Where the eye was: the camera's rows of clip x, y and w are 0 there.
  const Mat4d& m = now().views[0].camera;
  const Mat4d rows = {m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[12], m[13], m[14], m[15], 0, 0, 0, 1};
  Mat4d inverse;
  has_eye_ = now().views[0].known && invert(rows, inverse);
  for (int k = 0; k < 3 && has_eye_; ++k) eye_[k] = inverse[size_t(k) * 4 + 3];
  current_ ^= 1;
  Frame& f = now();
  f.entries.clear();
  f.own.clear();
  f.meshes.clear();
  stands_.assign(last().entries.size(), 0);
  std::fill(f.cells.begin(), f.cells.end(), 0u);
  f.views[0] = f.views[1] = View();
  f.slice_count = f.slice = 0;
  packed_used_ = 0;
  seen_.clear();
  next_ = 0;
  weapon_ = false;
}

void Moving::forget() {
  end_frame();
  end_frame();
}

}  // namespace bf::render::features::temporal
