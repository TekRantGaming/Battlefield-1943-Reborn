// Where the soldiers' heads are, the hats on them and the cameras they were drawn with (event/hats.h), against the
// original's own text: float for float.
//
// The original is NativeXRenderer 0.4.8.14's christmas_hats.cpp (MIT), cut out of the source tree by the test's
// CMakeLists.txt when it is built. Soldiers are drawn by lot: heads, helmets and caps with every layout of a vertex that
// head_layouts.inc has, drawn whole and in parts, with indices of both sizes and without. After each frame both must name
// the same head at each place asked for, put the same hats and add the same cameras. While the hats are off ours reads only
// the heads near such a place, when it is asked for. So the first hats and cameras after they are switched on are not
// compared, and a head is then one piece, as all of the game's are.
//
// Usage: bf_event_heads_test [frames] [--time N]
// --time: what the draw of a head takes the thread, the least of N rounds over 64 soldiers, ours and the original's, with
// the hats and with one carried present alone.
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include <rex/cvar.h>

#include "../hats.h"
#include "../models.h"

REXCVAR_DECLARE(bool, native_x_renderer_christmas_hats);
bool native_x_renderer_christmas_hats = false;

namespace {

struct Hat {
  float rows[12], tint[3];
  int mode;
  bool operator==(const Hat& o) const { return !std::memcmp(this, &o, sizeof(Hat)); }
};
std::vector<Hat> g_ours, g_theirs;
void put(std::vector<Hat>& into, const float rows[12], const float tint[3], int mode) {
  Hat h{};
  std::memcpy(h.rows, rows, sizeof(h.rows));
  if (tint) std::memcpy(h.tint, tint, sizeof(h.tint));
  h.mode = mode;
  into.push_back(h);
}

}  // namespace

namespace bf::render::event {

// (models.cpp is not in this test.)
ChristmasModels::~ChristmasModels() {}
int ChristmasModels::Find(const char*) { return 3; }
bool ChristmasModels::Ready(int) const { return true; }
void ChristmasModels::Add(int, const float rows[12], const float tint[3], uint8_t mode, float) { put(g_ours, rows, tint, mode); }

}  // namespace bf::render::event

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
namespace original {
namespace Diligent = bf::render::gfx;
using bf::render::event::kTintRedTo;
enum : uint8_t { kXmasHeadUS = 1, kXmasHeadJP, kXmasKitUS, kXmasKitJP };
struct XmasHeadDraw {  // christmas_look.h
  const float* constants = nullptr;
  const uint8_t* vertices = nullptr;
  uint32_t vertex_count = 0, stride = 0;
  int position = -1, bone = -1, weight = -1;
  bool position_half = false;
  const uint8_t* indices = nullptr;
  uint32_t index_count = 0;
  bool index_32 = false;
  const Diligent::Viewport* viewport = nullptr;
  const Diligent::Rect* scissor = nullptr;
  const float* ndc_scale = nullptr;
  const float* ndc_offset = nullptr;
  uint8_t depth_func = 0;
};
inline bool ChristmasHeadKind(uint8_t kind) { return kind == kXmasHeadUS || kind == kXmasHeadJP; }
struct TerrainFrame {  // terrain.h
  struct Partition {
    float wvp[4][4] = {};
    Diligent::Viewport viewport;
    Diligent::Rect scissor;
    float ndc_scale[3] = {}, ndc_offset[3] = {};
    uint32_t draws = 0;
    int only_model = -1;
  };
  bool valid = false;
  uint8_t depth_func = 0;
  std::array<Partition, 4> partitions;
  uint32_t partition_count = 0;
};
struct ChristmasModels {
  int Find(const char*) { return 3; }
  bool Ready(int) const { return true; }
  void Add(int, const float rows[12], const float tint[3] = nullptr, uint8_t mode = 0) { put(g_theirs, rows, tint, mode); }
};
ChristmasModels& XmasModels() {
  static ChristmasModels models;
  return models;
}
#include "original_hats.inc"
}  // namespace original
#pragma clang diagnostic pop

namespace {

using bf::render::event::HeadDraw;

struct Layout {
  uint64_t hash;
  uint8_t stride, bone;
  int8_t weight;
  bool half;
};
constexpr Layout kLayouts[] = {
#include "../head_layouts.inc"
};

struct Lot {
  std::mt19937 random{1943};
  float in(float low, float high) { return std::uniform_real_distribution<float>(low, high)(random); }
  int up_to(int most) { return int(random() % uint32_t(most + 1)); }
  bool one_in(int n) { return random() % uint32_t(n) == 0; }
};

uint16_t half_of(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, 4);
  const int exponent = int(bits >> 23 & 255) - 112;
  if (exponent <= 0) return uint16_t(bits >> 16 & 0x8000);
  return uint16_t((bits >> 16 & 0x8000) | uint32_t(exponent) << 10 | (bits >> 13 & 0x3FF));
}
void put_words(uint8_t* at, uint32_t value, int bytes) {
  for (int i = 0; i < bytes; ++i) at[i] = uint8_t(value >> 8 * (bytes - 1 - i));
}

// One draw of a head or a kit: a cloud of vertices round a bone or some, in the soldier's place.
struct Mesh {
  float constants[256 * 4];
  std::vector<uint8_t> vertices, indices;
  HeadDraw draw;

  // `whole`: a head as the game has them, its weights a whole and its bones all there. Else some vertices lie far away.
  void make(Lot& lot, const float at[3], bool kit, bool whole) {
    std::fill(std::begin(constants), std::end(constants), 0.0f);
    for (int r = 0; r < 4; ++r)  // the camera: mostly one that sees the soldier
      for (int k = 0; k < 4; ++k) constants[(12 + r) * 4 + k] = r == 3 && k == 3 ? 9.0f : r == k ? 0.01f : lot.in(-0.001f, 0.001f);
    if (lot.one_in(5)) constants[15 * 4 + 3] = lot.in(-9, 0.1f);
    const int least = whole ? 3 : 2;  // (with 2 a bone's rows lie in the next one's)
    const float step = lot.one_in(9) ? float(least + lot.up_to(8 - least)) : 3.0f;
    float* const last = constants + 255 * 4;
    last[lot.up_to(3)] = lot.one_in(20) ? 0.5f : step;
    if (lot.one_in(2)) last[lot.up_to(3)] = 1.0f / 255.0f;
    const int bones = 1 + lot.up_to(int((254.0f - 17.0f - 3.0f) / step) - 1);
    const float yaw = lot.in(-3.2f, 3.2f), lean = lot.in(-0.6f, 0.6f);
    for (int b = 0; b < bones; ++b) {
      const float a = yaw + lot.in(-0.2f, 0.2f), t = lean + lot.in(-0.1f, 0.1f);
      const float rows[12] = {std::cos(a), std::sin(a) * std::sin(t), std::sin(a) * std::cos(t), at[0] + lot.in(-0.05f, 0.05f),
                              0, std::cos(t), -std::sin(t), at[1] + lot.in(-0.05f, 0.05f),
                              -std::sin(a), std::cos(a) * std::sin(t), std::cos(a) * std::cos(t), at[2] + lot.in(-0.05f, 0.05f)};
      std::memcpy(constants + (17 + int(step) * b) * 4, rows, sizeof(rows));
    }
    if (lot.one_in(12)) constants[(17 + lot.up_to(230)) * 4 + lot.up_to(3)] = std::nanf("");

    const Layout& l = kLayouts[lot.up_to(int(std::size(kLayouts)) - 1)];
    draw = {};
    if (!bf::render::event::HeadLayout(l.hash, draw)) std::abort();
    const uint32_t count = uint32_t(lot.one_in(6) ? lot.up_to(20) : 60 + lot.up_to(4000));
    vertices.assign(size_t(count) * draw.stride, 0);
    const float size = kit ? 0.16f : 0.12f, up = kit ? 0.08f : 0.02f, front = lot.in(-0.04f, 0.04f);
    for (uint32_t v = 0; v < count; ++v) {
      uint8_t* const to = vertices.data() + size_t(v) * draw.stride;
      const float angle = lot.in(0, 6.28f), high = lot.in(-1, 1), wide = std::sqrt(1 - high * high);
      const float p[3] = {size * wide * std::cos(angle), up + size * high, front + size * wide * std::sin(angle)};
      for (int k = 0; k < 3; ++k) {
        uint32_t bits;
        std::memcpy(&bits, &p[k], 4);
        if (draw.position_half) put_words(to + 2 * k, half_of(p[k]), 2);
        else put_words(to + 4 * k, bits, 4);
      }
      int rest = 255;
      for (int k = 0; k < 4; ++k) {
        to[draw.bone + k] = uint8_t(!whole && lot.one_in(900) ? lot.up_to(255) : lot.one_in(3) ? lot.up_to(bones - 1) : 0);
        const int weight = k < 3 ? lot.up_to(60) : whole ? rest : 128 + lot.up_to(127);
        if (draw.weight >= 0) to[draw.weight + k] = uint8_t(weight);
        rest -= weight;
      }
    }
    draw.vertices = vertices.data(), draw.vertex_count = count, draw.constants = constants;
    draw.index_32 = lot.one_in(3);
    if (count && !lot.one_in(4)) {  // a part of the mesh, or all of it
      const uint32_t first = lot.one_in(2) ? 0 : uint32_t(lot.up_to(int(count) - 1)), many = uint32_t(lot.up_to(3000));
      const int bytes = draw.index_32 ? 4 : 2;
      indices.assign(size_t(many) * size_t(bytes), 0);
      for (uint32_t i = 0; i < many; ++i) {
        const uint32_t v = first + uint32_t(lot.up_to(int(count - first) - 1));
        put_words(indices.data() + size_t(i) * size_t(bytes), lot.one_in(200000) ? count : v, bytes);
      }
      draw.indices = many ? indices.data() : nullptr, draw.index_count = many;
    }
  }
};

original::XmasHeadDraw theirs(const HeadDraw& d) {
  original::XmasHeadDraw o;
  o.constants = d.constants, o.vertices = d.vertices, o.vertex_count = d.vertex_count, o.stride = d.stride;
  o.position = d.position, o.bone = d.bone, o.weight = d.weight, o.position_half = d.position_half;
  o.indices = d.indices, o.index_count = d.index_count, o.index_32 = d.index_32;
  o.viewport = d.viewport, o.scissor = d.scissor, o.ndc_scale = d.ndc_scale, o.ndc_offset = d.ndc_offset;
  o.depth_func = d.depth_func;
  return o;
}

template <typename A, typename B>
bool same(const A& a, const B& b) {
  static_assert(sizeof(A) == sizeof(B));
  return !std::memcmp(&a, &b, sizeof(A));
}

// The times of one frame with 64 heads in view.
void time_it(int rounds) {
  Lot lot;
  std::vector<Mesh> meshes(64);
  size_t vertices = 0;
  for (Mesh& m : meshes) {
    const float at[3] = {lot.in(-30, 30), 2.0f, lot.in(-30, 30)};
    do m.make(lot, at, false, true);
    while (m.draw.vertex_count < 1200 || m.draw.vertex_count > 1800 || m.draw.index_count < 2000);
    vertices += m.draw.vertex_count;
  }
  uint64_t frame = 1;
  for (const bool hats : {true, false}) {
    native_x_renderer_christmas_hats = hats;
    double least[2] = {1e30, 1e30};
    float at[3], a[5], b[5];
    for (int k = 0; k < 3; ++k) at[k] = meshes[0].constants[(17 + k) * 4 + 3];  // (its first bone's place)
    bool found = true;
    for (int r = 0; r < rounds; ++r, ++frame)
      for (int side = 0; side < 2; ++side) {
        const auto start = std::chrono::steady_clock::now();
        for (const Mesh& m : meshes) {
          if (side) original::ChristmasHatOnHead(theirs(m.draw), 1, frame);
          else bf::render::event::ChristmasHatOnHead(m.draw, 1, frame);
        }
        found &= side ? original::ChristmasHeadNear(at, 2.5f, b, b + 3) : bf::render::event::ChristmasHeadNear(at, 2.5f, a, a + 3);
        least[side] = std::min(least[side], std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
      }
    std::printf("64 heads of %zu vertices in the middle, %s: ours %.1f us, the original's %.1f us; one head %.2f and %.2f us%s\n",
                vertices / meshes.size(), hats ? "with the hats" : "with one carried present alone", least[0], least[1], least[0] / 64,
                least[1] / 64, found && same(a, b) ? "" : " (no head there, or another one)");
  }
}

}  // namespace

int main(int argc, char** argv) {
  int frames = 3000;
  for (int i = 1; i < argc; ++i) {  // (run.py hands its own options on, which are no number)
    if (!std::strcmp(argv[i], "--time") && i + 1 < argc) return time_it(std::atoi(argv[i + 1])), 0;
    if (std::isdigit(uint8_t(argv[i][0]))) frames = std::atoi(argv[i]);
  }
  Lot lot;
  bf::render::event::ChristmasModels models;
  Mesh mesh;  // (each draw's anew: nothing may be read of it once the draw is made)
  // The frames until the switch goes over, and those with a draw since it did. (On at first: both keep the cameras in the
  // order in which they first come.)
  int hats_for = 60, hats_since = 0;
  native_x_renderer_christmas_hats = true;
  uint64_t frame = 1, heads = 0, hats = 0, cameras = 0, asked = 0, found = 0, wrong = 0;
  float places[24][3];
  for (auto& p : places) p[0] = lot.in(-30, 30), p[1] = lot.in(1, 8), p[2] = lot.in(-30, 30);
  for (int n = 0; n < frames; ++n) {
    frame += lot.one_in(15) ? 1 + uint64_t(lot.up_to(3)) : 1;
    if (--hats_for < 0) {
      hats_for = lot.up_to(40), hats_since = 0;
      native_x_renderer_christmas_hats = !native_x_renderer_christmas_hats;
    }
    const int draws = lot.up_to(30);
    if (draws) ++hats_since;
    for (auto& p : places)
      for (float& x : p) x += lot.in(-0.05f, 0.05f);
    const float depths[4][2] = {{0.0133f, 1.0f}, {0.0f, 0.0133f}, {0.5f, 0.9f}, {0.1f, 0.2f}};
    for (int k = 0; k < draws; ++k) {
      const uint8_t kind = uint8_t(1 + lot.up_to(3));
      mesh.make(lot, places[lot.up_to(23)], kind > 2, !native_x_renderer_christmas_hats);
      const float* const range = depths[lot.up_to(3)];
      bf::render::gfx::Viewport viewport(0.0f, 0.0f, lot.one_in(8) ? 640.0f : 1280.0f, 720.0f, range[0], range[1]);
      bf::render::gfx::Rect scissor(0, 0, 1280, 720 - lot.up_to(3));
      const float scale[3] = {1, lot.in(0.9f, 1), 1}, offset[3] = {lot.in(0, 0.1f), 0, 0};
      if (!lot.one_in(12)) mesh.draw.viewport = &viewport, mesh.draw.scissor = &scissor, mesh.draw.ndc_scale = scale, mesh.draw.ndc_offset = offset;
      mesh.draw.depth_func = uint8_t(1 + lot.up_to(7));
      bf::render::event::ChristmasHatOnHead(mesh.draw, kind, frame);
      original::ChristmasHatOnHead(theirs(mesh.draw), kind, frame);
      ++heads;
    }
    const char* bad = nullptr;
    for (int k = 0; k < 8; ++k) {
      const float* const p = places[lot.up_to(23)];
      const float at[3] = {p[0] + lot.in(-0.6f, 0.6f), p[1] - lot.in(-0.5f, 3.5f), p[2] + lot.in(-0.6f, 0.6f)};
      float a[5] = {}, b[5] = {};
      const bool one = bf::render::event::ChristmasHeadNear(at, 1.0f, a, a + 3), two = original::ChristmasHeadNear(at, 1.0f, b, b + 3);
      if (one != two || !same(a, b)) bad = "a head near a place";
      ++asked, found += one;
    }
    g_ours.clear(), g_theirs.clear();
    bf::render::event::ChristmasHatsAdd(models, frame);
    original::ChristmasHatsAdd(frame);
    if (g_ours != g_theirs && hats_since >= 2) bad = "the hats";
    hats += g_ours.size();
    bf::render::event::TerrainFrame mine;
    original::TerrainFrame other;
    mine.depth_func = other.depth_func = 2;
    if (lot.one_in(2)) {  // the terrain's own first
      mine.partition_count = other.partition_count = 1;
      mine.partitions[0].viewport = other.partitions[0].viewport = bf::render::gfx::Viewport(0.0f, 0.0f, 1280.0f, 720.0f, 0.0133f, 1.0f);
    }
    const uint32_t before = mine.partition_count;
    bf::render::event::ChristmasHatCameras(mine, frame);
    original::ChristmasHatCameras(&other, frame);
    cameras += mine.partition_count - before;
    if (hats_since < 3) mine = {}, other = {};
    // (Ours has room for eight partitions, the original for four.)
    bool good = other.partition_count == std::min(mine.partition_count, 4u) && mine.valid == other.valid && mine.depth_func == other.depth_func;
    for (uint32_t i = 0; i < other.partition_count && good; ++i) {
      const auto& a = mine.partitions[i];
      const auto& b = other.partitions[i];
      good &= same(a.wvp, b.wvp) && same(a.ndc_scale, b.ndc_scale) && same(a.ndc_offset, b.ndc_offset) && same(a.viewport, b.viewport) &&
              same(a.scissor, b.scissor) && a.only_model == b.only_model;
    }
    if (!good) bad = "the cameras";
    if (bad && ++wrong <= 5)
      std::printf("frame %llu: %s, with the hats %s\n", (unsigned long long)frame, bad, native_x_renderer_christmas_hats ? "on" : "off");
  }
  std::printf("event_heads: %d frames, %llu draws of heads and kits, %llu of %llu places had a head, %llu hats, %llu cameras: %llu failed\n",
              frames, (unsigned long long)heads, (unsigned long long)found, (unsigned long long)asked, (unsigned long long)hats,
              (unsigned long long)cameras, (unsigned long long)wrong);
  // A round in which nothing was found would prove nothing.
  return wrong || !found || !hats || !cameras ? 1 : 0;
}
