// SPDX-License-Identifier: MIT OR Apache-2.0
// See view.h. From NativeXRenderer (MIT, LICENSE-NativeXRenderer beside this file). One thread, the one that draws.
#include "view.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../api/api.h"
#include "../game/matrices.h"

namespace bf::render::event {

namespace {

using Camera = float[4][4];

bool Eye(const Camera wvp, double eye[3]) {
  const float* a = wvp[0];
  const float* b = wvp[1];
  const float* c = wvp[3];
  const double det = a[0] * (double(b[1]) * c[2] - double(b[2]) * c[1]) -
                     a[1] * (double(b[0]) * c[2] - double(b[2]) * c[0]) +
                     a[2] * (double(b[0]) * c[1] - double(b[1]) * c[0]);
  if (!std::isfinite(det) || std::abs(det) < 1e-12) return false;
  const double r0 = -a[3], r1 = -b[3], r2 = -c[3];
  eye[0] = (r0 * (double(b[1]) * c[2] - double(b[2]) * c[1]) - a[1] * (r1 * c[2] - double(b[2]) * r2) +
            a[2] * (r1 * c[1] - double(b[1]) * r2)) / det;
  eye[1] = (a[0] * (r1 * c[2] - double(b[2]) * r2) - r0 * (double(b[0]) * c[2] - double(b[2]) * c[0]) +
            a[2] * (double(b[0]) * r2 - r1 * c[0])) / det;
  eye[2] = (a[0] * (double(b[1]) * r2 - r1 * c[1]) - a[1] * (double(b[0]) * r2 - r1 * c[0]) +
            r0 * (double(b[0]) * c[1] - double(b[1]) * c[0])) / det;
  return std::isfinite(eye[0]) && std::isfinite(eye[1]) && std::isfinite(eye[2]);
}

double Distance(const double* a, const double* b) {
  return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

// The rows x, y and w of two cameras alike.
bool Same(const Camera x_rows, const Camera y_rows) {
  for (int r : {0, 1, 3}) {
    const float* x = x_rows[r];
    const float* y = y_rows[r];
    const float scale = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]) + 1e-6f;
    for (int j = 0; j < 3; ++j)
      if (std::abs(x[j] - y[j]) > 2e-3f * scale) return false;
    if (std::abs(x[3] - y[3]) > 2e-3f * std::max(std::abs(y[3]), scale) + 1e-3f * scale) return false;
  }
  return true;
}

bool SameRange(const gfx::Viewport& v, float min_depth, float max_depth) {
  return std::abs(v.MinDepth - min_depth) < 3e-4f && std::abs(v.MaxDepth - max_depth) < 3e-4f;
}

// A world matrix's three rows that neither shrink nor squeeze an axis much.
bool Solid(const float* w) {
  for (int j = 0; j < 3; ++j)
    if (!(w[j] * w[j] + w[4 + j] * w[4 + j] + w[8 + j] * w[8 + j] > 0.25f)) return false;
  return true;
}

// Whether `drawn`, an object's world, view and projection in one, is this camera times its world, but for rounding.
bool Drew(const float* cam, const float* w, const float* drawn) {
  for (int r = 0; r < 4; ++r) {
    const float* const a = cam + r * 4;
    const float* const y = drawn + r * 4;
    const float scale = std::abs(a[0]) + std::abs(a[1]) + std::abs(a[2]);
    for (int j = 0; j < 3; ++j)
      if (!(std::abs(a[0] * w[j] + a[1] * w[4 + j] + a[2] * w[8 + j] - y[j]) <= 1e-4f * scale)) return false;
    const float x = a[0] * w[3], v = a[1] * w[7], z = a[2] * w[11];
    if (!(std::abs(x + v + z + a[3] - y[3]) <= 1e-5f * (std::abs(x) + std::abs(v) + std::abs(z) + std::abs(a[3]) + scale)))
      return false;
  }
  return true;
}

}  // namespace

void ChristmasView::capture(const features::DrawInfo& info, uint64_t frame) {
  Listed& listed = listed_[info.vertex_hash % listed_.size()];
  if (listed.hash != info.vertex_hash) listed = {info.vertex_hash, features::matrix_registers(info.vertex_hash)};
  const features::MatrixRegisters* const row = listed.row;
  if (!row || row->camera != 12 || !info.vertex_registers) return;
  if (row->kind != 2 && !(row->kind == 1 && row->world == 16)) return;
  if (now_.frame != frame) {
    if (now_.band_count) last_ = now_;
    now_.frame = frame;
    now_.band_count = 0;
    now_.depth_func = 0;
  }
  // (The depth test of the first that tests nearer or further: not an equal one's, after a depth only pass.)
  const uint8_t test = info.depth_compare;
  if (!now_.depth_func && (test == gfx::COMPARISON_FUNC_LESS || test == gfx::COMPARISON_FUNC_LESS_EQUAL ||
                           test == gfx::COMPARISON_FUNC_GREATER || test == gfx::COMPARISON_FUNC_GREATER_EQUAL))
    now_.depth_func = test;
  const features::HostViewport& v = info.host_viewport;
  uint32_t b = 0;
  while (b < now_.band_count && (now_.bands[b].part.viewport.MinDepth != v.min_depth ||
                                 now_.bands[b].part.viewport.MaxDepth != v.max_depth))
    ++b;
  if (b == now_.band_count) {
    if (b >= now_.bands.size()) return;
    Band& fresh = now_.bands[now_.band_count++];
    fresh.part = TerrainFrame::Partition{};
    // (The host viewport without DiligentCore's flip, as weather/game/scene_view.cpp takes it.)
    fresh.part.viewport = {v.x, v.y + v.height, v.width, -v.height, v.min_depth, v.max_depth};
    const features::HostScissor& s = info.host_scissor;
    fresh.part.scissor.left = s.x, fresh.part.scissor.top = s.y;
    fresh.part.scissor.right = s.x + int32_t(s.width), fresh.part.scissor.bottom = s.y + int32_t(s.height);
    for (int i = 0; i < 3; ++i) fresh.part.ndc_scale[i] = info.ndc_scale[i], fresh.part.ndc_offset[i] = info.ndc_offset[i];
    fresh.count = 0;
    fresh.votes.fill(0);
  }
  Band& band = now_.bands[b];
  // The candidates: c12 to c15 (rows: clip = row . (place, 1)); with a world at c16 also c12 to c15 times that world's
  // inverse, the camera if c12 to c15 hold the object's world, view and projection. A view and projection the table
  // names counts four draws, either reading of the other one (whichever many objects agree on is the camera).
  const float* const c = info.vertex_registers;
  std::array<float, 16> m;
  std::memcpy(m.data(), c + 12 * 4, sizeof(m));
  vote(band, m, row->kind == 2 ? 4u : 1u);
  if (row->kind != 1) return;
  // Nearly every draw is one more of a camera that has votes: its product with the world says so, without the inverse.
  const float* const w = c + 16 * 4;
  if (Solid(w))
    for (uint32_t k = 0; k < band.count; ++k)
      if (Drew(band.cams[k].data(), w, m.data())) {
        ++band.votes[k];
        return;
      }
  features::Mat4d world{}, inverse{};
  for (int i = 0; i < 12; ++i) world[i] = w[i];
  world[15] = 1.0;
  if (!features::invert(world, inverse)) return;
  std::array<float, 16> camera;
  for (int r = 0; r < 4; ++r)
    for (int k = 0; k < 4; ++k) {
      double sum = 0.0;
      for (int j = 0; j < 4; ++j) sum += double(m[r * 4 + j]) * inverse[j * 4 + k];
      camera[r * 4 + k] = float(sum);
    }
  vote(band, camera, 1);
}

void ChristmasView::vote(Band& band, const std::array<float, 16>& m, uint32_t weight) {
  bool usable = true;
  for (float value : m) usable &= std::isfinite(value);
  if (!usable || !(m[12] * m[12] + m[13] * m[13] + m[14] * m[14] > 1e-10f)) return;  // (a perspective's w row)
  float limit[4][2];  // each row's: its first three values', its fourth's
  for (int r = 0; r < 4; ++r) {
    const float* const y = &m[r * 4];
    const float scale = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]) + 1e-6f;
    limit[r][0] = 2e-3f * scale, limit[r][1] = 2e-3f * std::max(std::abs(y[3]), scale) + 1e-3f * scale;
  }
  for (uint32_t k = 0; k < band.count; ++k) {
    bool close = true;
    for (int r = 0; r < 4 && close; ++r) {
      const float* const x = &band.cams[k][r * 4];
      const float* const y = &m[r * 4];
      for (int j = 0; j < 3; ++j) close &= std::abs(x[j] - y[j]) <= limit[r][0];
      close &= std::abs(x[3] - y[3]) <= limit[r][1];
    }
    if (close) {
      band.votes[k] += weight;
      return;
    }
  }
  if (band.count < band.cams.size()) {
    band.cams[band.count] = m;
    band.votes[band.count++] = weight;
    return;
  }
  uint32_t least = 0;
  for (uint32_t k = 1; k < band.count; ++k)
    if (band.votes[k] < band.votes[least]) least = k;
  if (band.votes[least] <= 1) band.cams[least] = m, band.votes[least] = weight;
}

const ChristmasView::Votes* ChristmasView::votes_at(uint64_t frame) const {
  if (now_.frame != ~0ull && now_.frame + 1 >= frame && now_.band_count) return &now_;
  if (last_.frame != ~0ull && last_.frame + 1 >= frame && last_.band_count) return &last_;
  return nullptr;
}

void ChristmasView::learn_depth(const TerrainFrame::Partition& p) {
  const float* w = p.wvp[3];
  const float* z = p.wvp[2];
  const double ww = double(w[0]) * w[0] + double(w[1]) * w[1] + double(w[2]) * w[2];
  if (!(ww > 1e-10)) return;
  const double a = (double(z[0]) * w[0] + double(z[1]) * w[1] + double(z[2]) * w[2]) / ww;
  double residual = 0.0;
  for (int j = 0; j < 3; ++j) residual += (z[j] - a * w[j]) * (z[j] - a * w[j]);
  if (!std::isfinite(a) || residual > 1e-4 * ww * std::max(1.0, a * a)) return;  // (not a perspective's z)
  Depth* slot = nullptr;
  for (Depth& d : depths_)
    if (d.known && SameRange(p.viewport, d.min_depth, d.max_depth)) slot = &d;
  if (!slot)
    for (Depth& d : depths_)
      if (!d.known) {
        slot = &d;
        break;
      }
  if (!slot) return;
  slot->known = true;
  slot->min_depth = p.viewport.MinDepth, slot->max_depth = p.viewport.MaxDepth;
  slot->a = float(a), slot->b = float(z[3] - a * w[3]);
  for (int i = 0; i < 3; ++i) slot->ndc_scale[i] = p.ndc_scale[i], slot->ndc_offset[i] = p.ndc_offset[i];
}

// From the world's camera (the terrain's) and one of the same frame in another space (cam = world_cam M, M the move
// from that space to the world's), M from the rows x, y and w; kept when it is a rotation and a move.
void ChristmasView::learn_space(const Camera world_cam, const Camera cam, const double* eye, uint64_t frame) {
  const int rows[3] = {0, 1, 3};
  double a[3][3], inv[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) a[i][j] = world_cam[rows[i]][j];
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                     a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (!std::isfinite(det) || std::abs(det) < 1e-12) return;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      const int i1 = (j + 1) % 3, i2 = (j + 2) % 3, j1 = (i + 1) % 3, j2 = (i + 2) % 3;
      inv[i][j] = (a[i1][j1] * a[i2][j2] - a[i1][j2] * a[i2][j1]) / det;
    }
  Space s;
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) s.r[i][j] = inv[i][0] * cam[0][j] + inv[i][1] * cam[1][j] + inv[i][2] * cam[3][j];
    s.t[i] = inv[i][0] * (cam[0][3] - world_cam[0][3]) + inv[i][1] * (cam[1][3] - world_cam[1][3]) +
             inv[i][2] * (cam[3][3] - world_cam[3][3]);
  }
  for (int i = 0; i < 3; ++i)  // a rotation: r^T r = 1, det r = +1
    for (int j = 0; j < 3; ++j) {
      const double d = s.r[0][i] * s.r[0][j] + s.r[1][i] * s.r[1][j] + s.r[2][i] * s.r[2][j];
      if (!(std::abs(d - (i == j ? 1.0 : 0.0)) < 0.01)) return;
    }
  const double dr = s.r[0][0] * (s.r[1][1] * s.r[2][2] - s.r[1][2] * s.r[2][1]) -
                    s.r[0][1] * (s.r[1][0] * s.r[2][2] - s.r[1][2] * s.r[2][0]) +
                    s.r[0][2] * (s.r[1][0] * s.r[2][1] - s.r[1][1] * s.r[2][0]);
  if (!(dr > 0.0) || !std::isfinite(s.t[0] + s.t[1] + s.t[2])) return;
  s.known = true, s.frame = frame;
  std::copy(eye, eye + 3, s.eye);
  Space* slot = nullptr;
  for (Space& old : spaces_)
    if (old.known && Distance(old.t, s.t) < 2.0) slot = &old;
  if (slot) {
    double turn = 0.0;
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) turn = std::max(turn, std::abs(slot->r[i][j] - s.r[i][j]));
    s.steady = Distance(slot->t, s.t) < 0.05 && turn < 1e-3 ? slot->steady + 1 : 0;
  }
  const bool fresh = !slot;
  if (!slot)
    for (Space& old : spaces_)
      if (!slot || !old.known || (slot->known && old.frame < slot->frame)) slot = &old;
  *slot = s;
  if (fresh && told_spaces_ < 8) {
    ++told_spaces_;
    REXLOG_INFO("event: Christmas view (D605): frame {}: another space's camera, its origin in the world "
                "({:.1f}, {:.1f}, {:.1f})", frame, s.t[0], s.t[1], s.t[2]);
  }
}

bool ChristmasView::make(const weather::SceneTerrain* from, uint64_t frame, TerrainFrame& out) {
  // The terrain's partitions, and the one with the most draws.
  std::array<TerrainFrame::Partition, 8> terrain;
  uint32_t terrain_count = 0;
  const TerrainFrame::Partition* ref = nullptr;
  if (from) {
    uint32_t most = 0;
    terrain_count = uint32_t(std::min<size_t>(from->partition_count, std::min(from->partitions.size(), terrain.size())));
    for (uint32_t p = 0; p < terrain_count; ++p) {
      const weather::SceneCamera& camera = from->partitions[p];
      TerrainFrame::Partition& q = terrain[p];
      std::memcpy(q.wvp, camera.wvp, sizeof(q.wvp));
      std::copy(camera.ndc_scale, camera.ndc_scale + 3, q.ndc_scale);
      std::copy(camera.ndc_offset, camera.ndc_offset + 3, q.ndc_offset);
      q.viewport = camera.viewport;
      q.scissor = camera.scissor;
      if (!ref || from->partitions[p].draws > most) ref = &q, most = from->partitions[p].draws;
    }
    depth_func_ = from->depth_compare;
  }
  const Votes* const votes = votes_at(frame);
  if (ref) {
    double eye[3];
    if (Eye(ref->wvp, eye)) {
      std::copy(eye, eye + 3, eye_was_), eye_frame_ = frame, have_eye_ = true;
      for (uint32_t b = 0; votes && b < votes->band_count; ++b)
        for (uint32_t k = 0; k < votes->bands[b].count; ++k) {
          Camera cam;
          std::memcpy(cam, votes->bands[b].cams[k].data(), sizeof(cam));
          double e[3];
          if (Eye(cam, e) && Distance(e, eye) > 5.0) learn_space(ref->wvp, cam, e, frame);
        }
    }
  }
  // The game's own: the local soldier's camera (look.cpp), the surest when there is one (a cut, a new life).
  double game_eye[3];
  if (!ref && api::main_camera_eye(game_eye)) std::copy(game_eye, game_eye + 3, eye_was_), eye_frame_ = frame, have_eye_ = true;
  const uint64_t age = have_eye_ && frame > eye_frame_ ? frame - eye_frame_ : 0;
  const bool recent = have_eye_ && age <= 120;
  const double radius = std::min(30.0 + 3.0 * double(age), 120.0);
  // A listed camera is taken if its eye (moved out of a carrier's space, or as it is) is near the main view's.
  const auto pick = [&](const Camera cam, Camera use) {
    double e[3];
    if (!Eye(cam, e)) return false;
    Space* chosen = nullptr;
    Camera chosen_world;
    double chosen_off = 0.0, second_off = 1e30;
    for (Space& space : spaces_) {
      if (!space.known || space.steady < 30 || Distance(e, space.eye) > 150.0) continue;
      // cam times the space's move inverted (r transposed, -r^T t).
      double rt_t[3];
      for (int k = 0; k < 3; ++k)
        rt_t[k] = space.r[0][k] * space.t[0] + space.r[1][k] * space.t[1] + space.r[2][k] * space.t[2];
      Camera world;
      for (int row = 0; row < 4; ++row) {
        for (int j = 0; j < 3; ++j)
          world[row][j] =
              float(cam[row][0] * space.r[j][0] + cam[row][1] * space.r[j][1] + cam[row][2] * space.r[j][2]);
        world[row][3] = float(cam[row][3] - (cam[row][0] * rt_t[0] + cam[row][1] * rt_t[1] + cam[row][2] * rt_t[2]));
      }
      double w[3];
      if (!Eye(world, w)) continue;
      const double off = recent ? Distance(w, eye_was_) : Distance(e, space.eye);
      if (recent && off > radius) continue;
      if (chosen && off >= chosen_off) {
        second_off = std::min(second_off, off);
        continue;
      }
      if (chosen) second_off = chosen_off;
      chosen = &space, chosen_off = off;
      std::memcpy(chosen_world, world, sizeof(world));
    }
    // (Two carriers of one model have the same space: without the main view's eye, none if two are as near, 5 m apart.)
    if (chosen && (recent || second_off - chosen_off >= 5.0)) {
      std::memcpy(use, chosen_world, sizeof(chosen_world));
      std::copy(e, e + 3, chosen->eye);
      return true;
    }
    if (chosen) return false;
    return !recent || Distance(e, eye_was_) <= radius;
  };
  // Each depth range's camera with the most votes among those taken.
  std::array<TerrainFrame::Partition, 4> listed;
  std::array<uint32_t, 4> listed_votes{};
  uint32_t listed_count = 0;
  for (uint32_t b = 0; votes && b < votes->band_count; ++b) {
    const Band& band = votes->bands[b];
    uint32_t best = band.count;
    Camera best_cam;
    for (uint32_t k = 0; k < band.count; ++k) {
      if (best < band.count && band.votes[k] <= band.votes[best]) continue;
      Camera cam, use;
      std::memcpy(cam, band.cams[k].data(), sizeof(cam));
      std::memcpy(use, cam, sizeof(use));
      if (!pick(cam, use)) continue;
      best = k;
      std::memcpy(best_cam, use, sizeof(best_cam));
    }
    if (best == band.count) continue;
    listed_votes[listed_count] = band.votes[best];
    TerrainFrame::Partition& p = listed[listed_count++];
    p = band.part;
    std::memcpy(p.wvp, best_cam, sizeof(p.wvp));
  }
  if (!ref) {
    uint32_t most = 0;
    for (uint32_t p = 0; p < listed_count; ++p)
      if (!ref || listed_votes[p] > most) ref = &listed[p], most = listed_votes[p];
    double eye[3];
    if (ref && Eye(ref->wvp, eye)) std::copy(eye, eye + 3, eye_was_), eye_frame_ = frame, have_eye_ = true;
  }
  if (!ref) {
    if (recent && refused_++ < 8)
      REXLOG_INFO("event: Christmas view (D605): frame {}: no terrain, and no camera of the listed draws within {:.0f} m of the "
                  "main view's of {} frames ago: not drawn this frame", frame, radius, age);
    return false;
  }
  for (uint32_t p = 0; p < terrain_count; ++p)
    if (Same(terrain[p].wvp, ref->wvp)) learn_depth(terrain[p]);
  for (uint32_t p = 0; p < listed_count; ++p)
    if (Same(listed[p].wvp, ref->wvp)) learn_depth(listed[p]);

  out.depth_func = from ? from->depth_compare
                        : depth_func_ ? depth_func_
                        : votes && votes->depth_func ? votes->depth_func
                                                     : uint8_t(gfx::COMPARISON_FUNC_GREATER_EQUAL);
  out.partition_count = 0;
  for (uint32_t p = 0; p < terrain_count; ++p) out.partitions[out.partition_count++] = terrain[p];
  uint32_t made = 0;
  for (const Depth& d : depths_) {
    if (!d.known || out.partition_count >= out.partitions.size()) continue;
    bool have = false;
    for (uint32_t p = 0; p < out.partition_count; ++p)
      have |= SameRange(out.partitions[p].viewport, d.min_depth, d.max_depth);
    if (have) continue;
    TerrainFrame::Partition& q = out.partitions[out.partition_count++];
    q = TerrainFrame::Partition{};
    for (int r : {0, 1, 3}) std::memcpy(q.wvp[r], ref->wvp[r], sizeof(q.wvp[r]));
    for (int j = 0; j < 4; ++j) q.wvp[2][j] = d.a * ref->wvp[3][j];
    q.wvp[2][3] += d.b;
    q.viewport = ref->viewport;
    q.viewport.MinDepth = d.min_depth, q.viewport.MaxDepth = d.max_depth;
    q.scissor = ref->scissor;
    for (int i = 0; i < 3; ++i) q.ndc_scale[i] = d.ndc_scale[i], q.ndc_offset[i] = d.ndc_offset[i];
    ++made;
  }
  out.valid = out.partition_count > 0;
  if (out.valid && !from && told_ < 4) {
    ++told_;
    REXLOG_INFO("event: Christmas view (D427): frame {}: no terrain; {} partitions from the listed draws, {} made",
                frame, listed_count, made);
  }
  return out.valid;
}

}  // namespace bf::render::event
