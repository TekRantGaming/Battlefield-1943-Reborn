// See sky_camera.h. NativeXRenderer 0.4.8.12's (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "sky_camera.h"

#include <algorithm>
#include <cmath>

#include "../../api/api.h"

namespace bf::render::weather {

bool inverse_xyw(const float m[4][4], double inv[3][3]) {
  const double a[3][3] = {{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[3][0], m[3][1], m[3][2]}};
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                     a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (!(std::abs(det) > 1e-12)) return false;
  inv[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det;
  inv[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
  inv[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
  inv[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
  inv[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
  inv[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
  inv[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det;
  inv[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
  inv[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
  return true;
}

namespace {

void take_rows(const float m[4][4], const double inv[3][3], Sky::Inputs& in) {
  constexpr int kRow[3] = {0, 1, 3};
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) in.inverse[r][c] = float(inv[r][c]), in.forward[r][c] = m[kRow[r]][c];
  }
}

}  // namespace

bool sky_camera(const SceneCamera& camera, uint32_t width, uint32_t height, Sky::Inputs& in) {
  const gfx::Viewport& vp = camera.viewport;
  double inv[3][3];
  if (!(vp.Width > 0.0f) || !(vp.Height > 0.0f) || camera.ndc_scale[0] == 0.0f || camera.ndc_scale[1] == 0.0f ||
      !inverse_xyw(camera.wvp, inv)) {
    return false;
  }
  take_rows(camera.wvp, inv, in);
  const double t[3] = {camera.wvp[0][3], camera.wvp[1][3], camera.wvp[3][3]};
  for (int r = 0; r < 3; ++r) {
    in.inverse_t[r] = float(t[r]);
    in.eye[r] = float(-(inv[r][0] * t[0] + inv[r][1] * t[1] + inv[r][2] * t[2]));
  }
  in.width = width, in.height = height;
  in.to_ndc[0] = float(width) * 2.0f / (vp.Width * camera.ndc_scale[0]);
  in.to_ndc[1] = -float(height) * 2.0f / (vp.Height * camera.ndc_scale[1]);
  in.to_ndc[2] = (-vp.TopLeftX * 2.0f / vp.Width - 1.0f - camera.ndc_offset[0]) / camera.ndc_scale[0];
  in.to_ndc[3] = (vp.TopLeftY * 2.0f / vp.Height + 1.0f - camera.ndc_offset[1]) / camera.ndc_scale[1];
  return true;
}

bool dome_camera(const float m[4][4], Sky::Inputs& in) {
  double inv[3][3];
  if (!inverse_xyw(m, inv)) return false;
  take_rows(m, inv, in);
  return true;
}

void room_depth(const SceneTerrain& terrain, Sky::Inputs& in) {
  in.room_depth[0] = in.room_depth[1] = in.room_depth[2] = 0.0f;
  const SceneTerrain::Partition* farthest = nullptr;
  const auto top = [](const SceneTerrain::Partition& q) { return std::max(q.viewport.MinDepth, q.viewport.MaxDepth); };
  for (uint32_t p = 0; p < terrain.partition_count && p < terrain.partitions.size(); ++p) {
    if (!farthest || top(terrain.partitions[p]) < top(*farthest)) farthest = &terrain.partitions[p];
  }
  if (!farthest || farthest->ndc_scale[2] == 0.0f) return;
  const float(*m)[4] = farthest->wvp;
  const double ww = double(m[3][0]) * m[3][0] + double(m[3][1]) * m[3][1] + double(m[3][2]) * m[3][2];
  if (ww < 1e-20) return;
  const double a = (double(m[2][0]) * m[3][0] + double(m[2][1]) * m[3][1] + double(m[2][2]) * m[3][2]) / ww;
  const double b = double(m[2][3]) - a * m[3][3];
  const double range = double(farthest->viewport.MaxDepth) - farthest->viewport.MinDepth;
  const double near = range * farthest->ndc_scale[2] * b;
  const double base =
      farthest->viewport.MinDepth + range * (double(farthest->ndc_scale[2]) * a + farthest->ndc_offset[2]);
  const float from = top(*farthest);
  if (!std::isfinite(near) || !std::isfinite(base) || !(near > 0.05 && near < 0.2) || !(std::abs(base) < 1e-3) ||
      !(from > 0.0f && from < 0.05f)) {
    return;
  }
  in.room_depth[0] = float(near), in.room_depth[1] = float(base), in.room_depth[2] = from;
}

void EyeTrack::track(float eye[3], bool fresh) {
  const auto now = std::chrono::steady_clock::now();
  const float dt = known_ ? std::chrono::duration<float>(now - at_).count() : 0.0f;
  if (fresh) {
    if (known_ && dt > 1e-4f && dt < 0.5f) {
      for (int i = 0; i < 3; ++i) {
        const float v = (eye[i] - last_[i]) / dt;
        speed_[i] = std::abs(v) < 400.0f ? speed_[i] + (v - speed_[i]) * std::min(1.0f, dt * 8.0f) : 0.0f;
      }
    } else {
      speed_[0] = speed_[1] = speed_[2] = 0.0f;
    }
    for (int i = 0; i < 3; ++i) last_[i] = eye[i];
    at_ = now, known_ = true;
  } else if (known_ && dt < 20.0f) {
    for (int i = 0; i < 3; ++i) eye[i] = last_[i] + speed_[i] * dt;
  }
}

void note_listener(const float eye[3], const float rows[3][3]) { api::NoteListenerView(eye, rows[0], rows[2]); }

}  // namespace bf::render::weather
