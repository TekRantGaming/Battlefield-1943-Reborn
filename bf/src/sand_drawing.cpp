// The Leotseil sand drawing on Wake Island (TekRantGaming, 15 Dec 2026): "honor a YouTuber that has spent years playing
// Battlefield 1943 ... their name to be inscribed into the sand on the coordinates that I was stood on, and for their
// logo to be in the sand as well ... no colour. As if someone's dragged a stick in the ground or used their finger."
// He chose design 1 of three (tools/sand_drawing/sand.py): the logo (a d-pad with an L), then the name in handwriting,
// underlined, about 8 m along the shore and 5 m up the beach on the island's east side, 2.5 m inland from where he stood
// (the spot marker, spot_mark.cpp), reading the way he faced.
//
// While Wake Island (or Wake Island Frozen, whose beach is the same) is loaded, a player's game gives the renderer the
// drawing (native_x_renderer::SetGroundDecal, its ground_decal.h): a mesh of 25 cm squares on the beach's own heights
// (Wake Island's heightfield round it, in sand_drawing_lines.inc) 5 cm over them, and a texture made here from the
// strokes' centrelines (the same .inc, tools/sand_drawing/export.py) as sand.py draws them: a rounded groove the width
// of a finger, the pushed aside sand as a low ragged rim, a few crumbs, the turned up sand a little darker inside. The
// renderer lights that shape with the sky's sun over the game's own sand. Nothing changes the level, its physics or the
// server; a server never makes it. bf_sand_drawing = false turns it off.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "level_variants.h"

REXCVAR_DEFINE_BOOL(bf_sand_drawing, true, "BF1943", "The sand drawing on Wake Island's east beach");
REXCVAR_DECLARE(bool, server);

namespace bf1943 {
namespace {

#include "sand_drawing_lines.inc"

uint32_t Hash(int32_t x, int32_t y, uint32_t seed) {
  uint32_t h = uint32_t(x) * 0x8DA6B343u ^ uint32_t(y) * 0xD8163841u ^ seed * 0xCB1AB31Fu;
  h ^= h >> 13, h *= 0x5BD1E995u, h ^= h >> 15;
  return h;
}
float Rand(int32_t x, int32_t y, uint32_t seed) { return float(Hash(x, y, seed) & 0xFFFFFF) / float(0xFFFFFF); }
// Smooth value noise, about -1 to 1, features `scale` texels apart.
float Noise(float x, float y, float scale, uint32_t seed) {
  const float fx = x / scale, fy = y / scale;
  const int32_t ix = int32_t(std::floor(fx)), iy = int32_t(std::floor(fy));
  const float tx = fx - float(ix), ty = fy - float(iy);
  const float ux = tx * tx * (3 - 2 * tx), uy = ty * ty * (3 - 2 * ty);
  const float a = Rand(ix, iy, seed), b = Rand(ix + 1, iy, seed), c = Rand(ix, iy + 1, seed), d = Rand(ix + 1, iy + 1, seed);
  return 2.0f * ((a + (b - a) * ux) + ((c + (d - c) * ux) - (a + (b - a) * ux)) * uy) - 1.0f;
}

// The texture: sand.py's grooves (its 1600 px design at 0.64 of the size: its lengths times 0.64).
std::vector<uint8_t> MakeTexture() {
  constexpr int W = kWidth, H = kHeight;
  constexpr float kScale = 0.64f;
  constexpr float kRadius = 7.5f * kScale;     // the groove's half width: about 3.7 cm
  constexpr float kDepth = 6.0f, kRidge = 2.6f;  // sand.py's heights (its own units)
  constexpr float kReach = kRadius * 3.2f;
  std::vector<float> dist(size_t(W) * H, 1e9f);
  const int reach = int(std::ceil(kReach));
  for (const auto& run : kRuns)
    for (int c = run[1]; c <= run[2]; ++c) {
      const int r = run[0];
      for (int dy = -reach; dy <= reach; ++dy) {
        const int y = r + dy;
        if (y < 0 || y >= H) continue;
        for (int dx = -reach; dx <= reach; ++dx) {
          const int x = c + dx;
          if (x < 0 || x >= W) continue;
          float& d = dist[size_t(y) * W + x];
          d = std::min(d, std::sqrt(float(dx * dx + dy * dy)));
        }
      }
    }
  std::vector<float> h(size_t(W) * H, 0.0f), t(size_t(W) * H, 99.0f);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      const size_t i = size_t(y) * W + x;
      if (dist[i] > kReach) continue;
      // The edge made ragged, the pressure along the stroke a little uneven (sand.py: noise at 5, 25 and 90 px).
      const float d = std::max(0.0f, dist[i] + (Noise(x, y, 5 * kScale, 22) * 1.3f + Noise(x, y, 25 * kScale, 23)) * 1.2f);
      const float press = 0.8f + 0.25f * Noise(x, y, 90 * kScale, 21) * 1.4f;
      const float q = d / kRadius;
      t[i] = q;
      const float trough = q < 1 ? (1 - q * q) * kDepth * press : 0.0f;
      const float rim = std::exp(-((q - 1.25f) / 0.35f) * ((q - 1.25f) / 0.35f)) * kRidge * press *
                        (0.6f + 0.5f * std::abs(Noise(x, y, 12 * kScale, 24) * 1.4f));
      h[i] = -trough + rim + (Rand(x, y, 31) - 0.5f) * 1.1f;  // (and the sand's grains)
      if (q > 0.9f && q < 2.6f && Rand(x, y, 32) < 0.03f) h[i] += 3.5f;  // a crumb thrown aside
    }
  // Softened a little (sand.py's blur of 0.8 px), then the normal from the slopes (per sand.py px: its 2.2 up).
  std::vector<float> s(h.size());
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      float sum = 0, wsum = 0;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          const int xx = std::clamp(x + dx, 0, W - 1), yy = std::clamp(y + dy, 0, H - 1);
          const float w = (dx ? 1.0f : 2.0f) * (dy ? 1.0f : 2.0f);
          sum += h[size_t(yy) * W + xx] * w, wsum += w;
        }
      s[size_t(y) * W + x] = sum / wsum;
    }
  std::vector<uint8_t> rgba(size_t(W) * H * 4);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      const size_t i = size_t(y) * W + x;
      const float gx = (s[size_t(y) * W + std::min(x + 1, W - 1)] - s[size_t(y) * W + std::max(x - 1, 0)]) * 0.5f * kScale;
      const float gy = (s[size_t(std::min(y + 1, H - 1)) * W + x] - s[size_t(std::max(y - 1, 0)) * W + x]) * 0.5f * kScale;
      const float len = std::sqrt(gx * gx + gy * gy + 2.2f * 2.2f);
      const float nu = -gx / len, nv = -gy / len;
      const float inside = std::clamp(1.15f - t[i], 0.0f, 1.0f) * 0.55f;
      const float shade = 1.0f - 0.33f * inside;  // (sand.py's damp sand: 0.82 of the dry; a little more in the game)
      const float strength = std::clamp(3.0f - t[i], 0.0f, 1.0f);
      uint8_t* p = &rgba[i * 4];
      p[0] = uint8_t(std::lround(std::clamp(nu * 0.5f + 0.5f, 0.0f, 1.0f) * 255));
      p[1] = uint8_t(std::lround(std::clamp(nv * 0.5f + 0.5f, 0.0f, 1.0f) * 255));
      p[2] = uint8_t(std::lround(shade * 255));
      p[3] = uint8_t(std::lround(strength * 255));
    }
  return rgba;
}

// Wake Island's ground at x, z (the heightfield's samples round the drawing, between them as the terrain is).
float Ground(float x, float z) {
  const double c = (x - kBoxMin) / kCell - kCol0, r = (z - kBoxMin) / kCell - kRow0;
  const int c0 = std::clamp(int(std::floor(c)), 0, kCols - 2), r0 = std::clamp(int(std::floor(r)), 0, kRows - 2);
  const double fc = std::clamp(c - c0, 0.0, 1.0), fr = std::clamp(r - r0, 0.0, 1.0);
  auto at = [](int rr, int cc) { return kY0 + double(kGround[rr][cc]) / 65535.0 * (kY1 - kY0); };
  const double a = at(r0, c0) + (at(r0, c0 + 1) - at(r0, c0)) * fc;
  const double b = at(r0 + 1, c0) + (at(r0 + 1, c0 + 1) - at(r0 + 1, c0)) * fc;
  return float(a + (b - a) * fr);
}

// The mesh: 25 cm squares over the drawing, each corner 5 cm over the ground; x, y, z, u, v per vertex.
std::vector<float> MakeMesh() {
  // (The renderer lays it on the terrain it draws, 4 cm over it; these heights are its fallback.)
  constexpr float kStep = 0.25f, kOver = 0.05f;
  const int nu = int(std::lround(kSpanRight / kStep)), nv = int(std::lround(kSpanUp / kStep));
  auto vertex = [](std::vector<float>& out, float u, float v) {
    const float along = (u - 0.5f) * kSpanRight, up = (0.5f - v) * kSpanUp;
    const float x = kMiddle[0] + kRight[0] * along + kUp[0] * up, z = kMiddle[1] + kRight[1] * along + kUp[1] * up;
    const float q[5] = {x, Ground(x, z) + kOver, z, u, v};
    out.insert(out.end(), q, q + 5);
  };
  std::vector<float> out;
  for (int j = 0; j < nv; ++j)
    for (int i = 0; i < nu; ++i) {
      const float u0 = float(i) / nu, u1 = float(i + 1) / nu, v0 = float(j) / nv, v1 = float(j + 1) / nv;
      vertex(out, u0, v0), vertex(out, u1, v0), vertex(out, u1, v1);
      vertex(out, u0, v0), vertex(out, u1, v1), vertex(out, u0, v1);
    }
  return out;
}

std::atomic<int> g_given{-1};  // -1 never said, 0 none, 1 given

void Give(bool on) {
  if (!on) {
    native_x_renderer::SetGroundDecal(nullptr);
    return;
  }
  static std::vector<uint8_t> texture;
  static std::vector<float> mesh;
  if (texture.empty()) {
    const auto from = std::chrono::steady_clock::now();
    texture = MakeTexture();
    mesh = MakeMesh();
    REXLOG_INFO("BF sand drawing: made in {} ms ({} strokes' runs, {} vertices)",
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count(),
                kRunCount, mesh.size() / 5);
  }
  native_x_renderer::GroundDecal d;
  d.vertices = mesh.data(), d.vertex_count = uint32_t(mesh.size() / 5);
  d.rgba = texture.data(), d.width = kWidth, d.height = kHeight;
  d.right[0] = kRight[0], d.right[1] = kRight[1], d.up[0] = kUp[0], d.up[1] = kUp[1];
  d.fade_from = 45.0f, d.fade_to = 70.0f;
  native_x_renderer::SetGroundDecal(&d);
}

}  // namespace

// The game's thread (auto_join.cpp's pad read): twice a second, the drawing given while Wake Island is loaded.
void SandDrawingTick() {
  if (REXCVAR_GET(server)) return;
  static auto last = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::milliseconds(500)) return;
  last = now;
  std::string level = LastLevelFolder();
  std::transform(level.begin(), level.end(), level.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  const bool on = REXCVAR_GET(bf_sand_drawing) && (level == "wake_island_s" || level == "wake_island_frozen");
  if (g_given.exchange(on ? 1 : 0) != (on ? 1 : 0)) {
    REXLOG_INFO("BF sand drawing: {}", on ? "Wake Island: on its east beach" : "not this level");
    Give(on);
  }
}

}  // namespace bf1943
