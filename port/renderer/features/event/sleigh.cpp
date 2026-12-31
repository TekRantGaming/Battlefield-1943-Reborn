// SPDX-License-Identifier: MIT OR Apache-2.0
// See sleigh.h. From NativeXRenderer (MIT, LICENSE-NativeXRenderer beside this file). One thread, the one that draws.
#include "sleigh.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "models.h"

namespace bf::render::event {

namespace {

// Three rows of a world matrix that only turns and moves.
bool Rigid(const float* w) {
  for (int r = 0; r < 3; ++r)
    for (int q = r; q < 3; ++q) {
      const float d = w[r * 4] * w[q * 4] + w[r * 4 + 1] * w[q * 4 + 1] + w[r * 4 + 2] * w[q * 4 + 2];
      if (!(std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f)) return false;
    }
  return std::abs(w[3]) < 1e5f && std::abs(w[7]) < 1e5f && std::abs(w[11]) < 1e5f;
}

float Apart(const float* a, const float* b) {
  return std::abs(a[3] - b[3]) + std::abs(a[7] - b[7]) + std::abs(a[11] - b[11]);
}

}  // namespace

void Sleigh::planes(const float* constants, uint64_t frame) {
  api::note_bombers_drawn();  // for the sounds: bells and a laugh before the raid (christmas_audio.cpp)
  seen_ = frame;
  if (now_.frame != frame) {
    if (!now_.planes.empty()) last_ = now_;
    now_.planes.clear();
    now_.frame = frame;
  }
  // The instances' matrices from c17 on, three rows each, while they are rigid, head the same way as the first and fly
  // within 80 m of it (the formation's; past them, a draw's left over constants), at most eight.
  const float* const first = constants + 17 * 4;
  for (uint32_t k = 0; k < 8; ++k) {
    const float* const w = constants + (17 + 3 * k) * 4;
    if (!Rigid(w)) break;
    if (k > 0 && w[2] * first[2] + w[6] * first[6] + w[10] * first[10] < 0.9f) break;
    if (k > 0 && Apart(w, first) > 80.0f) break;
    Plane p;
    std::memcpy(p.rows, w, sizeof(p.rows));
    bool known = false;  // (the same plane drawn again: another pass, or a level of detail a frame behind, 0.7 m off)
    for (const Plane& o : now_.planes) known |= Apart(o.rows, w) < 4.0f;
    if (!known) now_.planes.push_back(p);
  }
}

const std::vector<Sleigh::Plane>* Sleigh::now(uint64_t frame) const {
  if (now_.frame + 1 >= frame && !now_.planes.empty()) return &now_.planes;
  if (last_.frame + 2 >= frame && !last_.planes.empty()) return &last_.planes;
  return nullptr;
}

// A rigid matrix from c16 to c47 whose place is in a plane's room, in the plane's axes: 12 m to each side (the B-25's
// wings span 20.6 m, the Ki-21's 22.5), 4 m up or down, 10 m ahead or behind (both 16 m long). Only a model's draw: the
// matrix is at its shader's world register or among its bones (D427).
bool Sleigh::part(const float* constants, uint64_t frame, uint8_t world, uint8_t bones) const {
  const std::vector<Plane>* const planes = now(frame);
  if (!planes) return false;
  for (uint32_t r = 16; r + 3 <= 48; ++r) {
    if (r != world && !(bones != 255 && r >= bones)) continue;
    const float* const w = constants + r * 4;
    bool near = false;
    for (const Plane& p : *planes)
      near |= std::abs(w[3] - p.rows[3]) < 13.0f && std::abs(w[7] - p.rows[7]) < 13.0f &&
              std::abs(w[11] - p.rows[11]) < 13.0f;
    if (!near || !Rigid(w)) continue;
    for (const Plane& p : *planes) {
      const float d[3] = {w[3] - p.rows[3], w[7] - p.rows[7], w[11] - p.rows[11]};
      const float x = p.rows[0] * d[0] + p.rows[4] * d[1] + p.rows[8] * d[2];
      const float y = p.rows[1] * d[0] + p.rows[5] * d[1] + p.rows[9] * d[2];
      const float z = p.rows[2] * d[0] + p.rows[6] * d[1] + p.rows[10] * d[2];
      if (std::abs(x) <= 12.0f && std::abs(y) <= 4.0f && std::abs(z) <= 10.0f) return true;
    }
  }
  return false;
}

void Sleigh::camera(const float* view_projection, const float place[3], const gfx::Viewport& viewport,
                    const gfx::Rect& scissor, const float ndc_scale[3], const float ndc_offset[3], uint8_t depth_func,
                    uint64_t frame) {
  if (camera_frame_ == frame || !now(frame)) return;
  // Taken if it takes the draw's own object into the view (w over 1 m, x and y within 1.5 w).
  float clip[4];
  for (int r = 0; r < 4; ++r) {
    const float* const row = view_projection + r * 4;
    clip[r] = row[0] * place[0] + row[1] * place[1] + row[2] * place[2] + row[3];
  }
  if (!(clip[3] > 1.0f && std::abs(clip[0]) < 1.5f * clip[3] && std::abs(clip[1]) < 1.5f * clip[3])) return;
  std::memcpy(camera_.wvp, view_projection, sizeof(camera_.wvp));
  camera_.viewport = viewport;
  camera_.scissor = scissor;
  for (int i = 0; i < 3; ++i) camera_.ndc_scale[i] = ndc_scale[i], camera_.ndc_offset[i] = ndc_offset[i];
  camera_depth_ = depth_func;
  camera_frame_ = frame;
}

bool Sleigh::camera_now(TerrainFrame& out, uint64_t frame) const {
  if (!camera_frame_ || camera_frame_ + 1 < frame) return false;
  out.valid = true;
  out.partition_count = 1;
  out.partitions[0] = camera_;
  out.depth_func = camera_depth_;
  return true;
}

bool Sleigh::bomb(const float* constants, uint64_t frame) {
  // Only the raid's: within 20 s of its planes' last draw (the bombs players drop share the texture).
  if (!seen_ || seen_ + 1200 < frame) return false;
  // The bomb's matrix: c16 to c18, after its view and projection, or else the first rigid one after.
  const float* w = Rigid(constants + 16 * 4) ? constants + 16 * 4 : nullptr;
  for (uint32_t r = 17; r + 3 <= 48 && !w; ++r)
    if (Rigid(constants + r * 4)) w = constants + r * 4;
  if (!w) return false;
  if (presents_frame_ != frame) {
    presents_last_ = std::move(presents_);
    presents_.clear();
    presents_frame_ = frame;
  }
  for (const Present& o : presents_)
    if (Apart(o.rows, w) < 0.2f) return true;
  if (presents_.size() >= 64) return true;
  Present p;
  std::memcpy(p.rows, w, sizeof(p.rows));
  p.spin = float(presents_.size());
  presents_.push_back(p);
  if (bombs_told_ < 2) {
    ++bombs_told_;
    REXLOG_INFO("event: Christmas sleigh (D423): a bomb as a present at ({:.1f}, {:.1f}, {:.1f})", w[3], w[7], w[11]);
  }
  return true;
}

void Sleigh::add(ChristmasModels& models, uint64_t frame) {
  if (box_ == -2) {
    box_ = models.Find("gift_box.glb");
    sleigh_ = models.Find("santa_sleigh.glb");
    deer_ = models.Find("reindeer.glb");
    nose_ = models.Find("red_nose.glb");
  }
  const float t = float(frame % 100000) / 60.0f;
  // The raid's bombs: presents, tumbling as they fall.
  std::vector<Present> presents;
  if (presents_frame_ + 2 >= frame) presents = presents_frame_ == frame ? presents_ : presents_last_;
  // NXR_XMAS_PRESENT_TEST (tests): one 8 m over each plane, drawn as its bombs' are.
  static const bool test_present = std::getenv("NXR_XMAS_PRESENT_TEST") != nullptr;
  if (test_present) {
    if (const std::vector<Plane>* const planes = now(frame))
      for (const Plane& plane : *planes) {
        Present p;
        std::memcpy(p.rows, plane.rows, sizeof(p.rows));
        for (int row = 0; row < 3; ++row) p.rows[row * 4 + 3] += plane.rows[row * 4 + 1] * 8.0f;
        p.spin = 0.0f;
        presents.push_back(p);
      }
  }
  if (box_ >= 0 && models.Ready(box_)) {
    static const float kColours[4][3] = {{0.34f, 0.005f, 0.006f},
                                         {0.02f, 0.16f, 0.04f},
                                         {0.03f, 0.06f, 0.30f},
                                         {0.55f, 0.55f, 0.58f}};  // (as the presents under the trees, D417)
    // The box is 0.37 m, its foot at 0: 4 times, its middle at the bomb's, turning about its up axis.
    static const float kSize = [] {
      const char* v = std::getenv("NXR_XMAS_PRESENT_SIZE");
      return v ? std::clamp(float(std::atof(v)), 0.5f, 50.0f) : 4.0f;
    }();
    for (const Present& p : presents) {
      const float a = t * 2.0f + p.spin, c = std::cos(a) * kSize, s = std::sin(a) * kSize;
      const float* const r = p.rows;
      float rows[12];
      for (int row = 0; row < 3; ++row) {
        rows[row * 4 + 0] = r[row * 4 + 0] * c - r[row * 4 + 2] * s;
        rows[row * 4 + 1] = r[row * 4 + 1] * kSize;
        rows[row * 4 + 2] = r[row * 4 + 0] * s + r[row * 4 + 2] * c;
        rows[row * 4 + 3] = r[row * 4 + 3] - r[row * 4 + 1] * 0.185f * kSize;
      }
      models.Add(box_, rows, kColours[int(p.spin) % 4], kTintRedTo, 0.0f);
    }
  }

  if (sleigh_ < 0 || deer_ < 0 || nose_ < 0) return;
  ready_ = models.Ready(sleigh_) && models.Ready(deer_) && models.Ready(nose_);
  if (!ready_) return;
  const Planes& f = now_.frame == frame && !now_.planes.empty() ? now_ : last_;
  if (f.frame + 2 < frame || f.planes.empty()) return;
  if (told_ < 3) {
    ++told_;
    REXLOG_INFO("event: Christmas sleigh (D423): frame {}: {} planes as sleighs, the first at ({:.1f}, {:.1f}, {:.1f})",
                frame, f.planes.size(), f.planes[0].rows[3], f.planes[0].rows[7], f.planes[0].rows[11]);
  }
  constexpr float kScale = 1.6f;  // (a team big enough to read from the raid's camera, 30 m and more behind)
  for (size_t i = 0; i < f.planes.size(); ++i) {
    const float* const r = f.planes[i].rows;
    // The plane's axes (its matrix's columns): x right, y up, z ahead.
    const float x[3] = {r[0], r[4], r[8]}, y[3] = {r[1], r[5], r[9]}, z[3] = {r[2], r[6], r[10]};
    const auto put = [&](int model, float lx, float ly, float lz, float s, const float* tint, float glow) {
      float rows[12];
      for (int row = 0; row < 3; ++row) {
        rows[row * 4 + 0] = x[row] * s, rows[row * 4 + 1] = y[row] * s, rows[row * 4 + 2] = z[row] * s;
        rows[row * 4 + 3] = r[row * 4 + 3] + (x[row] * lx + y[row] * ly + z[row] * lz) * kScale;
      }
      models.Add(model, rows, tint, kTintMultiply, glow);
    };
    // The team's middle at the plane: the sleigh 7.5 m behind it, the pairs ahead from 3.6 m in front of the sleigh
    // 2.6 m apart, a little higher each, bobbing as they run in the air.
    constexpr float kSleighZ = -7.5f;
    put(sleigh_, 0.0f, -0.9f, kSleighZ, kScale, nullptr, 0.0f);
    for (int k = 0; k < 4; ++k)
      for (int side = -1; side <= 1; side += 2) {
        const float bob = 0.10f * std::sin(t * 5.0f + float(k) * 1.3f + float(side) * 0.6f + float(i));
        put(deer_, 0.55f * side, -0.9f + 0.12f * float(k + 1) + bob, kSleighZ + 3.6f + 2.6f * float(k), kScale, nullptr,
            0.0f);
      }
    const float bob = 0.10f * std::sin(t * 5.0f + 6.0f + float(i));
    const float lead_y = -0.9f + 0.6f + bob, lead_z = kSleighZ + 3.6f + 2.6f * 4.0f;
    put(deer_, 0.0f, lead_y, lead_z, kScale, nullptr, 0.0f);
    static const float kRed[3] = {1.0f, 0.08f, 0.06f};
    put(nose_, 0.0f, lead_y + 1.64f, lead_z + 1.09f, kScale, kRed, 6.0f);
  }
}

}  // namespace bf::render::event
