// NativeXRenderer - D423: Santa's sleigh in place of the air raid's bombers (docs/CHRISTMAS-EVENT.md piece 9).
//
// The raid's bombers are one draw of their body texture (christmas_look.h kXmasBomberUS, kXmasBomberJP), the planes
// its instances: each one's world matrix three rows of its vertex shader's constants from c17 (c17, c20, c23 for the
// three of a raid; run xl42). While the event is on that draw is left out (DrawPath), its planes' matrices kept here,
// and in the Christmas models' pass (christmas_models.h) each plane is Santa in his sleigh with nine reindeer ahead
// (four pairs and the lead one with his glowing red nose), on the plane's path and heading, the team's middle where the
// plane is. The models: tools/xmas_models.py (santa_sleigh, reindeer, red_nose).
//
// With the planes go the draws whose matrix is in a plane's room (ChristmasBomberPart: its propellers and glass, drawn
// on their own, and its shadows), and their bombs are presents (ChristmasBombPlace: the gift box at each bomb's matrix,
// c16 to c18, turning as it falls). Where no terrain is drawn (the raid's camera over the sea) the models' pass takes
// the bombers' camera (ChristmasRaidCamera: their view-projection, c12 to c15, and viewport).

#include <fmt/format.h>
#include <rex/logging.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "DeviceContext.h"
#include "christmas_look.h"
#include "christmas_models.h"
#include "terrain.h"

namespace native_x_renderer {

namespace {

struct Plane {
  float rows[12];
};
struct Planes {
  uint64_t frame = 0;
  std::vector<Plane> planes;
};
std::mutex g_mutex;
Planes g_now, g_last;
uint64_t g_plane_seen = 0;  // (the frame a raid's plane was last drawn)
bool g_ready = false;  // the sleigh's models are loaded (the bombers left out only then)
uint32_t g_told = 0;

}  // namespace

bool ChristmasSleighReady() { return g_ready; }

void ChristmasBomberPlanes(const float* constants, uint64_t frame) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_plane_seen = frame;
  if (g_now.frame != frame) {
    if (!g_now.planes.empty()) g_last = g_now;
    g_now.planes.clear();
    g_now.frame = frame;
  }
  // The instances' matrices from c17 on, three rows each, while they are rigid, head the same way as the first and fly
  // within 80 m of it (the formation's; past them, a draw's left-over constants), at most eight.
  const float* first = constants + 17 * 4;
  for (uint32_t k = 0; k < 8; ++k) {
    const float* w = constants + (17 + 3 * k) * 4;
    bool rigid = true;
    for (int r = 0; r < 3 && rigid; ++r)
      for (int q = 0; q < 3 && rigid; ++q) {
        const float d = w[r * 4] * w[q * 4] + w[r * 4 + 1] * w[q * 4 + 1] + w[r * 4 + 2] * w[q * 4 + 2];
        rigid = std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f;
      }
    if (!rigid || !(std::abs(w[3]) < 1e5f && std::abs(w[7]) < 1e5f && std::abs(w[11]) < 1e5f)) break;
    if (k > 0 && w[2] * first[2] + w[6] * first[6] + w[10] * first[10] < 0.9f) break;
    if (k > 0 && std::abs(w[3] - first[3]) + std::abs(w[7] - first[7]) + std::abs(w[11] - first[11]) > 80.0f) break;
    Plane p;
    std::memcpy(p.rows, w, sizeof(p.rows));
    bool known = false;  // (the same plane drawn again: another pass, or a level of detail a frame behind, 0.7 m off)
    for (const Plane& o : g_now.planes)
      known |= std::abs(o.rows[3] - w[3]) + std::abs(o.rows[7] - w[7]) + std::abs(o.rows[11] - w[11]) < 4.0f;
    if (!known) g_now.planes.push_back(p);
  }
}

namespace {

// The planes of this frame or the one before (none once the raid is over).
const std::vector<Plane>* PlanesNow(uint64_t frame) {
  if (g_now.frame + 1 >= frame && !g_now.planes.empty()) return &g_now.planes;
  if (g_last.frame + 2 >= frame && !g_last.planes.empty()) return &g_last.planes;
  return nullptr;
}

bool Rigid(const float* w) {
  for (int r = 0; r < 3; ++r)
    for (int q = r; q < 3; ++q) {
      const float d = w[r * 4] * w[q * 4] + w[r * 4 + 1] * w[q * 4 + 1] + w[r * 4 + 2] * w[q * 4 + 2];
      if (!(std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f)) return false;
    }
  return std::abs(w[3]) < 1e5f && std::abs(w[7]) < 1e5f && std::abs(w[11]) < 1e5f;
}

struct Present {
  float rows[12];
  float spin;
};
std::vector<Present> g_presents_now, g_presents_last;
uint64_t g_presents_frame = 0;
uint32_t g_shadow_told = 0, g_bomb_told = 0;
TerrainFrame g_camera;  // (the bombers' camera: its one partition, its depth test)
uint64_t g_camera_frame = 0;
uint32_t g_camera_told = 0;

}  // namespace

bool ChristmasBomberPart(const float* constants, uint32_t index_count, uint64_t frame, uint64_t vertex_shader,
                         uint8_t world, uint8_t bones, bool any) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const std::vector<Plane>* planes = PlanesNow(frame);
  if (!planes) return false;
  static uint32_t not_a_model_told = 0;  // D427 (the left out draws that were not a model's)
  // A rigid matrix from c16 to c47 (c17 in the planes' parts' draws, c17, c20, c23 in their shadows', which may start
  // with others: run xl48) whose place is in a plane's room, in the plane's axes: 12 m to each side (the B-25's wings
  // span 20.6 m, the Ki-21's 22.5), 4 m up or down, 10 m ahead or behind (both 16 m long).
  for (uint32_t r = 16; r + 3 <= 48; ++r) {
    const float* w = constants + r * 4;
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
      if (std::abs(x) > 12.0f || std::abs(y) > 4.0f || std::abs(z) > 10.0f) continue;
      const bool model = r == world || (bones != 255 && r >= bones);  // D427
      if (!model) {
        if (not_a_model_told < 8) {
          ++not_a_model_told;
          REXLOG_INFO("[native_x_renderer] Christmas sleigh (D427): a draw that is not a model's (vertex shader {:016X}, "
                      "{} indices) has a matrix in a plane's room at c{}: {}",
                      vertex_shader, index_count, r, any ? "left out (NXR_XMAS_BOMBER_PART_OLD)" : "drawn");
        }
        if (!any) continue;
      }
      if (g_shadow_told < 12 && std::getenv("NXR_XMAS_HUT_LOG")) {
        ++g_shadow_told;
        REXLOG_INFO(
            "[native_x_renderer] Christmas sleigh (D423): a plane's part left out: {} indices at ({:.1f}, {:.1f}, "
            "{:.1f}) in its axes, its matrix at c{}",
            index_count, x, y, z, r);
      }
      return true;
    }
  }
  return false;
}

void ChristmasRaidCamera(const float* constants, const Diligent::Viewport& viewport, const Diligent::Rect& scissor,
                         const float ndc_scale[3], const float ndc_offset[3], uint8_t depth_func, uint32_t world,
                         uint64_t frame) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_camera_frame == frame || !PlanesNow(frame)) return;
  // The view-projection: c12 to c15, as the bombs' draws have it before their matrix at c16 (run xl52; clip = row .
  // (place, 1)), if it takes the draw's own object (its matrix at c<world>) into the view (w over 1 m, x and y within
  // 1.5 w; its z is the depth partitions', run xl53: over w).
  const float* at = constants + world * 4;
  const float place[3] = {at[3], at[7], at[11]};
  constexpr uint32_t kBase = 12;
  float clip[4];
  for (int r = 0; r < 4; ++r) {
    const float* row = constants + (kBase + r) * 4;
    clip[r] = row[0] * place[0] + row[1] * place[1] + row[2] * place[2] + row[3];
  }
  if (!(clip[3] > 1.0f && std::abs(clip[0]) < 1.5f * clip[3] && std::abs(clip[1]) < 1.5f * clip[3])) {
    if (g_camera_told < 4 && std::getenv("NXR_XMAS_HUT_LOG")) {
      ++g_camera_told;
      REXLOG_INFO("[native_x_renderer] Christmas sleigh (D423): c12 to c15 do not take the draw's object into the view "
                  "(clip {:.1f} {:.1f} {:.1f} {:.1f})", clip[0], clip[1], clip[2], clip[3]);
    }
    return;
  }
  TerrainFrame::Partition& part = g_camera.partitions[0];
  std::memcpy(part.wvp, constants + kBase * 4, sizeof(part.wvp));
  part.viewport = viewport;
  part.scissor = scissor;
  for (int i = 0; i < 3; ++i) part.ndc_scale[i] = ndc_scale[i], part.ndc_offset[i] = ndc_offset[i];
  part.draws = 1;
  g_camera.depth_func = depth_func;
  g_camera.partition_count = 1;
  g_camera.valid = true;
  g_camera_frame = frame;
}

bool ChristmasRaidCameraNow(TerrainFrame* out, uint64_t frame) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_camera_frame + 1 < frame || !g_camera.valid) return false;
  out->valid = true;
  out->partition_count = 1;
  out->partitions[0] = g_camera.partitions[0];
  out->depth_func = g_camera.depth_func;
  return true;
}

bool ChristmasBombPlace(const float* constants, uint64_t frame) {
  // The bomb's matrix: c16 to c18, after its view-projection (run xl52); or else the first rigid one after.
  {  // (only the raid's: within 20 s of its planes' last draw. The bombs players drop share the texture: not tried.)
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_plane_seen || g_plane_seen + 1200 < frame) return false;
  }
  const float* w = Rigid(constants + 16 * 4) ? constants + 16 * 4 : nullptr;
  for (uint32_t r = 17; r < 48 && !w; ++r)
    if (Rigid(constants + r * 4)) w = constants + r * 4;
  if (!w) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_presents_frame != frame) {
    g_presents_last = std::move(g_presents_now);
    g_presents_now.clear();
    g_presents_frame = frame;
  }
  for (const Present& o : g_presents_now)
    if (std::abs(o.rows[3] - w[3]) + std::abs(o.rows[7] - w[7]) + std::abs(o.rows[11] - w[11]) < 0.2f) return true;
  if (g_presents_now.size() >= 64) return true;
  Present p;
  std::memcpy(p.rows, w, sizeof(p.rows));
  p.spin = float(g_presents_now.size());
  g_presents_now.push_back(p);
  if (g_bomb_told < 2 || (std::getenv("NXR_XMAS_HUT_LOG") && frame % 30 == 0 && g_presents_now.size() == 1)) {
    ++g_bomb_told;
    REXLOG_INFO(
        "[native_x_renderer] Christmas sleigh (D423): a bomb as a present at ({:.1f}, {:.1f}, {:.1f}), its "
        "matrix at c{}",
        w[3], w[7], w[11], uint32_t((w - constants) / 4));
  }
  return true;
}

void ChristmasSleighsAdd(ChristmasModels& models, uint64_t frame) {
  // The raid's bombs: presents, tumbling as they fall.
  {
    static const int box = models.Find("gift_box.glb");
    std::vector<Present> presents;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (g_presents_frame + 2 >= frame) presents = g_presents_frame == frame ? g_presents_now : g_presents_last;
      // NXR_XMAS_PRESENT_TEST (tests): one 8 m over each plane, drawn as its bombs' are (the raid's cameras lose a
      // falling bomb within a second or two, the game's own as these; run xl57).
      if (std::getenv("NXR_XMAS_PRESENT_TEST"))
        if (const std::vector<Plane>* planes = PlanesNow(frame))
          for (const Plane& pl : *planes) {
            Present p;
            std::memcpy(p.rows, pl.rows, sizeof(p.rows));
            for (int row = 0; row < 3; ++row) p.rows[row * 4 + 3] += pl.rows[row * 4 + 1] * 8.0f;
            p.spin = 0.0f;
            presents.push_back(p);
          }
    }
    if (box >= 0 && models.Ready(box)) {
      static const float kColours[4][3] = {{0.34f, 0.005f, 0.006f},
                                           {0.02f, 0.16f, 0.04f},
                                           {0.03f, 0.06f, 0.30f},
                                           {0.55f, 0.55f, 0.58f}};  // (as the presents under the trees, D417)
      const float t = float(frame % 100000) / 60.0f;
      for (const Present& p : presents) {
        // (the box is 0.37 m, its foot at 0: 4 times, 1.5 m, a little over a bomb's size, its middle at the bomb's;
        // turning about its up axis. NXR_XMAS_PRESENT_SIZE: another, for tests)
        static const float kSize = [] {
          const char* v = std::getenv("NXR_XMAS_PRESENT_SIZE");
          return v ? std::clamp(float(std::atof(v)), 0.5f, 50.0f) : 4.0f;
        }();
        const float a = t * 2.0f + p.spin, c = std::cos(a) * kSize, s = std::sin(a) * kSize;
        const float* r = p.rows;
        float rows[12];
        for (int row = 0; row < 3; ++row) {
          rows[row * 4 + 0] = r[row * 4 + 0] * c - r[row * 4 + 2] * s;
          rows[row * 4 + 1] = r[row * 4 + 1] * kSize;
          rows[row * 4 + 2] = r[row * 4 + 0] * s + r[row * 4 + 2] * c;
          rows[row * 4 + 3] = r[row * 4 + 3] - r[row * 4 + 1] * 0.185f * kSize;
        }
        models.Add(box, rows, kColours[int(p.spin) % 4], kTintRedTo, 0.0f);
      }
    }
  }

  static const int sleigh = models.Find("santa_sleigh.glb");
  static const int deer = models.Find("reindeer.glb");
  static const int nose = models.Find("red_nose.glb");
  if (sleigh < 0 || deer < 0 || nose < 0) return;
  g_ready = models.Ready(sleigh) && models.Ready(deer) && models.Ready(nose);
  if (!g_ready) return;
  std::vector<Plane> planes;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const Planes& f = g_now.frame == frame && !g_now.planes.empty() ? g_now : g_last;
    if (f.frame + 2 < frame) return;
    planes = f.planes;
  }
  if (planes.empty()) return;
  if (g_told < 3 || (std::getenv("NXR_XMAS_HUT_LOG") && frame % 120 == 0)) {
    ++g_told;
    REXLOG_INFO(
        "[native_x_renderer] Christmas sleigh (D423): frame {}: {} planes as sleighs, the first at ({:.1f}, "
        "{:.1f}, {:.1f})",
        frame, planes.size(), planes[0].rows[3], planes[0].rows[7], planes[0].rows[11]);
  }
  constexpr float kScale = 1.6f;  // (a team big enough to read from the raid's camera, 30 m and more behind)
  const float t = float(frame % 100000) / 60.0f;
  for (size_t i = 0; i < planes.size(); ++i) {
    const float* r = planes[i].rows;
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
    // The team's middle at the plane: the sleigh 7.5 m behind it, the pairs ahead from 3.4 m in front of the sleigh
    // 2.6 m apart, a little higher each (they pull up and forward), bobbing as they run in the air.
    constexpr float kSleighZ = -7.5f;
    put(sleigh, 0.0f, -0.9f, kSleighZ, kScale, nullptr, 0.0f);
    for (int k = 0; k < 4; ++k)
      for (int side = -1; side <= 1; side += 2) {
        const float bob = 0.10f * std::sin(t * 5.0f + float(k) * 1.3f + float(side) * 0.6f + float(i));
        put(deer, 0.55f * side, -0.9f + 0.12f * float(k + 1) + bob, kSleighZ + 3.6f + 2.6f * float(k), kScale, nullptr,
            0.0f);
      }
    const float bob = 0.10f * std::sin(t * 5.0f + 6.0f + float(i));
    const float lead_y = -0.9f + 0.6f + bob, lead_z = kSleighZ + 3.6f + 2.6f * 4.0f;
    put(deer, 0.0f, lead_y, lead_z, kScale, nullptr, 0.0f);
    static const float kRed[3] = {1.0f, 0.08f, 0.06f};
    put(nose, 0.0f, lead_y + 1.64f, lead_z + 1.09f, kScale, kRed, 6.0f);
  }
}

}  // namespace native_x_renderer
