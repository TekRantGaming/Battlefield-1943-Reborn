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
//
// Ours (TekRantGaming, 30 Dec 2026): four more names on that beach, each at a spot he marked with F4 and in the design he
// chose: Charles & Daniel, Anthoni R Easterwood, TekRantGaming and ZALIAS (TM). Under the third lies a code to scan, its
// dark squares dug out and wet. Their strokes and places are in <bf/reborn/sand_names.inc>.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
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

namespace leotseil {
#include "sand_drawing_lines.inc"
}
#include <bf/reborn/sand_names.inc>

// Ours: what a drawing is made of; it was one, now there are five.
struct Drawing {
  int width, height;                 // texels
  float span_right, span_up;         // metres
  const float *middle, *up, *right;  // x, z
  const int16_t (*runs)[3];
  int run_count;
  float thick;                       // a stroke's width, 1: a finger's
  float damp;                        // how much darker the turned up sand is
  float (*ground)(float x, float z);
  const uint32_t* code = nullptr;    // the squares to scan, a row a word
  int code_squares = 0, code_cell = 0, code_x = 0, code_y = 0;
};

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
std::vector<uint8_t> MakeTexture(const Drawing& drawing) {
  const int W = drawing.width, H = drawing.height;
  constexpr float kScale = 0.64f;
  const float kRadius = 7.5f * kScale * drawing.thick;  // the groove's half width: about 3.7 cm
  constexpr float kDepth = 6.0f, kRidge = 2.6f;  // sand.py's heights (its own units)
  const float kReach = kRadius * 3.2f;
  std::vector<float> dist(size_t(W) * H, 1e9f);
  const int reach = int(std::ceil(kReach));
  for (int n = 0; n < drawing.run_count; ++n)
    for (int c = drawing.runs[n][1]; c <= drawing.runs[n][2]; ++c) {
      const int r = drawing.runs[n][0];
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
  // Ours: how much of a texel is in a dark square of the code, its edges a little ragged; there the sand is taken out.
  std::vector<float> wet(size_t(W) * H, 0.0f);
  if (drawing.code) {
    const auto dark = [&drawing](int x, int y) {
      x -= drawing.code_x, y -= drawing.code_y;
      if (x < 0 || y < 0 || x >= drawing.code_squares * drawing.code_cell || y >= drawing.code_squares * drawing.code_cell) return false;
      return ((drawing.code[y / drawing.code_cell] >> (x / drawing.code_cell)) & 1u) != 0;
    };
    for (int y = 1; y < H - 1; ++y)
      for (int x = 1; x < W - 1; ++x) {
        float sum = 0;
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx) sum += dark(x + dx, y + dy) ? (dx ? 1.0f : 2.0f) * (dy ? 1.0f : 2.0f) : 0.0f;
        if (sum <= 0) continue;
        const float in = std::clamp((sum / 16.0f + Noise(x, y, 4, 41) * 0.05f - 0.3f) / 0.4f, 0.0f, 1.0f);
        wet[size_t(y) * W + x] = in;
        h[size_t(y) * W + x] -= in * 4.0f;
      }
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
      const float shade = (1.0f - drawing.damp * inside) * (1.0f - 0.78f * wet[i]);  // (sand.py's damp sand: 0.82 of the dry; a little more in the game)
      const float strength = std::max(std::clamp(3.0f - t[i], 0.0f, 1.0f), std::min(wet[i] * 4.0f, 1.0f));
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
  using namespace leotseil;
  const double c = (x - kBoxMin) / kCell - kCol0, r = (z - kBoxMin) / kCell - kRow0;
  const int c0 = std::clamp(int(std::floor(c)), 0, kCols - 2), r0 = std::clamp(int(std::floor(r)), 0, kRows - 2);
  const double fc = std::clamp(c - c0, 0.0, 1.0), fr = std::clamp(r - r0, 0.0, 1.0);
  auto at = [](int rr, int cc) { return kY0 + double(kGround[rr][cc]) / 65535.0 * (kY1 - kY0); };
  const double a = at(r0, c0) + (at(r0, c0 + 1) - at(r0, c0)) * fc;
  const double b = at(r0 + 1, c0) + (at(r0 + 1, c0 + 1) - at(r0 + 1, c0)) * fc;
  return float(a + (b - a) * fr);
}

// The mesh: 25 cm squares over the drawing, each corner 5 cm over the ground; x, y, z, u, v per vertex.
std::vector<float> MakeMesh(const Drawing& drawing) {
  // (The renderer lays it on the terrain it draws, 4 cm over it; these heights are its fallback.)
  constexpr float kStep = 0.25f, kOver = 0.05f;
  const int nu = int(std::lround(drawing.span_right / kStep)), nv = int(std::lround(drawing.span_up / kStep));
  auto vertex = [&drawing](std::vector<float>& out, float u, float v) {
    const float along = (u - 0.5f) * drawing.span_right, up = (0.5f - v) * drawing.span_up;
    const float x = drawing.middle[0] + drawing.right[0] * along + drawing.up[0] * up;
    const float z = drawing.middle[1] + drawing.right[1] * along + drawing.up[1] * up;
    const float q[5] = {x, drawing.ground(x, z) + kOver, z, u, v};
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

// Ours: a name's drawing. The beach under it is a plane here; the renderer lays it on the terrain itself.
#define BF_NAME_IN_THE_SAND(n)                                                                                       \
  Drawing {                                                                                                          \
    n::kWidth, n::kHeight, n::kWidth / 128.0f, n::kHeight / 128.0f, n::kMiddle, n::kUp, n::kRight, n::kRuns,         \
        n::kRunCount, n::kThick, 0.55f, [](float x, float z) {                                                       \
          const float dx = x - n::kMiddle[0], dz = z - n::kMiddle[1];                                                \
          return n::kPlane[0] + n::kPlane[1] * (dx * n::kRight[0] + dz * n::kRight[1]) +                             \
                 n::kPlane[2] * (dx * n::kUp[0] + dz * n::kUp[1]);                                                   \
        }                                                                                                            \
  }

std::vector<Drawing> Drawings() {
  std::vector<Drawing> all;
  all.push_back({leotseil::kWidth, leotseil::kHeight, leotseil::kSpanRight, leotseil::kSpanUp, leotseil::kMiddle, leotseil::kUp,
                 leotseil::kRight, leotseil::kRuns, leotseil::kRunCount, 1.0f, 0.33f, Ground});
  all.push_back(BF_NAME_IN_THE_SAND(charles_daniel));
  all.push_back(BF_NAME_IN_THE_SAND(anthoni));
  all.push_back(BF_NAME_IN_THE_SAND(tekrantgaming));
  all.back().code = tekrantgaming::kCode, all.back().code_squares = tekrantgaming::kCodeSquares;
  all.back().code_cell = tekrantgaming::kCodeCell;
  all.back().code_x = tekrantgaming::kCodeX, all.back().code_y = tekrantgaming::kCodeY;
  all.push_back(BF_NAME_IN_THE_SAND(zalias));
  return all;
}

struct Made {
  Drawing drawing;
  std::vector<uint8_t> texture;
  std::vector<float> mesh;
};
std::vector<Made> MakeAll() {
  const auto from = std::chrono::steady_clock::now();
  std::vector<Made> out;
  for (const Drawing& drawing : Drawings()) out.push_back({drawing, MakeTexture(drawing), MakeMesh(drawing)});
  REXLOG_INFO("BF sand drawing: {} made in {} ms", out.size(),
              std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - from).count());
  return out;
}
std::vector<Made> g_made;

std::atomic<int> g_given{-1};  // -1 never said, 0 none, 1 given

void Give(bool on) {
  if (!on) {
    native_x_renderer::SetGroundDecal(nullptr);
    return;
  }
  bool first = true;
  for (const Made& made : g_made) {
    native_x_renderer::GroundDecal d;
    d.vertices = made.mesh.data(), d.vertex_count = uint32_t(made.mesh.size() / 5);
    d.rgba = made.texture.data(), d.width = uint32_t(made.drawing.width), d.height = uint32_t(made.drawing.height);
    d.right[0] = made.drawing.right[0], d.right[1] = made.drawing.right[1];
    d.up[0] = made.drawing.up[0], d.up[1] = made.drawing.up[1];
    d.fade_from = 45.0f, d.fade_to = 70.0f;
    if (first) native_x_renderer::SetGroundDecal(&d);
    else native_x_renderer::AddGroundDecal(d);
    first = false;
  }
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
  const bool on = REXCVAR_GET(bf_sand_drawing) && (level == "wake_island_s" || level == "wake_island_frozen" || level == "wake_island_air" || level == "wake_island_rush");
  // Ours: they are made once, beside the game's own work, so that loading the island does not wait for five of them.
  if (on && g_made.empty()) {
    static std::future<std::vector<Made>> making;
    if (!making.valid()) making = std::async(std::launch::async, MakeAll);
    if (making.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    g_made = making.get();
  }
  if (g_given.exchange(on ? 1 : 0) != (on ? 1 : 0)) {
    REXLOG_INFO("BF sand drawing: {}", on ? "Wake Island: on its beaches" : "not this level");
    Give(on);
  }
}

}  // namespace bf1943
