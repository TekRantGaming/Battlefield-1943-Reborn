// SPDX-License-Identifier: MIT OR Apache-2.0
//
// NativeXRenderer - 1943 Reborn's Christmas boss mode (xmas_boss.h; docs/CHRISTMAS-BOSS.md).

#include "xmas_boss.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>  // BossScene
#include "Sampler.h"
#include "christmas_look.h"  // Present Run: ChristmasHeadNear
#include "christmas_textures.h"  // D601: the photo textures
#include "glsl.h"
#include "terrain.h"  // TerrainFrame
#include "sky.h"    // SkyLightUnderClouds

using namespace Diligent;

namespace native_x_renderer {

// ---------------------------------------------------------------------------------------------------------------
// From the game: the scene each frame, and the shake.

namespace {
using Clock = std::chrono::steady_clock;
std::mutex g_mutex;
BossScene g_scene;
Clock::time_point g_scene_at{};
double g_quake_start = -1e9, g_quake_length = 0.0;
float g_quake_strength = 0.0f;
std::atomic<bool> g_said_on{false};

double Now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
}  // namespace

void SetBoss(const BossScene& scene) {
  std::lock_guard lock(g_mutex);
  g_scene = scene;
  g_scene_at = Clock::now();
  for (const BossScene::Thing& th : scene.things)  // Present Run: a carrier, to put on the soldier drawn there
    if (th.kind == BossScene::kCarried) {
      ChristmasWantHeads();
      break;
    }
  if (g_said_on.exchange(scene.on) != scene.on)
    REXLOG_INFO("[native_x_renderer] Christmas boss: {} ", scene.on ? "drawn" : "gone");
}

void BossQuake(float strength, float seconds) {
  std::lock_guard lock(g_mutex);
  const double now = Now();
  // A stronger shake replaces a weaker one; one as strong while one runs carries on (no restart of the same roar).
  const double left = g_quake_start + g_quake_length - now;
  const float current = left > 0.0 ? g_quake_strength * float(std::min(1.0, left / std::max(g_quake_length, 0.01))) : 0.0f;
  if (strength < current) return;
  g_quake_start = now, g_quake_length = std::max(0.1, double(seconds));
  g_quake_strength = std::clamp(strength, 0.0f, 1.0f);
}

bool BossQuaking(float* strength, double* since, double* length) {
  std::lock_guard lock(g_mutex);
  const double t = Now() - g_quake_start;
  if (t < 0.0 || t >= g_quake_length || g_quake_strength <= 0.0f) return false;
  if (strength) *strength = g_quake_strength;
  if (since) *since = t;
  if (length) *length = g_quake_length;
  return true;
}

// ---------------------------------------------------------------------------------------------------------------
// The meshes.

namespace {

// Colours (kPS's kAlbedo).
enum Kind {
  kSnow, kOrange, kCoal, kBark, kFir, kTrunk, kRed, kGold, kBlue, kSilver, kStar, kTinsel, kTinselSilver, kGreen,
  kEye, kSea, kMouth, kDarkFir, kIce, kPaperGreen, kPaperBlue,
  kSkin, kWood, kFur, kKindCount  // Santa's Air Raid's: a face, a sleigh's wood and a sack, a reindeer's coat
};
// Santa's Air Raid's materials (kPS's Surface: a pattern made in the pixel shader from the vertex's place on its own
// thing, so it moves with it). 0 is none: the first mode's tree and the glowing bits keep their plain colours.
enum Material {
  kPlain = 0, kMatPaper, kMatRibbon, kMatBalloon, kMatFoil, kMatMetal, kMatFelt, kMatFurTrim, kMatBeard, kMatSkin,
  kMatWood, kMatPaint, kMatCoat, kMatAntler, kMatIron, kMatCoalLump, kMatBurlap, kMatLeather, kMatSilk, kMatHorn,
  // D426: the three stage fight's (the tree's bark, needles, glass and ice and snow; the minions' gingerbread,
  // feathers and holly; the waves' water; the storm's cloud; the waves' foam).
  kMatBark, kMatNeedle, kMatGlass, kMatIce, kMatSnow, kMatGinger, kMatWater, kMatCloud, kMatFeather, kMatHolly,
  kMatSeaFoam
};
// The tree's parts (the vertex shader poses each).
enum Part { kWorld = 0, kBody = 1, kJaw = 2, kArmLeft = 3, kArmRight = 4, kEyes = 5, kRoots = 6, kTop = 7 };

struct V3 {
  float x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Norm(V3 a) {
  const float l = std::sqrt(Dot(a, a));
  return l > 1e-6f ? a * (1.0f / l) : V3{0, 1, 0};
}
V3 Of(const float p[3]) { return {p[0], p[1], p[2]}; }

// D631: the world's things built by the meshes of before (NXR_XMAS_MESH_CHECK compares the two).
bool g_mesh_reference = false;

// D631: a sphere's (or a dome's: its top half) grid of unit normals, (stacks + 1) x (slices + 1), made once a size by
// the same expressions Sphere and Dome had (so the same floats). The render thread's alone.
const std::vector<V3>& UnitGrid(int stacks, int slices, bool dome) {
  static std::vector<std::pair<int, std::vector<V3>>> grids;
  const int key = (dome ? 1 << 24 : 0) | (stacks << 12) | slices;
  for (const auto& g : grids)
    if (g.first == key) return g.second;
  const float pi = 3.14159265f;
  std::vector<V3> g(size_t(stacks + 1) * size_t(slices + 1));
  for (int i = 0; i <= stacks; ++i)
    for (int j = 0; j <= slices; ++j) {
      const float th = dome ? 0.5f * pi * float(i) / float(stacks) : pi * float(i) / float(stacks),
                  ph = 2 * pi * float(j) / float(slices);
      g[size_t(i) * size_t(slices + 1) + size_t(j)] = {std::sin(th) * std::cos(ph), std::cos(th),
                                                       std::sin(th) * std::sin(ph)};
    }
  grids.emplace_back(key, std::move(g));
  return grids.back().second;
}

// A vertex: 12 floats (three vec4: the place and colour, the part, the normal and glow).
struct Mesh {
  std::vector<float> data;
  int part = kWorld;
  // The material the next vertices take, and the thing's own frame they are placed in for it (its middle, its axes
  // and a scale: the pattern's units).
  int mat = kPlain;
  V3 o{}, ox{1, 0, 0}, oy{0, 1, 0}, oz{0, 0, 1};
  float os = 1.0f;
  void Frame(V3 at, V3 x, V3 y, V3 z, float scale) { o = at, ox = x, oy = y, oz = z, os = scale; }
  void Unframe() { mat = kPlain, Frame({}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0f); }
  // (The kind's float carries the material too: kind + 32 x material; the second vec4's y, z, w the place in the
  // thing's frame.)
  void Vert(V3 p, V3 n, int kind, float glow) {
    const V3 q = p - o;
    const float v[12] = {p.x, p.y, p.z, float(kind + 32 * mat), float(part), Dot(q, ox) * os, Dot(q, oy) * os,
                         Dot(q, oz) * os, n.x, n.y, n.z, glow};
    data.insert(data.end(), v, v + 12);
  }
  void Tri(V3 a, V3 b, V3 c, int kind, float glow) {
    const V3 n = Norm(Cross(b - a, c - a));
    Vert(a, n, kind, glow), Vert(b, n, kind, glow), Vert(c, n, kind, glow);
  }
  void Quad(V3 a, V3 b, V3 c, V3 d, int kind, float glow) { Tri(a, b, c, kind, glow), Tri(a, c, d, kind, glow); }
  void Sphere(V3 c, float r, int slices, int stacks, int kind, float glow = 0, float sy = 1) {
    if (g_mesh_reference) return SphereReference(c, r, slices, stacks, kind, glow, sy);
    // D631: the grid's normals from a table made once a size (the same expressions: the same floats), each point's
    // place worked out once, not for each of its four quads.
    const std::vector<V3>& g = UnitGrid(stacks, slices, false);
    Points(g, c, r, sy);
    for (int i = 0; i < stacks; ++i)
      for (int j = 0; j < slices; ++j) {
        const int at[4] = {i * (slices + 1) + j, (i + 1) * (slices + 1) + j, (i + 1) * (slices + 1) + j + 1,
                           i * (slices + 1) + j + 1};
        for (int k : {0, 1, 2, 0, 2, 3}) Vert(points_[at[k]], g[at[k]], kind, glow);
      }
  }
  // The grid's points about c (radius r, its height times sy) into points_.
  void Points(const std::vector<V3>& g, V3 c, float r, float sy) {
    points_.resize(g.size());
    for (size_t k = 0; k < g.size(); ++k) points_[k] = c + V3{g[k].x * r, g[k].y * r * sy, g[k].z * r};
  }
  std::vector<V3> points_;
  void SphereReference(V3 c, float r, int slices, int stacks, int kind, float glow = 0, float sy = 1) {
    const float pi = 3.14159265f;
    auto at = [&](int i, int j, V3& p, V3& n) {
      const float th = pi * float(i) / float(stacks), ph = 2 * pi * float(j) / float(slices);
      n = {std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph)};
      p = c + V3{n.x * r, n.y * r * sy, n.z * r};
    };
    for (int i = 0; i < stacks; ++i)
      for (int j = 0; j < slices; ++j) {
        V3 p[4], n[4];
        at(i, j, p[0], n[0]), at(i + 1, j, p[1], n[1]), at(i + 1, j + 1, p[2], n[2]), at(i, j + 1, p[3], n[3]);
        for (int k : {0, 1, 2, 0, 2, 3}) Vert(p[k], n[k], kind, glow);
      }
  }
  // A cone from its base's middle along `axis`; its rim jagged (every other point pulled in by `jag`), base closed.
  void Cone(V3 base, V3 axis, float len, float r, int slices, int kind, float glow = 0, float jag = 0, float twist = 0) {
    const V3 a = Norm(axis), side = Norm(Cross(std::abs(a.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}, a)), up = Cross(a, side);
    const V3 tip = base + a * len;
    auto rim = [&](int j) {
      const float p = 6.2831853f * float(j) / float(slices) + twist;
      const float rr = r * ((j & 1) ? 1.0f - jag : 1.0f);
      return base + (side * std::cos(p) + up * std::sin(p)) * rr + a * ((j & 1) ? len * jag * 0.35f : 0.0f);
    };
    for (int j = 0; j < slices; ++j) {
      const V3 b0 = rim(j), b1 = rim(j + 1);
      Tri(b0, b1, tip, kind, glow);
      Tri(base, b1, b0, kind, glow);
    }
  }
  // An open tube from `from` to `to`, its radius r0 to r1.
  void Tube(V3 from, V3 to, float r0, float r1, int slices, int kind, float glow = 0) {
    const V3 a = Norm(to - from), side = Norm(Cross(std::abs(a.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}, a)), up = Cross(a, side);
    for (int j = 0; j < slices; ++j) {
      const float p0 = 6.2831853f * float(j) / float(slices), p1 = 6.2831853f * float(j + 1) / float(slices);
      const V3 d0 = side * std::cos(p0) + up * std::sin(p0), d1 = side * std::cos(p1) + up * std::sin(p1);
      const V3 b0 = from + d0 * r0, b1 = from + d1 * r0, t0 = to + d0 * r1, t1 = to + d1 * r1;
      Vert(b0, d0, kind, glow), Vert(b1, d1, kind, glow), Vert(t1, d1, kind, glow);
      Vert(b0, d0, kind, glow), Vert(t1, d1, kind, glow), Vert(t0, d0, kind, glow);
    }
  }
  // A dome (a sphere's top half) over c, its gores alternately kind and kind2.
  void Dome(V3 c, float r, int slices, int stacks, int kind, int kind2, float glow = 0, float sy = 1) {
    if (!g_mesh_reference) {  // D631, as Sphere
      const std::vector<V3>& g = UnitGrid(stacks, slices, true);
      Points(g, c, r, sy);
      for (int i = 0; i < stacks; ++i)
        for (int j = 0; j < slices; ++j) {
          const int at[4] = {i * (slices + 1) + j, (i + 1) * (slices + 1) + j, (i + 1) * (slices + 1) + j + 1,
                             i * (slices + 1) + j + 1};
          for (int k : {0, 1, 2, 0, 2, 3}) Vert(points_[at[k]], g[at[k]], (j & 1) ? kind2 : kind, glow);
        }
      return;
    }
    const float pi = 3.14159265f;
    auto at = [&](int i, int j, V3& p, V3& n) {
      const float th = 0.5f * pi * float(i) / float(stacks), ph = 2 * pi * float(j) / float(slices);
      n = {std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph)};
      p = c + V3{n.x * r, n.y * r * sy, n.z * r};
    };
    for (int i = 0; i < stacks; ++i)
      for (int j = 0; j < slices; ++j) {
        V3 p[4], n[4];
        at(i, j, p[0], n[0]), at(i + 1, j, p[1], n[1]), at(i + 1, j + 1, p[2], n[2]), at(i, j + 1, p[3], n[3]);
        for (int k : {0, 1, 2, 0, 2, 3}) Vert(p[k], n[k], (j & 1) ? kind2 : kind, glow);
      }
  }
  // A bulb (an octahedron).
  void Gem(V3 c, float r, int kind, float glow) {
    const V3 p[6] = {{r, 0, 0}, {-r, 0, 0}, {0, r, 0}, {0, -r, 0}, {0, 0, r}, {0, 0, -r}};
    for (int x : {0, 1})
      for (int y : {2, 3})
        for (int z : {4, 5}) {
          const V3 n = Norm(p[x] + p[y] + p[z]);
          Vert(c + p[x], n, kind, glow), Vert(c + p[y], n, kind, glow), Vert(c + p[z], n, kind, glow);
        }
  }
  // A vertex with its pattern place given (an effect's corner and seed; a cloud's own place as it turns).
  void Raw(V3 p, V3 q, V3 n, int kind, float glow) {
    const float v[12] = {p.x, p.y, p.z, float(kind + 32 * mat), float(part), q.x, q.y, q.z, n.x, n.y, n.z, glow};
    data.insert(data.end(), v, v + 12);
  }
  // An ellipsoid about c, its axes x, y, z (unit) and radii r.
  void Ellipsoid(V3 c, V3 x, V3 y, V3 z, V3 r, int slices, int stacks, int kind, float glow = 0) {
    const float pi = 3.14159265f;
    auto at = [&](int i, int j, V3& p, V3& n) {
      const float th = pi * float(i) / float(stacks), ph = 2 * pi * float(j) / float(slices);
      const float sx = std::sin(th) * std::cos(ph), sy = std::cos(th), sz = std::sin(th) * std::sin(ph);
      p = c + x * (sx * r.x) + y * (sy * r.y) + z * (sz * r.z);
      n = Norm(x * (sx / r.x) + y * (sy / r.y) + z * (sz / r.z));
    };
    for (int i = 0; i < stacks; ++i)
      for (int j = 0; j < slices; ++j) {
        V3 p[4], n[4];
        at(i, j, p[0], n[0]), at(i + 1, j, p[1], n[1]), at(i + 1, j + 1, p[2], n[2]), at(i, j + 1, p[3], n[3]);
        for (int k : {0, 1, 2, 0, 2, 3}) Vert(p[k], n[k], kind, glow);
      }
  }
  // A box of half sizes h about c, its axes x, y, z (unit).
  void Box(V3 c, V3 x, V3 y, V3 z, V3 h, int kind, float glow = 0) {
    const V3 ax = x * h.x, ay = y * h.y, az = z * h.z;
    auto face = [&](V3 n, V3 u, V3 v) {
      const V3 m = c + n;
      Quad(m - u - v, m + u - v, m + u + v, m - u + v, kind, glow);
    };
    face(ax, ay, az), face(ax * -1, az, ay), face(ay, az, ax), face(ay * -1, ax, az), face(az, ax, ay), face(az * -1, ay, ax);
  }
};

// The tree monster, in its own space: its foot at the origin (the sea), up y, its face toward +z. Built 92 m to its
// star's top and drawn kBossScale times that (BossScene::scale: 1.65 since the three stage fight, D426); its hit
// spheres (bf/src/xmas_boss_shared.h kBody) inside its tiers. Since D426 its surfaces are patterned in the pixel shader
// (Surface: bark, needles with snow on them, glass, ice, snow; the patterns in the tree's own metres, so they move
// with it), with drooping branches out of its tiers, icicles under them, the kelp it brought up from the sea, a carved
// mask round its eyes and icicle teeth.
struct Tier {
  float bottom, top, r;
};
constexpr Tier kTiers[5] = {{2, 34, 30}, {18, 48, 25}, {32, 62, 20}, {46, 76, 15}, {60, 88, 10}};
// The surface's radius at height y (the outermost tier there).
float TierRadius(float y) {
  float r = 0.0f;
  for (const Tier& t : kTiers)
    if (y >= t.bottom && y <= t.top) r = std::max(r, t.r * (1.0f - (y - t.bottom) / (t.top - t.bottom)));
  return r;
}
uint32_t Hash(uint32_t x) {
  x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu, x ^= x >> 16;
  return x;
}
float Rand01(uint32_t x) { return float(Hash(x) & 0xFFFFFF) / float(0x1000000); }
// Whether an angle round the trunk (x = cos, z = sin) is in front of its face (left bare there).
bool FaceSector(float a, float width) { return std::abs(std::remainder(a - 1.5707963f, 6.2831853f)) < width; }

std::vector<float> BuildTree() {
  Mesh m;
  const V3 up{0, 1, 0};
  m.Frame({}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0f);  // (the patterns in the tree's own metres)
  // Roots: twelve gnarled roots over the sea from the trunk's foot, three crooked lengths each (they glow ice blue as
  // it charges a wave), barnacles on them.
  m.part = kRoots;
  for (int i = 0; i < 12; ++i) {
    const float a = 6.2831853f * float(i) / 12.0f + 0.2f + 0.15f * Rand01(i * 7u);
    const V3 d{std::cos(a), 0, std::sin(a)}, side{-d.z, 0, d.x};
    const float bend = (Rand01(i * 13u + 1u) - 0.5f) * 0.9f;
    V3 p = {d.x * 4.0f, 1.0f, d.z * 4.0f};
    const float lengths[3] = {11.0f, 12.0f, 13.0f}, radii[4] = {3.4f, 2.5f, 1.5f, 0.35f};
    for (int k = 0; k < 3; ++k) {
      const V3 dir = Norm(d + side * (bend * float(k + 1) * 0.5f));
      const V3 q = p + dir * lengths[k] + V3{0, -1.4f - 0.6f * float(k), 0};
      m.mat = kMatBark;
      m.Tube(p, q, radii[k], radii[k + 1], 9, kBark, 1.0f);
      m.Sphere(q, radii[k + 1] * 1.05f, 7, 4, kBark, 1.0f);
      if (k < 2) {
        m.mat = kPlain;
        for (int b = 0; b < 3; ++b)
          m.Gem(p + (q - p) * (0.25f + 0.25f * float(b)) + V3{0, radii[k] * 0.9f, 0}, 0.45f, kSilver, 0.0f);
      }
      p = q;
    }
  }
  // The trunk, with knots.
  m.part = kBody;
  m.mat = kMatBark;
  m.Tube({0, -14, 0}, {0, 8, 0}, 6.8f, 5.2f, 18, kTrunk);
  for (int i = 0; i < 6; ++i) {
    const float a = 6.2831853f * Rand01(i * 31u + 3u), y = -2.0f + 9.0f * Rand01(i * 17u + 5u);
    m.Sphere({std::cos(a) * 6.0f, y, std::sin(a) * 6.0f}, 1.6f + 0.8f * Rand01(i * 5u), 8, 5, kTrunk, 0.0f, 0.8f);
  }
  // The tiers: five jagged cones of needles, the lowest widest, each turned a little from the last.
  for (int i = 0; i < 5; ++i) {
    const Tier& t = kTiers[i];
    m.mat = kMatNeedle;
    m.Cone({0, t.bottom, 0}, up, t.top - t.bottom, t.r, 40, kFir, 0.0f, 0.22f, 0.37f * float(i));
    // Drooping branches out of the tier (fronds), its face left bare.
    const int fronds = 20 - 2 * i;
    for (int j = 0; j < fronds; ++j) {
      const float a = 6.2831853f * (float(j) + 0.5f * Rand01(i * 100u + j)) / float(fronds) + 0.21f * float(i);
      if (i >= 2 && i <= 3 && FaceSector(a, 0.55f)) continue;
      const float f = 0.15f + 0.55f * Rand01(i * 77u + j * 3u);
      const float y = t.bottom + f * (t.top - t.bottom);
      const float r = (t.r * (1.0f - f)) * 0.7f;
      const V3 d{std::cos(a), 0, std::sin(a)};
      const V3 base{d.x * r, y, d.z * r};
      const V3 axis = Norm(d + V3{0, -0.42f - 0.2f * Rand01(j * 9u + i), 0});
      m.Cone(base, axis, t.r * (0.5f + 0.15f * Rand01(j * 5u + i * 3u)), 2.8f - 0.35f * float(i), 7,
             (j & 1) ? kDarkFir : kFir, 0.0f, 0.3f, a);
    }
    // Snow along the rim's points, and icicles under them.
    for (int j = 0; j < 20; ++j) {
      const float p = 6.2831853f * float(j) / 20.0f + 0.37f * float(i);
      const V3 rim{std::cos(p) * t.r * 0.98f, t.bottom + 0.6f, std::sin(p) * t.r * 0.98f};
      m.mat = kMatSnow;
      m.Sphere(rim, 1.3f + 0.2f * float(4 - i), 6, 3, kSnow, 0, 0.6f);
      m.mat = kMatIce;
      const float len = 2.0f + 3.5f * Rand01(i * 41u + j * 7u);
      m.Cone(rim + V3{0, -0.2f, 0}, {0, -1, 0}, len, 0.45f + 0.1f * float(4 - i), 5, kIce, 0.3f);
    }
  }
  // Kelp it brought up from the sea: long dark strands hanging from the lower tiers' rims.
  m.mat = kPlain;
  for (int k = 0; k < 24; ++k) {
    const int ti = k % 3;
    const Tier& t = kTiers[ti];
    const float a = 6.2831853f * Rand01(k * 23u + 11u);
    if (FaceSector(a, 0.4f) && ti > 0) continue;
    V3 p{std::cos(a) * t.r * 0.9f, t.bottom + 0.3f, std::sin(a) * t.r * 0.9f};
    const int segs = 3 + int(Rand01(k * 3u) * 3.0f);
    for (int s = 0; s < segs; ++s) {
      const V3 q = p + V3{std::cos(a + float(s)) * 0.9f, -3.2f, std::sin(a + float(s)) * 0.9f};
      m.Tube(p, q, 0.55f - 0.07f * float(s), 0.48f - 0.07f * float(s), 5, kDarkFir, 0.0f);
      p = q;
    }
  }
  // Baubles hung on the tiers (glass, lit from within a little), and a gold tinsel garland spiralling up with its
  // bulbs on it (twinkling).
  const int colours[4] = {kRed, kGold, kBlue, kSilver};
  int b = 0;
  for (int i = 0; i < 5; ++i) {
    const Tier& t = kTiers[i];
    const int n = 9 - i;
    for (int k = 0; k < n; ++k) {
      const float a = 6.2831853f * float(k) / float(n) + 0.9f * float(i);
      if (i >= 2 && i <= 3 && FaceSector(a, 0.45f)) continue;
      const float f = 0.25f + 0.12f * float(k % 2);
      const float rr = t.r * (1.0f - f) * 0.97f;
      const V3 c{std::cos(a) * rr, t.bottom + f * (t.top - t.bottom) - 1.5f, std::sin(a) * rr};
      m.mat = kMatMetal;
      m.Tube(c + V3{0, 1.6f + 0.3f * float(4 - i), 0}, c + V3{0, 2.4f + 0.3f * float(4 - i), 0}, 0.45f, 0.45f, 6, kGold);
      m.mat = kMatGlass;
      m.Sphere(c, 1.5f + 0.3f * float(4 - i), 12, 7, colours[b++ % 4], 0.6f);
    }
  }
  V3 last{};
  for (int i = 0; i <= 90; ++i) {
    const float u = float(i) / 90.0f;
    const float y = 6.0f + u * 76.0f;
    const float a = u * 6.2831853f * 4.5f;
    const float r = TierRadius(y) + 0.4f;
    const V3 p{std::cos(a) * r, y, std::sin(a) * r};
    if (i > 0) {
      m.mat = kMatMetal;
      m.Tube(last, p, 0.32f, 0.32f, 5, kTinsel, 0.15f);
    }
    last = p;
    if (i == 90) break;
    m.mat = kPlain;
    const uint32_t h = (uint32_t(i) * 747796405u + 2891336453u) * 2891336453u;
    const int c4[4] = {kRed, kGold, kBlue, kGreen};
    m.Gem(p + V3{0, -0.6f, 0}, 0.9f, c4[i % 4], 3.0f + float(h >> 24) / 256.0f);
  }
  // The face, on the front (+z) between 46 and 70 m: a mask of bark carved round two glowing eyes under angry brows,
  // and a jagged mouth of icicle teeth.
  m.mat = kMatBark;
  m.Sphere({0, 60.0f, 4.2f}, 7.4f, 16, 10, kBark, 0.0f, 0.85f);
  m.part = kEyes;
  m.mat = kPlain;
  for (float s : {-1.0f, 1.0f}) {
    m.Sphere({s * 4.0f, 62.0f, 9.3f}, 2.6f, 12, 8, kEye, 2.4f, 0.75f);
    m.Sphere({s * 4.0f, 62.0f, 11.3f}, 1.1f, 8, 5, kCoal, 0.0f);  // its pupils (slits, dark)
  }
  m.part = kBody;
  m.mat = kMatBark;
  for (float s : {-1.0f, 1.0f}) {
    m.Tube({s * 1.0f, 64.4f, 11.6f}, {s * 7.8f, 67.6f, 9.0f}, 1.2f, 0.75f, 7, kBark);
    m.Tube({s * 6.8f, 58.2f, 10.4f}, {s * 2.0f, 57.0f, 11.8f}, 0.9f, 0.6f, 6, kBark);  // (the eyes' lower lids)
  }
  m.part = kJaw;
  m.mat = kPlain;
  m.Sphere({0, 50.0f, 11.0f}, 7.0f, 16, 8, kMouth, 0.25f, 0.55f);
  m.mat = kMatIce;
  for (int i = 0; i < 8; ++i) {  // the teeth: down from its top lip, up from its bottom one
    const float x = -5.6f + 1.6f * float(i);
    const float len = 2.6f + 1.2f * Rand01(i * 3u + 1u);
    m.Cone({x, 52.4f, 13.4f}, {0, -1, 0.25f}, len, 0.8f, 5, kIce, 0.3f);
    m.Cone({x + 0.8f, 47.6f, 13.4f}, {0, 1, 0.25f}, len * 0.8f, 0.7f, 5, kIce, 0.3f);
  }
  // The arms: crooked branches out of its sides, each with a hand of five twigs tipped with ice claws (where it throws
  // from) and a drooping bough of needles at the elbow.
  for (int s : {0, 1}) {
    const float sx = s ? 1.0f : -1.0f;
    m.part = s ? kArmRight : kArmLeft;
    const V3 shoulder{sx * 14.0f, 40.0f, 0.0f}, elbow{sx * 22.0f, 48.0f, 3.0f}, hand{sx * 25.0f, 62.0f, 5.0f};
    m.mat = kMatBark;
    m.Tube(shoulder, elbow, 3.2f, 2.3f, 10, kBark);
    m.Sphere(elbow, 2.4f, 8, 5, kBark);
    m.Tube(elbow, hand, 2.3f, 1.5f, 10, kBark);
    for (int f = 0; f < 5; ++f) {
      const float a = -1.0f + 0.5f * float(f);
      const V3 dir = Norm(V3{sx * std::sin(a) * 0.8f, std::cos(a), 0.35f});
      const V3 tip = hand + dir * 6.5f;
      m.mat = kMatBark;
      m.Tube(hand, tip, 1.0f, 0.35f, 6, kBark);
      m.mat = kMatIce;
      m.Cone(tip, Norm(dir + V3{0, 0, 0.6f}), 2.2f, 0.4f, 5, kIce, 0.4f);
    }
    m.mat = kMatNeedle;
    m.Cone(elbow + V3{0, 0.5f, 0}, Norm(V3{sx * 0.3f, -1.0f, 0.2f}), 9.0f, 3.4f, 12, kFir, 0, 0.25f);
    m.Cone(shoulder + (elbow - shoulder) * 0.5f, Norm(V3{sx * 0.6f, -1.0f, -0.3f}), 7.0f, 2.6f, 10, kDarkFir, 0, 0.3f);
  }
  // The star: a glowing gem with eight rays (red in its rage), a ring of gold thorns round it.
  m.part = kTop;
  m.mat = kPlain;
  m.Gem({0, 91.0f, 0}, 3.8f, kStar, 2.5f);
  for (int i = 0; i < 8; ++i) {
    const float a = 6.2831853f * float(i) / 8.0f;
    m.Cone({0, 91.0f, 0}, {std::cos(a), std::sin(a), 0.15f}, 6.0f, 1.2f, 4, kStar, 2.5f);
  }
  m.mat = kMatMetal;
  for (int i = 0; i < 12; ++i) {
    const float a = 6.2831853f * float(i) / 12.0f;
    const V3 at{std::cos(a) * 4.2f, 87.5f, std::sin(a) * 4.2f};
    m.Cone(at, Norm(V3{std::cos(a), 0.7f, std::sin(a)}), 3.0f, 0.5f, 4, kGold, 0.2f);
  }
  return std::move(m.data);
}

// The world's things this frame: presents, bauble bombs, bursts, the waves' walls and the warning strips.
// Santa's Air Raid's things (docs/CHRISTMAS-CORAL.md): their sizes match the game's hit spheres
// (bf/src/xmas_coral_shared.h): a gift's 4.5 m, a cracker's 6 m, the sleigh's 7 m and its reindeer's 4.5 m (at 9 to
// 27 m ahead of it), a depot's 9 m.
void BuildRaidThing(Mesh& m, const BossScene::Thing& th, double t) {
  const V3 c = Of(th.pos);
  const float sz = std::max(th.size, 0.1f);
  const float amount = std::isfinite(th.amount) ? std::clamp(th.amount, 0.0f, 1.0f) : 1.0f;
  V3 f = Norm(Of(th.fwd));
  if (std::abs(f.y) > 0.97f) f = Norm(V3{f.x + 0.05f, 0, f.z + 0.05f});
  const V3 side = Norm(Cross(V3{0, 1, 0}, f)), up = Cross(f, side);
  const int paper[5] = {kRed, kPaperGreen, kPaperBlue, kSilver, kGold};
  const int ribbon[5] = {kGold, kRed, kSilver, kRed, kRed};
  switch (th.kind) {
    case BossScene::kGift: {
      // A present (size its side) hung under three balloons, bobbing.
      const int col = th.colour % 5;
      const float h = sz * 0.5f, a = th.turn;
      const V3 x{std::cos(a), 0, std::sin(a)}, z{-std::sin(a), 0, std::cos(a)}, y{0, 1, 0};
      const float shine = col == 4 ? 1.2f : 0.35f;
      m.Frame(c, x, y, z, 1.0f / h);  // (the box -1 to 1)
      m.mat = col == 4 ? kMatFoil : kMatPaper;
      m.Box(c, x, y, z, {h, h * 0.8f, h}, paper[col], shine);
      m.mat = kMatRibbon;
      if (amount > 0.3f) {
        m.Box(c, x, y, z, {h * 1.03f, h * 0.83f, h * 0.16f}, ribbon[col], 0.8f);
        m.Box(c, x, y, z, {h * 0.16f, h * 0.83f, h * 1.03f}, ribbon[col], 0.8f);
        m.Sphere(c + y * (h * 0.95f), h * 0.28f, 8, 4, ribbon[col], 0.8f, 0.6f);
      }
      const int balloon[3] = {kRed, kGold, kPaperGreen};
      const int count = amount > 0.3f ? 3 : 1;
      for (int i = 0; i < count; ++i) {
        const float ang = a * 0.5f + 2.0944f * float(i);
        const V3 at = c + V3{std::cos(ang) * h * 0.9f, h * 3.2f + 0.3f * h * float(i == 1), std::sin(ang) * h * 0.9f};
        m.mat = kMatBalloon;
        m.Sphere(at, h * 0.75f, amount > 0.3f ? 10 : 6, amount > 0.3f ? 7 : 4, col == 4 ? kGold : balloon[i], 0.55f, 1.2f);
        m.mat = kPlain;
        if (amount > 0.3f) m.Tube(c + y * (h * 0.85f), at - V3{0, h * 0.85f, 0}, 0.05f, 0.05f, 3, kSnow, 0.2f);
      }
      if (col == 4)  // a golden gift's twinkle
        for (int i = 0; i < 4; ++i)
          m.Gem(c + V3{std::cos(a + 1.57f * i) * h * 1.5f, h * (0.6f * float(i & 1)), std::sin(a + 1.57f * i) * h * 1.5f},
                h * 0.15f, kStar, 3.0f + 0.23f * float(i));
      break;
    }
    case BossScene::kCracker: {
      // A Christmas cracker (size its length) flying along f, spinning; its twisted ends flared, a sparkle trail.
      const float L = sz, r = sz * 0.15f;
      const int col = th.colour % 4;
      const int body = col == 0 ? kRed : col == 1 ? kPaperGreen : col == 2 ? kPaperBlue : kGold;
      {  // (its frame turns with its spin: the printed pattern turns with it; units its radius)
        const float sp = th.turn;
        m.Frame(c, side * std::cos(sp) + up * std::sin(sp), up * std::cos(sp) - side * std::sin(sp), f, 1.0f / r);
      }
      m.mat = kMatFoil;
      m.Tube(c - f * (0.28f * L), c + f * (0.28f * L), r, r, 14, body, 0.45f);
      for (float e : {-1.0f, 1.0f}) {
        const V3 a = c + f * (e * 0.28f * L), b = c + f * (e * 0.34f * L), d = c + f * (e * 0.5f * L);
        m.mat = kMatFoil;
        m.Tube(a, b, r, r * 0.42f, 12, body, 0.45f);
        m.Tube(b, d, r * 0.42f, r * 1.05f, 12, body, 0.45f);
        m.mat = kMatMetal;
        m.Tube(a - f * (e * 0.03f * L), a + f * (e * 0.015f * L), r * 1.07f, r * 1.07f, 12, kGold, 0.9f);
      }
      m.mat = kPlain;
      // Its pattern of stars round its middle, turning with its spin.
      for (int i = 0; i < 6; ++i) {
        const float ph = th.turn + 1.0472f * float(i);
        const V3 d = side * std::cos(ph) + up * std::sin(ph);
        m.Gem(c + d * (r * 1.02f) + f * (0.12f * L * float((i & 1) * 2 - 1)), r * 0.28f, (i & 1) ? kStar : kSnow, 1.4f);
      }
      if (amount > 0.3f)
        for (int i = 1; i <= 6; ++i) {
          const float wob = 0.6f * float(std::sin(t * 7.0 + i * 1.7));
          m.Gem(c - f * (0.5f * L + 1.6f * float(i)) + side * wob + up * (0.5f * wob), r * (0.5f - 0.06f * float(i)),
                (i & 1) ? kGold : kTinselSilver, 3.0f + 0.13f * float(i));
        }
      break;
    }
    case BossScene::kSleigh: {
      // Santa's sleigh at c flying along f, its four reindeer ahead (at 9, 15, 21, 27 m), Rudolph's nose leading.
      const float gallop = th.turn;
      const bool sack = th.colour == 0;
      m.Frame(c, side, up, f, 1.0f);  // (metres)
      m.mat = kMatPaint;
      m.Box(c, side, up, f, {2.6f, 1.3f, 3.8f}, kRed, 0.35f);
      m.Box(c + up * 1.25f - f * 3.2f, side, up, f, {2.7f, 1.6f, 0.6f}, kRed, 0.35f);  // its high back
      m.mat = kMatMetal;
      m.Box(c + up * 1.32f, side, up, f, {2.75f, 0.12f, 3.9f}, kGold, 0.9f);           // its trim
      for (float e : {-1.0f, 1.0f}) {
        const V3 base = c + side * (e * 2.1f) - up * 2.1f;
        m.Tube(base - f * 3.6f, base + f * 3.4f, 0.18f, 0.18f, 6, kGold, 0.8f);
        m.Tube(base + f * 3.4f, base + f * 4.6f + up * 1.6f, 0.18f, 0.18f, 6, kGold, 0.8f);
        m.Tube(base - f * 2.0f, base - f * 2.0f + up * 1.1f, 0.12f, 0.12f, 5, kGold, 0.8f);
        m.Tube(base + f * 2.0f, base + f * 2.0f + up * 1.1f, 0.12f, 0.12f, 5, kGold, 0.8f);
      }
      // Santa: his coat, belt, face, beard, hat and its bobble, his arm waving the reins.
      const V3 s0 = c + up * 2.0f - f * 1.4f;
      m.mat = kMatFelt;
      m.Sphere(s0, 1.45f, 12, 8, kRed, 0.3f, 1.15f);
      m.mat = kMatLeather;
      m.Tube(s0 - up * 0.2f, s0 + up * 0.25f, 1.47f, 1.47f, 12, kCoal, 0.1f);
      m.mat = kMatSkin;
      m.Sphere(s0 + up * 2.0f, 0.72f, 10, 7, kSkin, 0.25f);
      m.mat = kMatBeard;
      m.Sphere(s0 + up * 1.55f + f * 0.4f, 0.75f, 10, 6, kSnow, 0.4f, 0.9f);
      m.mat = kMatSkin;
      m.Sphere(s0 + up * 2.05f + f * 0.62f, 0.16f, 6, 4, kRed, 0.4f);  // his nose
      m.mat = kMatFurTrim;
      m.Tube(s0 + up * 2.55f, s0 + up * 2.75f, 0.78f, 0.78f, 10, kSnow, 0.4f);
      m.mat = kMatFelt;
      m.Cone(s0 + up * 2.7f, up - f * 0.5f, 1.5f, 0.74f, 10, kRed, 0.3f);
      m.mat = kMatFurTrim;
      m.Sphere(s0 + up * 3.95f - f * 0.75f, 0.28f, 6, 4, kSnow, 0.5f);
      const float wave = 0.4f * float(std::sin(gallop * 1.3));
      m.mat = kMatFelt;
      m.Tube(s0 + side * 1.2f + up * 0.6f, s0 + side * 1.6f + up * (2.3f + wave) + f * 0.6f, 0.3f, 0.25f, 6, kRed, 0.3f);
      m.mat = kMatLeather;
      m.Sphere(s0 + side * 1.6f + up * (2.4f + wave) + f * 0.6f, 0.3f, 6, 4, kCoal, 0.1f);
      if (sack) {
        m.mat = kMatBurlap;
        m.Sphere(c + up * 2.4f - f * 2.6f + side * 0.5f, 1.8f, 10, 7, kWood, 0.15f, 1.1f);
        m.mat = kMatPaper;
        m.Box(c + up * 3.0f - f * 1.8f - side * 1.6f, side, up, f, {0.6f, 0.6f, 0.6f}, kPaperGreen, 0.5f);
        m.Box(c + up * 3.3f - f * 3.2f - side * 0.9f, side, up, f, {0.5f, 0.5f, 0.5f}, kPaperBlue, 0.5f);
      }
      // The reindeer, two by two (the hit spheres' line between them).
      for (int k = 0; k < 4; ++k) {
        for (float e : {-1.0f, 1.0f}) {
          if (k == 3 && e > 0) continue;  // Rudolph leads alone
          const float ahead = 9.0f + 6.0f * float(k);
          const float lr = k == 3 ? 0.0f : e * 1.4f;
          const float ph = gallop * 7.0f + float(k) * 0.9f + (e > 0 ? 0.5f : 0.0f);
          const V3 p = c + f * ahead + side * lr + up * (0.35f * std::sin(ph));
          m.Frame(p, side, up, f, 1.0f);  // (each its own: its coat's lie along its back)
          m.mat = kMatCoat;
          m.Tube(p - f * 1.3f, p + f * 1.2f, 0.8f, 0.72f, 10, kFur, 0.2f);
          m.Sphere(p - f * 1.3f, 0.8f, 8, 5, kFur, 0.2f);
          m.Sphere(p + f * 1.2f, 0.72f, 8, 5, kFur, 0.2f);
          m.mat = kMatFurTrim;
          m.Sphere(p - f * 1.95f + up * 0.35f, 0.28f, 6, 3, kSnow, 0.3f);  // its tail
          const V3 neck = p + f * 1.5f + up * 0.4f, head = p + f * 2.15f + up * 1.55f;
          m.mat = kMatCoat;
          m.Tube(neck, head, 0.4f, 0.32f, 8, kFur, 0.2f);
          m.Sphere(head, 0.5f, 8, 5, kFur, 0.2f);
          m.Tube(head, head + f * 0.75f - up * 0.15f, 0.34f, 0.24f, 8, kFur, 0.2f);
          m.mat = kPlain;
          if (k == 3)
            m.Sphere(head + f * 0.95f - up * 0.18f, 0.24f, 8, 5, kRed, 2.9f);  // Rudolph's
          else
            m.Sphere(head + f * 0.9f - up * 0.17f, 0.12f, 5, 3, kCoal, 0.1f);
          m.mat = kMatAntler;
          for (float a : {-1.0f, 1.0f}) {
            const V3 root = head + up * 0.35f + side * (a * 0.25f);
            const V3 tip = root + up * 1.1f + side * (a * 0.6f) - f * 0.3f;
            m.Tube(root, tip, 0.09f, 0.06f, 4, kWood, 0.1f);
            m.Tube(root + (tip - root) * 0.5f, root + (tip - root) * 0.5f + f * 0.45f + up * 0.25f, 0.06f, 0.04f, 4, kWood, 0.1f);
          }
          // Its legs at a gallop.
          m.mat = kMatCoat;
          for (int l = 0; l < 4; ++l) {
            const float fb = l < 2 ? 0.9f : -1.0f, s2 = (l & 1) ? 0.4f : -0.4f;
            const float sw = 0.9f * std::sin(ph + (l < 2 ? 0.0f : 3.14159f) + (l & 1) * 0.6f);
            const V3 hip = p + f * fb + side * s2 - up * 0.4f;
            m.Tube(hip, hip - up * 1.7f + f * sw, 0.17f, 0.12f, 5, kFur, 0.2f);
          }
          // Its harness to the sleigh (gold, its bells' glint).
          const V3 back = p - f * 0.5f + up * 0.2f;
          m.mat = kMatLeather;
          m.Tube(back, k == 0 ? c + f * 3.8f + up * 0.3f + side * (lr * 0.6f) : back - f * 4.6f, 0.06f, 0.06f, 3, kGold, 0.9f);
          m.mat = kPlain;
          m.Gem(back + up * 0.6f, 0.22f, kGold, 3.0f + 0.1f * float(k));
        }
      }
      break;
    }
    case BossScene::kDepot: {
      // Krampus's coal depot (size its radius): a black bin heaped with coal, two horns, his banner; its embers
      // glowing more the more it is hurt (amount its health).
      const float r = sz;
      const V3 x{std::cos(th.turn), 0, std::sin(th.turn)}, z{-std::sin(th.turn), 0, std::cos(th.turn)}, y{0, 1, 0};
      m.Frame(c, x, y, z, 1.0f);  // (metres)
      m.mat = kMatIron;
      m.Box(c + y * (0.22f * r), x, y, z, {0.8f * r, 0.32f * r, 0.6f * r}, kTrunk, 0.15f);
      m.Box(c + y * (0.56f * r), x, y, z, {0.84f * r, 0.04f * r, 0.64f * r}, kRed, 0.45f);
      for (float e : {-1.0f, 1.0f})
        for (float g : {-1.0f, 1.0f}) m.Tube(c + x * (e * 0.82f * r) + z * (g * 0.62f * r), c + x * (e * 0.82f * r) + z * (g * 0.62f * r) + y * (0.58f * r), 0.05f * r, 0.05f * r, 5, kCoal, 0.1f);
      m.mat = kMatCoalLump;
      m.Cone(c + y * (0.5f * r), y, 0.75f * r, 0.62f * r, 11, kCoal, 0.05f, 0.25f, th.turn);
      for (int i = 0; i < 7; ++i) {
        const float a = th.turn + 0.9f * float(i);
        m.Gem(c + y * (0.62f * r + 0.06f * r * float(i % 3)) + x * (std::cos(a) * 0.45f * r) + z * (std::sin(a) * 0.35f * r),
              0.12f * r, kCoal, 0.05f);
      }
      // The horns, curling up from the bin's front.
      m.mat = kMatHorn;
      for (float e : {-1.0f, 1.0f}) {
        const V3 root = c + z * (0.6f * r) + x * (e * 0.5f * r) + y * (0.45f * r);
        const V3 mid = root + y * (0.45f * r) + x * (e * 0.25f * r) + z * (0.05f * r);
        m.Tube(root, mid, 0.13f * r, 0.08f * r, 8, kCoal, 0.05f);
        m.Cone(mid, y * 0.6f - x * (e * 0.5f), 0.35f * r, 0.08f * r, 8, kRed, 0.9f);
      }
      const V3 pole = c - z * (0.55f * r) + x * (0.7f * r);
      m.mat = kMatWood;
      m.Tube(pole, pole + y * (1.9f * r), 0.04f * r, 0.04f * r, 5, kWood, 0.1f);
      const float flap = 0.08f * r * float(std::sin(t * 4.0 + th.turn));
      m.mat = kMatBurlap;
      m.Box(pole + y * (1.65f * r) - x * (0.42f * r) + z * flap, x, y, z, {0.4f * r, 0.22f * r, 0.02f * r}, kRed, 0.6f);
      m.Sphere(pole + y * (1.65f * r) - x * (0.42f * r) + z * (flap + 0.03f * r), 0.12f * r, 6, 4, kCoal, 0.05f);
      m.mat = kPlain;
      const int embers = int(4 + 18 * (1.0f - amount));
      for (int i = 0; i < embers; ++i) {
        const uint32_t h = uint32_t(i) * 2654435761u;
        const float a = float(h % 6283) / 1000.0f, e = float((h >> 13) % 1000) / 1000.0f;
        const float rise = float(std::fmod(t * (0.25 + 0.3 * e) + e, 1.0));
        m.Gem(c + y * (0.7f * r + rise * (0.8f + 1.4f * (1.0f - amount)) * r) + x * (std::cos(a) * 0.5f * r * e) + z * (std::sin(a) * 0.4f * r * e),
              0.07f * r * (1.0f - 0.6f * rise), i % 3 ? kOrange : kStar, 2.2f * (1.0f - rise) + 0.3f);
      }
      break;
    }
    case BossScene::kBeam: {
      // A beam of light up from c (size its height): red over a standing depot, gold where the next one rises.
      const int kind = th.colour == 1 ? kGold : kRed;
      const float g = std::min(2.6f * amount, 2.95f);
      const float pulse = 0.85f + 0.15f * float(std::sin(t * 3.0 + th.turn));
      // (thin: seen from far off; close by, a pilot looks past it)
      m.Tube(c + V3{0, 8.0f, 0}, c + V3{0, sz, 0}, 1.1f * pulse, 0.35f, 8, kind, g);
      m.Tube(c + V3{0, 8.0f, 0}, c + V3{0, sz * 0.9f, 0}, 0.45f, 0.15f, 6, kStar, g);
      for (int i = 0; i < 3; ++i) {
        const float k = float(std::fmod(t * 0.35 + 0.333 * i, 1.0));
        const float r = 2.2f * (1.0f - 0.7f * k);
        m.Tube(c + V3{0, 8.0f + (sz - 8.0f) * k, 0}, c + V3{0, 8.4f + (sz - 8.0f) * k, 0}, r, r, 12, kind, g * (1.0f - k));
      }
      break;
    }
    case BossScene::kConfetti: {
      // A cracker's burst: paper bits flung out (turn its age, 0 to 1), fluttering down.
      const float age = std::clamp(th.turn, 0.0f, 1.0f);
      const int kinds[5] = {kRed, kPaperGreen, kPaperBlue, kGold, kSilver};
      for (int i = 0; i < 40; ++i) {
        const uint32_t h = (uint32_t(i) * 2654435761u) ^ (uint32_t(th.colour) * 40503u);
        const float a = float(h % 6283) / 1000.0f, e = float((h >> 13) % 1000) / 1000.0f;
        const V3 d = Norm(V3{std::cos(a), e * 1.4f - 0.4f, std::sin(a)});
        const V3 p = c + d * (sz * (0.25f + 0.75f * std::sqrt(age))) + V3{0, -sz * 0.35f * age * age, 0};
        const float spin = float(t * (3.0 + 4.0 * e)) + a;
        const V3 u = Norm(V3{std::cos(spin), std::sin(spin * 0.7f), std::sin(spin)}), v = Norm(Cross(u, V3{0.3f, 1, 0.2f}));
        const float w = sz * 0.035f * (1.0f - 0.5f * age);
        m.mat = i % 5 == 3 ? kMatMetal : kMatPaper;
        m.Quad(p - u * w - v * w, p + u * w - v * w, p + u * w + v * w, p - u * w + v * w, kinds[i % 5], 1.0f + 0.8f * (1.0f - age));
      }
      m.mat = kPlain;
      if (age < 0.25f) m.Sphere(c, sz * (0.15f + age), 8, 5, kStar, 2.8f * (1.0f - age / 0.25f));
      break;
    }
    case BossScene::kCrown: {
      // A cracker's paper crown, tumbling down (turn its spin).
      const int col = th.colour % 4;
      const int kind = col == 0 ? kGold : col == 1 ? kRed : col == 2 ? kPaperGreen : kPaperBlue;
      const V3 ax = Norm(V3{0.3f * std::sin(th.turn), 1, 0.3f * std::cos(th.turn * 0.8f)});
      const V3 s1 = Norm(Cross(ax, V3{1, 0, 0})), s2 = Cross(ax, s1);
      m.Frame(c, s1, ax, s2, 2.0f / sz);
      m.mat = kind == kGold ? kMatFoil : kMatPaper;
      m.Tube(c, c + ax * (sz * 0.35f), sz * 0.5f, sz * 0.5f, 16, kind, 0.8f);
      for (int i = 0; i < 8; ++i) {
        const float a = th.turn + 0.7854f * float(i), a1 = a + 0.39f, a2 = a + 0.7854f;
        const V3 p0 = c + ax * (sz * 0.35f) + (s1 * std::cos(a) + s2 * std::sin(a)) * (sz * 0.5f);
        const V3 p2 = c + ax * (sz * 0.35f) + (s1 * std::cos(a2) + s2 * std::sin(a2)) * (sz * 0.5f);
        const V3 tip = c + ax * (sz * 0.7f) + (s1 * std::cos(a1) + s2 * std::sin(a1)) * (sz * 0.5f);
        m.Tri(p0, p2, tip, kind, 0.8f);
      }
      break;
    }
    case BossScene::kChute: {
      // A parachute (size the canopy's radius) with its load under it: Santa (colour 0) or a golden gift (1).
      const float r = sz;
      const float sway = 0.12f * float(std::sin(t * 1.3 + th.turn));
      const V3 axis = Norm(V3{sway, 1, 0.5f * sway});
      const V3 top = c + axis * (r * 1.6f);
      m.Frame(top, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 4.0f / r);
      m.mat = kMatSilk;
      m.Dome(top, r, 12, 4, th.colour == 1 ? kGold : kRed, kSnow, 0.4f, 0.55f);
      m.mat = kPlain;
      const V3 load = c;
      for (int i = 0; i < 6; ++i) {
        const float a = 1.0472f * float(i);
        m.Tube(top + V3{std::cos(a) * r, 0, std::sin(a) * r}, load + V3{0, r * 0.15f, 0}, 0.04f * r, 0.04f * r, 3, kSnow, 0.2f);
      }
      if (th.colour == 1) {
        const V3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
        m.Frame(load, x, y, z, 4.0f / r);
        m.mat = kMatFoil;
        m.Box(load, x, y, z, {0.25f * r, 0.2f * r, 0.25f * r}, kGold, 1.2f);
        m.mat = kMatRibbon;
        m.Box(load, x, y, z, {0.26f * r, 0.21f * r, 0.05f * r}, kRed, 0.8f);
        m.mat = kPlain;
        m.Gem(load + y * (0.4f * r), 0.06f * r, kStar, 3.3f);
      } else {
        const float k = r / 6.0f;  // Santa at his sleigh's size (his canopy 6 m)
        m.Frame(load, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0f / k);
        m.mat = kMatFelt;
        m.Sphere(load, 1.45f * k, 12, 8, kRed, 0.3f, 1.15f);
        m.mat = kMatLeather;
        m.Tube(load - V3{0, 0.2f * k, 0}, load + V3{0, 0.25f * k, 0}, 1.47f * k, 1.47f * k, 12, kCoal, 0.1f);
        m.mat = kMatSkin;
        m.Sphere(load + V3{0, 2.0f * k, 0}, 0.72f * k, 10, 7, kSkin, 0.25f);
        m.mat = kMatBeard;
        m.Sphere(load + V3{0, 1.55f * k, 0.4f * k}, 0.75f * k, 10, 6, kSnow, 0.4f, 0.9f);
        m.mat = kMatFelt;
        m.Cone(load + V3{0, 2.7f * k, 0}, V3{0, 1, -0.5f}, 1.5f * k, 0.74f * k, 10, kRed, 0.3f);
        for (float e : {-1.0f, 1.0f})  // his arms up, holding on
          m.Tube(load + V3{e * 1.2f * k, 0.6f * k, 0}, load + V3{e * 1.0f * k, 2.9f * k, 0}, 0.3f * k, 0.25f * k, 6, kRed, 0.3f);
        m.mat = kMatLeather;
        for (float e : {-1.0f, 1.0f})  // his boots
          m.Tube(load + V3{e * 0.6f * k, -1.0f * k, 0}, load + V3{e * 0.7f * k, -2.2f * k, 0.2f * k}, 0.35f * k, 0.32f * k, 6, kCoal, 0.1f);
      }
      break;
    }
    case BossScene::kCoal: {
      // A depot's end: coal flung out with embers (turn its age), its flash.
      const float age = std::clamp(th.turn, 0.0f, 1.0f);
      for (int i = 0; i < 34; ++i) {
        const uint32_t h = (uint32_t(i) * 2654435761u) ^ (uint32_t(th.colour) * 40503u);
        const float a = float(h % 6283) / 1000.0f, e = float((h >> 13) % 1000) / 1000.0f;
        const V3 d = Norm(V3{std::cos(a), 0.5f + 0.8f * e, std::sin(a)});
        const V3 p = c + d * (sz * (0.2f + 0.8f * std::sqrt(age))) + V3{0, -sz * 0.9f * age * age, 0};
        const bool ember = i % 4 == 0;
        m.mat = ember ? kPlain : kMatCoalLump;
        m.Gem(p, sz * (ember ? 0.035f : 0.06f) * (1.0f - 0.5f * age), ember ? kOrange : kCoal,
              ember ? std::min(2.9f * (1.0f - age) + 0.2f, 2.95f) : 0.05f);
      }
      if (age < 0.3f) m.Sphere(c, sz * (0.2f + age), 10, 6, kOrange, 2.8f * (1.0f - age / 0.3f));
      break;
    }
    default:
      break;
  }
}

// The tree's pose as the vertex shader has it (kVS): a point in its own space to the world's.
struct Pose {
  V3 at{};
  float yaw = 0, lean[2] = {}, squash = 1, scale = 1;
  explicit Pose(const BossScene& s) {
    at = Of(s.at), yaw = s.yaw, lean[0] = s.lean[0], lean[1] = s.lean[1];
    squash = std::clamp(s.squash, 0.2f, 1.5f), scale = std::clamp(s.scale, 0.2f, 4.0f);
  }
  V3 operator()(V3 p) const {
    const float h = std::clamp(p.y / 92.0f, 0.0f, 1.1f);
    p.y *= squash;
    const float c = std::cos(yaw), s = std::sin(yaw);
    V3 q{c * p.x + s * p.z, p.y, -s * p.x + c * p.z};
    q.x += lean[0] * h * h, q.z += lean[1] * h * h;
    return at + q * scale;
  }
};

// The see-through effects (drawn after the sea and its fog: XmasBossDraw::DrawFx): puffs facing the camera, streaks
// along a line, flat bands on the sea. The vertex's material is the effect's type (kFxPS), its kind its colour, its
// glow its strength; its pattern place the corner (-1 to 1) and a seed.
enum FxType { kFxSpray = 1, kFxWisp = 2, kFxGlow = 3, kFxFoam = 4, kFxStreak = 5, kFxLine = 6 };
struct Fx {
  Mesh m;
  V3 eye{};
  void Corner(V3 p, float u, float v, float seed, V3 n, int colour, float alpha) {
    m.Raw(p, {u, v, seed}, n, colour, alpha);
  }
  void Puff(V3 c, float size, int type, int colour, float alpha, float seed, float spin = 0.0f, float stretch = 1.0f) {
    if (alpha <= 0.004f || size <= 0.0f) return;
    // Faded out as the camera comes inside it: a puff filling the view is the pass's whole cost (run b6: a wave's
    // spray over the carrier's deck took the effects to 0.8 ms at 3200 x 1800) and reads as a blot, not as spray.
    const float dist = std::sqrt(Dot(c - eye, c - eye));
    alpha *= std::clamp((dist - size * 0.9f) / (size * 1.6f), 0.0f, 1.0f);
    if (alpha <= 0.004f) return;
    const V3 d = Norm(c - eye);
    V3 r = Cross(d, V3{0, 1, 0});
    r = Dot(r, r) < 1e-6f ? V3{1, 0, 0} : Norm(r);
    const V3 u = Cross(r, d);
    const float cs = std::cos(spin), sn = std::sin(spin);
    const V3 a = (r * cs + u * sn) * size, b = (u * cs - r * sn) * (size * stretch);
    const V3 n = d * -1.0f;
    m.mat = type;
    Corner(c - a - b, -1, -1, seed, n, colour, alpha), Corner(c + a - b, 1, -1, seed, n, colour, alpha);
    Corner(c + a + b, 1, 1, seed, n, colour, alpha);
    Corner(c - a - b, -1, -1, seed, n, colour, alpha), Corner(c + a + b, 1, 1, seed, n, colour, alpha);
    Corner(c - a + b, -1, 1, seed, n, colour, alpha);
  }
  // From a to b, `width` wide, turned to the camera about its own line: across -1 to 1, along 0 (a) to 1 (b).
  void Streak(V3 a, V3 b, float width, int type, int colour, float alpha, float seed) {
    if (alpha <= 0.004f) return;
    const V3 l = Norm(b - a), d = Norm((a + b) * 0.5f - eye);
    V3 s = Cross(l, d);
    s = Dot(s, s) < 1e-6f ? V3{1, 0, 0} : Norm(s);
    s = s * (width * 0.5f);
    const V3 n = d * -1.0f;
    m.mat = type;
    Corner(a - s, -1, 0, seed, n, colour, alpha), Corner(a + s, 1, 0, seed, n, colour, alpha);
    Corner(b + s, 1, 1, seed, n, colour, alpha);
    Corner(a - s, -1, 0, seed, n, colour, alpha), Corner(b + s, 1, 1, seed, n, colour, alpha);
    Corner(b - s, -1, 1, seed, n, colour, alpha);
  }
  // A band lying flat (foam): its pattern from the world's x, z; v 0 to 1 across the band.
  void Band(V3 a0, V3 a1, V3 b0, V3 b1, int colour, float alpha) {
    if (alpha <= 0.004f) return;
    m.mat = kFxFoam;
    const V3 n{0, 1, 0};
    auto c = [&](V3 p, float v) { m.Raw(p, {p.x * 0.08f, p.z * 0.08f, v}, n, colour, alpha); };
    c(a0, 0), c(a1, 0), c(b1, 1), c(a0, 0), c(b1, 1), c(b0, 1);
  }
};

float Clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }
float SmoothF(float a, float b, float x) {
  const float t = Clamp01((x - a) / (b - a));
  return t * t * (3.0f - 2.0f * t);
}

// A ring of foam spreading over the sea from c: radius r now, `swell` how high its crest lifts it, `alpha` its foam.
void SeaRing(Mesh& m, Fx& fx, V3 c, float r, float width, float swell, float alpha, uint32_t seed) {
  const int segs = 48;
  const float sea = c.y;
  m.Frame(c, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 0.25f);
  for (int i = 0; i < segs; ++i) {
    const float a0 = 6.2831853f * float(i) / segs, a1 = 6.2831853f * float(i + 1) / segs;
    const V3 d0{std::cos(a0), 0, std::sin(a0)}, d1{std::cos(a1), 0, std::sin(a1)};
    const float j0 = 1.0f + 0.06f * (Rand01(seed + i) - 0.5f), j1 = 1.0f + 0.06f * (Rand01(seed + (i + 1) % segs) - 0.5f);
    // (No ridge of sea under it: an opaque swell over the game's water read as a sandbar, run b1. The foam alone.)
    const float lift = 0.15f * std::max(swell, 0.0f) + 0.35f;  // (just over the sea: its waves' crests)
    const V3 f0 = c + d0 * (r * j0 - width) + V3{0, lift * 0.6f, 0}, f1 = c + d1 * (r * j1 - width) + V3{0, lift * 0.6f, 0};
    const V3 g0 = c + d0 * (r * j0 + width) + V3{0, lift * 0.5f, 0}, g1 = c + d1 * (r * j1 + width) + V3{0, lift * 0.5f, 0};
    fx.Band(f0, f1, g0, g1, kSnow, alpha);
  }
  (void)sea;
  m.Unframe();
}

// A column of spray thrown up at c: `height` its top, `age` 0 to 1 (up, hang, fall).
void SprayColumn(Mesh& m, Fx& fx, V3 c, float height, float age, uint32_t seed, float width) {
  const float up = std::sin(std::min(age * 2.2f, 1.0f) * 1.5707963f);
  const float fade = 1.0f - SmoothF(0.45f, 1.0f, age);
  // (Eight puffs: a wave's hit throws two at once, over both decks; run b9's view over the US deck, 0.5 to 0.75 ms.)
  for (int i = 0; i < 8; ++i) {
    const float f = float(i) / 7.0f;
    const float a = 6.2831853f * Rand01(seed + i * 3u);
    const float spread = width * (0.4f + 0.9f * f) * (0.6f + 0.6f * age);
    const V3 p = c + V3{std::cos(a) * spread * 0.4f, height * up * f - height * 0.35f * age * age * f, std::sin(a) * spread * 0.4f};
    fx.Puff(p, width * (0.5f + 0.9f * f) * (0.7f + 0.8f * age), kFxSpray, kSnow, 0.85f * fade * (1.0f - 0.4f * f),
            float(seed % 97u) + float(i), age * 0.6f + a);
  }
  // Droplets flung out (solid: they catch the light).
  for (int i = 0; i < 18; ++i) {
    const float a = 6.2831853f * Rand01(seed * 5u + i), e = Rand01(seed * 11u + i);
    const float v = height * (0.6f + 0.6f * e), tt = age * 1.6f;
    const V3 p = c + V3{std::cos(a) * width * (0.5f + 1.5f * tt), v * tt - 0.6f * height * tt * tt + 1.0f, std::sin(a) * width * (0.5f + 1.5f * tt)};
    if (p.y > c.y - 1.0f) m.Gem(p, 0.25f + 0.25f * e, kSnow, 0.25f);
  }
}

// A jagged lightning path from a to b: its points (out), branching offsets kept by the seed.
void BoltPath(V3 a, V3 b, uint32_t seed, int n, std::vector<V3>& out) {
  out.clear();
  const V3 d = b - a;
  const float len = std::sqrt(Dot(d, d));
  const V3 l = Norm(d), s1 = Norm(Cross(l, std::abs(l.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0})), s2 = Cross(l, s1);
  for (int i = 0; i <= n; ++i) {
    const float u = float(i) / float(n);
    const float k = (i == 0 || i == n) ? 0.0f : len * 0.07f * std::sin(u * 3.14159f);
    out.push_back(a + d * u + s1 * (k * (Rand01(seed + i * 7u) - 0.5f) * 2.0f) + s2 * (k * (Rand01(seed + i * 13u) - 0.5f) * 2.0f));
  }
}

// The minions (D426): a bauble bat, a gingerbread man, a dark angel; at c heading `fwd`, `clock` their own time.
void BuildBat(Mesh& m, Fx& fx, V3 c, V3 fwd, float clock, int colour) {
  V3 z = Norm(V3{fwd.x, fwd.y * 0.5f, fwd.z});
  V3 x = Cross(V3{0, 1, 0}, z);
  x = Dot(x, x) < 1e-6f ? V3{1, 0, 0} : Norm(x);
  const V3 y = Cross(z, x);
  m.Frame(c, x, y, z, 1.0f);
  const int cols[4] = {kRed, kBlue, kGold, kSilver};
  m.mat = kMatGlass;
  m.Sphere(c, 1.8f, 12, 8, cols[colour % 4], 0.7f);
  m.mat = kMatMetal;  // its cap (its snout), two red eyes and two fangs of ice
  m.Tube(c + z * 1.5f, c + z * 2.3f, 0.55f, 0.6f, 8, kGold, 0.2f);
  m.mat = kPlain;
  for (float s : {-1.0f, 1.0f}) {
    m.Gem(c + z * 1.45f + x * (0.55f * s) + y * 0.55f, 0.3f, kRed, 2.8f);
    m.mat = kMatIce;
    m.Cone(c + z * 1.9f + x * (0.25f * s) - y * 0.4f, Norm(y * -1.0f + z * 0.3f), 0.8f, 0.14f, 4, kIce, 0.3f);
    m.mat = kPlain;
  }
  // Holly leaf wings, flapping: three points along each edge.
  const float flap = std::sin(clock * 13.0f + float(colour)) * 0.75f;
  for (float s : {-1.0f, 1.0f}) {
    const float ca = std::cos(flap), sa = std::sin(flap);
    const V3 out = Norm(x * (s * ca) + y * sa), root = c + x * (1.4f * s);
    m.mat = kMatHolly;
    V3 prev_a = root, prev_b = root;
    for (int k = 1; k <= 4; ++k) {
      const float f = float(k) / 4.0f, w = 1.4f * std::sin(f * 3.14159f) + 0.15f;
      const V3 mid = root + out * (5.0f * f) - y * (0.6f * f * f);
      const V3 pa = mid + z * (w + ((k & 1) ? 0.35f : 0.0f)), pb = mid - z * (w * 0.9f + ((k & 1) ? 0.3f : 0.0f));
      m.Tri(prev_a, pa, mid, kFir, 0.0f), m.Tri(prev_b, mid, pb, kFir, 0.0f);
      m.Tri(prev_a, mid, prev_b, kFir, 0.0f);
      prev_a = pa, prev_b = pb;
    }
    m.mat = kPlain;
    for (int b = 0; b < 3; ++b) m.Gem(root + out * 0.4f + z * (0.3f * float(b - 1)) + y * 0.4f, 0.32f, kRed, 0.6f);
  }
  m.Unframe();
  fx.Puff(c - z * 3.0f, 2.2f, kFxGlow, cols[colour % 4] == kSilver ? kIce : cols[colour % 4], 0.35f, float(colour));
}

void BuildGinger(Mesh& m, Fx& fx, V3 feet, V3 fwd, float clock, float fuse, bool climbing, int colour) {
  V3 z = Norm(V3{fwd.x, 0, fwd.z});
  if (Dot(z, z) < 0.5f) z = {0, 0, 1};
  V3 x = Norm(Cross(V3{0, 1, 0}, z)), y{0, 1, 0};
  m.Frame(feet, x, y, z, 1.0f);
  const float run = climbing ? std::sin(clock * 6.0f) : std::sin(clock * 11.0f);
  const V3 hip = feet + y * 1.35f, chest = feet + y * 2.05f, head = feet + y * 3.05f;
  m.mat = kMatGinger;
  m.Ellipsoid(chest - y * 0.2f, x, y, z, {0.85f, 1.0f, 0.38f}, 12, 8, kWood);
  m.Ellipsoid(head, x, y, z, {0.68f, 0.62f, 0.34f}, 12, 8, kWood);
  for (float s : {-1.0f, 1.0f}) {
    // Legs (striding) and arms (swinging; up the hull: reaching up in turn).
    const float leg = run * 0.6f * s;
    const V3 foot = hip + x * (0.38f * s) + V3{0, -1.3f, 0} + z * (std::sin(leg) * 0.9f);
    m.Tube(hip + x * (0.35f * s), foot, 0.36f, 0.34f, 7, kWood);
    m.Sphere(foot, 0.36f, 7, 4, kWood);
    const V3 shoulder = chest + x * (0.75f * s) + y * 0.25f;
    const V3 hand = climbing ? shoulder + y * (0.9f + 0.4f * run * s) + x * (0.25f * s) + z * 0.3f
                             : shoulder + x * (0.75f * s) - y * 0.45f + z * (-std::sin(leg) * 0.7f);
    m.Tube(shoulder, hand, 0.33f, 0.3f, 7, kWood);
    m.Sphere(hand, 0.33f, 7, 4, kWood);
    // Icing: a white band at each wrist and ankle.
    m.mat = kMatSnow;
    m.Tube(hand + (shoulder - hand) * 0.25f, hand + (shoulder - hand) * 0.32f, 0.36f, 0.36f, 7, kSnow, 0.15f);
    m.Tube(foot + (hip - foot) * 0.2f, foot + (hip - foot) * 0.27f, 0.39f, 0.39f, 7, kSnow, 0.15f);
    m.mat = kMatGinger;
  }
  m.mat = kPlain;
  const int buttons[3] = {kRed, kGreen, kRed};
  for (int b = 0; b < 3; ++b) m.Gem(chest + z * 0.4f + y * (0.45f - 0.4f * float(b)), 0.15f, buttons[b], 0.5f);
  for (float s : {-1.0f, 1.0f}) m.Gem(head + z * 0.32f + x * (0.24f * s) + y * 0.12f, 0.12f, kRed, 2.7f);
  m.mat = kMatSnow;  // its grin of icing
  for (int k = 0; k < 4; ++k) {
    const float a0 = -0.6f + 0.3f * float(k), a1 = a0 + 0.3f;
    m.Tube(head + z * 0.33f + x * (std::sin(a0) * 0.32f) - y * (0.12f + std::cos(a0) * 0.06f),
           head + z * 0.33f + x * (std::sin(a1) * 0.32f) - y * (0.12f + std::cos(a1) * 0.06f), 0.05f, 0.05f, 4, kSnow, 0.2f);
  }
  // Its fuse: a wick on its head, alight once it reaches its mark.
  m.mat = kPlain;
  const V3 wick = head + y * 0.62f;
  m.Tube(head + y * 0.5f, wick + y * 0.4f, 0.06f, 0.05f, 4, kCoal, 0.0f);
  if (fuse > 0.0f) {
    const float f = 0.5f + 0.5f * std::sin(clock * 37.0f);
    m.Gem(wick + y * 0.45f, 0.18f + 0.12f * f, kStar, 2.9f);
    fx.Puff(wick + y * 0.45f, 0.8f + 1.4f * fuse + 0.4f * f, kFxGlow, kOrange, 0.8f, float(colour));
  }
  m.Unframe();
}

void BuildAngel(Mesh& m, Fx& fx, V3 c, V3 fwd, float clock, int colour, bool storm_red) {
  V3 z = Norm(V3{fwd.x, fwd.y * 0.3f, fwd.z});
  V3 x = Cross(V3{0, 1, 0}, z);
  x = Dot(x, x) < 1e-6f ? V3{1, 0, 0} : Norm(x);
  const V3 y = Cross(z, x);
  m.Frame(c, x, y, z, 1.0f);
  // Its robe (tattered at the hem), hood and the two cold eyes in it.
  m.mat = kMatFelt;
  m.Cone(c - y * 3.6f, y, 5.6f, 2.5f, 12, kMouth, 0.0f, 0.32f, clock * 0.3f);
  m.Sphere(c + y * 2.4f, 0.95f, 10, 6, kMouth, 0.0f);
  m.mat = kPlain;
  for (float s : {-1.0f, 1.0f}) m.Gem(c + y * 2.35f + z * 0.82f + x * (0.3f * s), 0.16f, kIce, 2.9f);
  // Its wings: two fans of long dark feathers, beating slowly.
  const float beat = std::sin(clock * 3.2f + float(colour)) * 0.45f;
  m.mat = kMatFeather;
  for (float s : {-1.0f, 1.0f}) {
    const V3 root = c + y * 1.4f - z * 0.5f + x * (0.5f * s);
    for (int f = 0; f < 7; ++f) {
      const float a = 0.25f + 0.2f * float(f) + beat;
      const V3 dir = Norm(x * (s * std::cos(a)) + y * std::sin(a) - z * 0.35f);
      const float len = 6.5f - 0.5f * std::abs(float(f) - 2.0f);
      const V3 tip = root + dir * len;
      const V3 w = Norm(Cross(dir, z)) * 0.55f;
      m.Quad(root - w, root + w, tip + w * 0.4f, tip - w * 0.4f, kCoal, 0.0f);
    }
  }
  // Its halo: a broken ring of light over its head.
  m.mat = kPlain;
  const int halo = storm_red ? kRed : kGold;
  for (int k = 0; k < 16; ++k) {
    if (k == 3 || k == 4 || k == 11) continue;
    const float a0 = 6.2831853f * float(k) / 16.0f + clock * 0.8f, a1 = 6.2831853f * float(k + 1) / 16.0f + clock * 0.8f;
    const V3 h = c + y * 3.6f;
    m.Tube(h + x * (std::cos(a0) * 1.2f) + z * (std::sin(a0) * 1.2f), h + x * (std::cos(a1) * 1.2f) + z * (std::sin(a1) * 1.2f),
           0.12f, 0.12f, 4, halo, 2.8f);
  }
  m.Unframe();
  fx.Puff(c + y * 3.6f, 2.4f, kFxGlow, halo, 0.5f, float(colour));
  for (int k = 0; k < 3; ++k)
    fx.Puff(c - z * (3.0f + 3.5f * float(k)) - y * 2.0f, 2.5f + 1.5f * float(k), kFxWisp, kCoal, 0.35f - 0.1f * float(k),
            float(colour * 3 + k), clock);
}

// Present Run's things (the game's docs/CHRISTMAS-PRESENTS.md): a tree at a flag with its lights in its holder's
// colour, the presents piled under it, a present on the ground, and the presents on a carrier's back (on the soldier
// drawn nearest the carrier's place: christmas_hats.cpp ChristmasHeadNear; else where the state puts him).
void PresentBox(Mesh& m, V3 c, V3 x, V3 y, V3 z, V3 h, int col, float shine) {
  static const int paper[5] = {kRed, kPaperGreen, kPaperBlue, kSilver, kGold};
  static const int ribbon[5] = {kGold, kRed, kSilver, kRed, kRed};
  col %= 5;
  m.Frame(c, x, y, z, 1.0f / std::max(h.x, 0.05f));
  m.mat = col == 4 ? kMatFoil : kMatPaper;
  m.Box(c, x, y, z, h, paper[col], col == 4 ? 1.2f : shine);
  m.mat = kMatRibbon;
  m.Box(c, x, y, z, {h.x * 1.03f, h.y * 1.03f, h.z * 0.18f}, ribbon[col], 0.8f);
  m.Box(c, x, y, z, {h.x * 0.18f, h.y * 1.03f, h.z * 1.03f}, ribbon[col], 0.8f);
  m.Sphere(c + y * (h.y * 1.1f), std::min(h.x, h.z) * 0.32f, 8, 4, ribbon[col], 0.8f, 0.6f);
}

void BuildPresentThing(Mesh& m, Fx& fx, const BossScene::Thing& th, double t) {
  const V3 c = Of(th.pos);
  const float amount = std::isfinite(th.amount) ? std::clamp(th.amount, 0.0f, 1.0f) : 0.0f;
  switch (th.kind) {
    case BossScene::kFirTree: {
      const float H = std::clamp(th.size, 2.0f, 30.0f);
      const int owner = th.colour & 3;
      const bool home = (th.colour & 4) != 0;
      const V3 up{0, 1, 0};
      m.Frame(c, {1, 0, 0}, up, {0, 0, 1}, 4.0f / H);
      m.mat = kMatBark;
      m.Tube(c - up * 0.5f, c + up * (0.3f * H), 0.055f * H, 0.04f * H, 10, kTrunk);
      m.mat = kMatNeedle;
      for (int i = 0; i < 4; ++i) {
        const float base = H * (0.14f + 0.185f * float(i)), len = H * (0.40f - 0.045f * float(i));
        const float r = H * (0.34f - 0.07f * float(i));
        m.Cone(c + up * base, up, len, r, 16, (i & 1) ? kDarkFir : kFir, 0.0f, 0.28f, 0.4f * float(i));
      }
      m.mat = kMatSnow;  // snow on the tiers' tips
      for (int i = 0; i < 4; ++i) {
        const float base = H * (0.14f + 0.185f * float(i)), len = H * (0.40f - 0.045f * float(i));
        const float r = H * (0.34f - 0.07f * float(i));
        m.Cone(c + up * (base + len * 0.55f), up, len * 0.45f + 0.05f, r * 0.47f, 12, kSnow, 0.1f, 0.2f, 0.4f * float(i));
      }
      // Its star.
      m.mat = kPlain;
      const V3 top = c + up * (H * 0.96f);
      m.Gem(top, 0.07f * H, kStar, 2.6f);
      for (int i = 0; i < 5; ++i) {
        const float a = 6.2831853f * float(i) / 5.0f + 1.5708f;
        m.Cone(top, {std::cos(a), std::sin(a), 0.1f}, 0.13f * H, 0.03f * H, 4, kStar, 2.6f);
      }
      fx.Puff(top, 0.22f * H, kFxGlow, kGold, 0.45f, th.turn);
      // Its lights in a spiral, in its holder's colour (nobody's: warm white and dim), twinkling. Small: run p3's
      // 0.022 H lights read as big white diamonds in daylight.
      const int light = owner == 1 ? kGreen : owner == 2 ? kRed : kStar;
      const float bright = owner ? 2.8f : 1.4f;
      for (int i = 0; i < 40; ++i) {
        const float f = float(i) / 40.0f;
        const float y = H * (0.18f + 0.72f * f), a = f * 6.2831853f * 3.2f + th.turn;
        const float r = H * 0.33f * (1.0f - f * 0.88f) + 0.05f;
        const float tw = 0.6f + 0.4f * float(std::sin(t * 3.0 + i * 2.1));
        m.Gem(c + V3{std::cos(a) * r, y, std::sin(a) * r}, 0.011f * H, light, bright * tw);
      }
      // Baubles.
      m.mat = kMatGlass;
      static const int bauble[4] = {kRed, kGold, kBlue, kSilver};
      for (int i = 0; i < 10; ++i) {
        const float f = Rand01(uint32_t(i) * 7u + 3u) * 0.75f;
        const float y = H * (0.2f + 0.7f * f), a = 6.2831853f * Rand01(uint32_t(i) * 11u + 5u);
        const float r = H * 0.31f * (1.0f - f * 0.95f) + 0.05f;
        m.Sphere(c + V3{std::cos(a) * r, y - 0.05f * H, std::sin(a) * r}, 0.035f * H, 8, 5, bauble[i & 3], 0.5f);
      }
      if (home) {  // a home tree's ring of candles round its foot
        m.mat = kPlain;
        for (int i = 0; i < 8; ++i) {
          const float a = 0.785398f * float(i);
          const V3 at = c + V3{std::cos(a) * H * 0.42f, 0.0f, std::sin(a) * H * 0.42f};
          m.Tube(at, at + up * 0.45f, 0.06f, 0.06f, 5, kSnow, 0.4f);
          m.Gem(at + up * 0.55f, 0.07f, kOrange, 2.9f);
        }
      }
      if (owner) fx.Puff(c + up * (H * 0.5f), H * 0.45f, kFxGlow, light, 0.12f, th.turn + 1.0f);
      if (amount > 0.0f) {  // a delivery's flash: a burst of gold round it
        fx.Puff(c + up * (H * 0.45f), H * (0.5f + 0.6f * (1.0f - amount)), kFxGlow, kGold, 0.9f * amount, th.turn + 2.0f);
        for (int i = 0; i < 10; ++i) {
          const float a = 0.628f * float(i) + th.turn, rise = (1.0f - amount) * H * 0.6f;
          m.Gem(c + V3{std::cos(a) * H * 0.4f, H * 0.3f + rise, std::sin(a) * H * 0.4f}, 0.05f * H * amount, kStar, 3.2f);
        }
      }
      break;
    }
    case BossScene::kPile: {
      // Up to 30 presents round the tree's foot, each on the ground: 10 in a ring at 1.5 m, 8 further out between them,
      // 6 small ones by the trunk, and the last 6 each on top of one of the first ring's. The ground is the server's
      // 16 heights round the tree (th.ground), between them and beyond them along the slope; each present stands at
      // the lowest under its 4 corners, 3 cm in, so no corner hangs (polish pass, 14 Dec 2026: the old rings 2 to 4
      // stood in the air over the first ring's gaps, and a pile on a slope hung on its low side).
      const int n = std::clamp(int(th.size + 0.5f), 0, 30);
      const float* gr = th.ground;
      auto ground = [&](float x, float z) {  // (x, z) from the tree's foot
        float a = std::atan2(z, x);
        if (a < 0.0f) a += 6.2831853f;
        const float f = a / 0.7853982f, w = f - std::floor(f);
        const int i0 = int(f) & 7, i1 = (i0 + 1) & 7;
        const float in = gr[i0] + (gr[i1] - gr[i0]) * w, out = gr[8 + i0] + (gr[8 + i1] - gr[8 + i0]) * w;
        const float u = std::clamp((std::hypot(x, z) - 1.1f) / 1.5f, -0.6f, 1.4f);
        return in + (out - in) * u;
      };
      struct Box {
        V3 at, x, z, h;
        int col;
      };
      auto box = [&](int i) {
        const uint32_t h = uint32_t(i) * 2654435761u ^ uint32_t(th.colour) * 97u;
        const int ring = i < 10 ? 0 : i < 18 ? 1 : 2;
        const int k = ring == 0 ? i : ring == 1 ? i - 10 : i - 18, per = ring == 0 ? 10 : ring == 1 ? 8 : 6;
        const float a = 6.2831853f * (float(k) + (ring == 1 ? 0.5f : ring == 2 ? 0.25f : 0.0f)) / float(per) +
                        (ring == 2 ? 0.15f : 0.3f) * Rand01(h);
        const float r = ring == 0 ? 1.5f + 0.25f * Rand01(h >> 7) : ring == 1 ? 2.45f + 0.2f * Rand01(h >> 7) : 1.0f + 0.1f * Rand01(h >> 7);
        const float s = ring == 2 ? 0.22f + 0.1f * Rand01(h >> 13) : 0.28f + 0.16f * Rand01(h >> 13);
        const float spin = 6.2831853f * Rand01(h >> 17);
        Box b;
        b.x = {std::cos(spin), 0, std::sin(spin)}, b.z = {-std::sin(spin), 0, std::cos(spin)};
        b.h = {s, s * 0.8f, s * (0.8f + 0.4f * Rand01(h >> 21))};
        b.col = int(h >> 25) % 4;
        const float cx = std::cos(a) * r, cz = std::sin(a) * r;
        float low = 1e9f;
        for (int q = 0; q < 4; ++q) {
          const float sx = (q & 1) ? b.h.x : -b.h.x, sz = (q & 2) ? b.h.z : -b.h.z;
          low = std::min(low, ground(cx + b.x.x * sx + b.z.x * sz, cz + b.x.z * sx + b.z.z * sz));
        }
        b.at = c + V3{cx, low - 0.03f + b.h.y, cz};
        return b;
      };
      static const int kOn[6] = {0, 2, 4, 6, 8, 5};  // the first ring's presents the last 6 stand on
      // NXR_XMAS_OLD_PILE=1: the pile as it was before (4 rings, the later stacked over the earlier on flat ground), for
      // the before and after pictures.
      static const bool old_pile = [] {
        const char* e = std::getenv("NXR_XMAS_OLD_PILE");
        return e && *e == '1';
      }();
      for (int i = 0; old_pile && i < n; ++i) {
        const uint32_t h = uint32_t(i) * 2654435761u ^ uint32_t(th.colour) * 97u;
        const int ring = i < 10 ? 0 : i < 18 ? 1 : i < 24 ? 2 : 3;
        const int in_ring = ring == 0 ? i : ring == 1 ? i - 10 : ring == 2 ? i - 18 : i - 24;
        const int per = ring == 0 ? 10 : ring == 1 ? 8 : 6;
        const float a = 6.2831853f * (float(in_ring) + 0.5f * float(ring & 1)) / float(per) + 0.3f * Rand01(h);
        const float r = 1.5f + 0.35f * float(ring == 1) - 0.35f * float(ring >= 2) + 0.4f * Rand01(h >> 7);
        const float s = 0.28f + 0.16f * Rand01(h >> 13);
        const float y = s * 0.8f + 0.55f * float(ring) + (ring ? 0.1f : 0.0f);
        const float spin = 6.2831853f * Rand01(h >> 17);
        const V3 x{std::cos(spin), 0, std::sin(spin)}, z{-std::sin(spin), 0, std::cos(spin)};
        PresentBox(m, c + V3{std::cos(a) * r, y - 0.05f, std::sin(a) * r}, x, {0, 1, 0}, z,
                   {s, s * 0.8f, s * (0.8f + 0.4f * Rand01(h >> 21))}, int(h >> 25) % 4, 0.35f);
      }
      for (int i = 0; !old_pile && i < n; ++i) {
        Box b;
        if (i < 24) {
          b = box(i);
        } else {  // on top of one of the first ring's, smaller, turned its own way
          const Box under = box(kOn[i - 24]);
          const uint32_t h = uint32_t(i) * 2654435761u ^ uint32_t(th.colour) * 97u;
          const float s = 0.7f * std::min(under.h.x, under.h.z), spin = 6.2831853f * Rand01(h >> 17);
          b.x = {std::cos(spin), 0, std::sin(spin)}, b.z = {-std::sin(spin), 0, std::cos(spin)};
          b.h = {s, s * 0.8f, s};
          b.col = int(h >> 25) % 4;
          b.at = under.at + V3{0, under.h.y + b.h.y, 0};
        }
        PresentBox(m, b.at, b.x, {0, 1, 0}, b.z, b.h, b.col, 0.35f);
      }
      break;
    }
    case BossScene::kParcel: {
      const float h = std::max(th.size, 0.2f) * 0.5f;
      const int col = th.colour % 5;
      // (A dropped one bobbed 8 cm up and down until the polish pass, 14 Dec 2026: in the air half the time. Its glow
      // and sparks below still pulse.)
      const V3 at = c + V3{0, h * 0.8f, 0};
      const float a = th.turn;
      const V3 x{std::cos(a), 0, std::sin(a)}, z{-std::sin(a), 0, std::cos(a)};
      PresentBox(m, at, x, {0, 1, 0}, z, {h, h * 0.8f, h}, col, 0.35f);
      m.mat = kPlain;
      if (col == 4) {  // the golden one's twinkle and glow
        for (int i = 0; i < 6; ++i) {
          const float b = float(t) * 1.4f + 1.047f * float(i);
          m.Gem(at + V3{std::cos(b) * h * 2.0f, h * (0.4f + 0.8f * float(i & 1)), std::sin(b) * h * 2.0f}, h * 0.13f, kStar,
                3.0f + 0.1f * float(i));
        }
        fx.Puff(at, h * 4.0f, kFxGlow, kGold, 0.55f, th.turn);
      }
      if (amount > 0.0f) {  // dropped: a pulsing glow and sparks round it, fading as its time runs out
        const float pulse = 0.5f + 0.5f * float(std::sin(t * 6.0 + th.turn));
        fx.Puff(at, h * (3.0f + pulse), kFxGlow, col == 4 ? kGold : kStar, 0.35f * amount + 0.2f * pulse * amount, th.turn + 3.0f);
        for (int i = 0; i < 4; ++i) {
          const float b = -float(t) * 2.2f + 1.5708f * float(i);
          m.Gem(at + V3{std::cos(b) * h * 1.6f, h * 0.2f, std::sin(b) * h * 1.6f}, h * 0.1f, kGold, 2.8f * amount);
        }
      }
      break;
    }
    case BossScene::kCarried: {
      V3 f = Of(th.fwd);
      f.y = 0;
      f = Dot(f, f) < 1e-6f ? V3{0, 0, 1} : Norm(f);
      // On the soldier drawn nearest (his head's top and the way his face looks), else where the state has him.
      float top[3], front[2];
      V3 back;
      if (ChristmasHeadNear(th.pos, 2.5f, top, front)) {
        const V3 ff = Norm(V3{front[0], 0, front[1]});
        if (Dot(ff, ff) > 0.5f) f = ff;
        back = Of(top) + V3{0, -0.78f, 0} - f * 0.28f;  // (its middle between the shoulder blades: run p2 had it at the head)
      } else {
        back = c + V3{0, 1.25f, 0} - f * 0.32f;
      }
      const V3 up{0, 1, 0}, side = Norm(Cross(up, f));
      const int n = std::clamp(int(th.size + 0.5f), 1, 3);
      float y = 0.0f;
      for (int i = 0; i < n; ++i) {
        const float s = 0.22f - 0.03f * float(i);
        const bool gold = th.colour == 4 && i == 0;
        const V3 at = back + up * (y + s * 0.85f) - f * (0.03f * float(i));
        PresentBox(m, at, side, up, f * -1.0f, {s, s * 0.85f, s * 0.7f}, gold ? 4 : (i + int(th.turn)) % 4, 0.4f);
        if (gold) fx.Puff(at, 1.0f, kFxGlow, kGold, 0.4f, th.turn);
        y += s * 1.7f;
      }
      // The straps over his shoulders (in the present's own frame: in the world's, the leather's photo slid over them as
      // he ran).
      m.Frame(back, side, up, f, 1.0f);
      m.mat = kMatLeather;
      for (float e : {-1.0f, 1.0f}) {
        const V3 a = back + side * (e * 0.13f) + up * 0.38f, b = back + side * (e * 0.15f) + f * 0.32f + up * 0.3f;
        m.Tube(a, b, 0.025f, 0.025f, 4, kCoal, 0.05f);
        m.Tube(b, b - up * 0.4f, 0.025f, 0.025f, 4, kCoal, 0.05f);
      }
      break;
    }
    default:
      break;
  }
}

void BuildWorld(const BossScene& s, double t, V3 eye, std::vector<float>& out, std::vector<float>& fx_out) {
  Mesh m;
  m.data.swap(out);
  m.data.clear();
  Fx fx;
  fx.m.data.swap(fx_out);
  fx.m.data.clear();
  fx.eye = eye;
  const float tf = float(std::fmod(t, 3600.0));
  const int paper[4] = {kRed, kPaperGreen, kPaperBlue, kGold};
  const int ribbon[4] = {kGold, kRed, kSilver, kRed};
  const float sea = s.on ? 215.0f : 0.0f;  // (bf/src/xmas_boss_shared.h kSeaLevel: the boss mode's things only)
  for (const BossScene::Thing& th : s.things) {
    m.Unframe();
    const V3 c = Of(th.pos);
    if (th.kind == BossScene::kPresent) {
      const float h = th.size * 0.5f, a = th.turn;
      const V3 x{std::cos(a), 0, std::sin(a)}, z{-std::sin(a), 0, std::cos(a)};
      const V3 y = Norm(V3{0.25f * std::sin(a * 0.7f), 1, 0.25f * std::cos(a * 0.6f)});
      const V3 x2 = Norm(Cross(y, z)), z2 = Norm(Cross(x2, y));
      m.Frame(c, x2, y, z2, 1.0f / std::max(h, 0.1f));
      m.mat = kMatPaper;
      m.Box(c, x2, y, z2, {h, h * 0.8f, h}, paper[th.colour % 4], 0.35f);
      m.mat = kMatRibbon;
      m.Box(c, x2, y, z2, {h * 1.03f, h * 0.83f, h * 0.16f}, ribbon[th.colour % 4], 0.8f);
      m.Box(c, x2, y, z2, {h * 0.16f, h * 0.83f, h * 1.03f}, ribbon[th.colour % 4], 0.8f);
      m.Sphere(c + y * (h * 0.95f), h * 0.3f, 8, 4, ribbon[th.colour % 4], 0.8f, 0.6f);
      m.Unframe();
      // Its trail of sparks (gold) behind it a little: three bulbs, and their glow.
      for (int i = 1; i <= 3; ++i) m.Gem(c + y * (-h * 1.2f * float(i)), h * 0.18f, kGold, 2.0f);
      fx.Puff(c - y * (h * 2.0f), h * 1.6f, kFxGlow, kGold, 0.3f, float(th.colour));
    } else if (th.kind == BossScene::kBauble) {
      const int col[4] = {kRed, kBlue, kGold, kSilver};
      const float pulse = 0.8f + 0.6f * float(0.5 + 0.5 * std::sin(t * 9.0 + th.turn));
      m.Frame(c, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0f / std::max(th.size, 0.1f));
      m.mat = kMatGlass;
      m.Sphere(c, th.size, 14, 9, col[th.colour % 4], pulse);
      m.mat = kMatMetal;
      m.Tube(c + V3{0, th.size * 0.9f, 0}, c + V3{0, th.size * 1.35f, 0}, th.size * 0.3f, th.size * 0.3f, 8, kGold, 0.4f);
      m.Unframe();
      // Its fuse: a sputtering spark.
      m.Gem(c + V3{0, th.size * 1.55f, 0}, th.size * (0.25f + 0.1f * float(std::sin(t * 31.0 + th.turn))), kStar, 3.5f);
      fx.Puff(c + V3{0, th.size * 1.55f, 0}, th.size * 0.9f, kFxGlow, kOrange, 0.55f, th.turn);
    } else if (th.kind >= BossScene::kGift && th.kind <= BossScene::kCoal) {
      m.Frame(c, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0f);  // (a thing that sets none: metres about its middle)
      BuildRaidThing(m, th, t);
      m.Unframe();
    } else if (th.kind >= BossScene::kFirTree && th.kind <= BossScene::kCarried) {
      BuildPresentThing(m, fx, th, t);
      m.Unframe();
    } else if (th.kind == BossScene::kShardIce) {
      // A cluster of ice shards along its flight, cold light in it, a trail of frost.
      const V3 f = Norm(Of(th.fwd));
      V3 sx = Cross(f, V3{0, 1, 0});
      sx = Dot(sx, sx) < 1e-6f ? V3{1, 0, 0} : Norm(sx);
      const V3 sy = Cross(sx, f);
      m.Frame(c, sx, sy, f, 1.0f / std::max(th.size, 0.1f));
      m.mat = kMatIce;
      const float L = th.size * 2.4f, W = th.size * 0.5f;
      for (int k = 0; k < 3; ++k) {
        const float sc = k == 0 ? 1.0f : 0.55f;
        const V3 off = k == 0 ? V3{} : (sx * (k == 1 ? 1.0f : -1.0f) + sy * 0.4f) * (W * 1.2f);
        const float spin = th.turn + float(k) * 2.0f;
        const V3 a = (sx * std::cos(spin) + sy * std::sin(spin)) * (W * sc), b = (sy * std::cos(spin) - sx * std::sin(spin)) * (W * sc);
        const V3 tip = c + off + f * (L * sc), tail = c + off - f * (L * 0.45f * sc);
        const V3 ring[4] = {c + off + a, c + off + b, c + off - a, c + off - b};
        for (int e = 0; e < 4; ++e) {
          m.Tri(ring[e], ring[(e + 1) % 4], tip, kIce, 0.9f);
          m.Tri(ring[(e + 1) % 4], ring[e], tail, kIce, 0.9f);
        }
      }
      m.Unframe();
      for (int k = 1; k <= 3; ++k)
        fx.Puff(c - f * (th.size * 2.2f * float(k)), th.size * (0.9f + 0.4f * float(k)), kFxSpray, kIce, 0.4f / float(k),
                th.turn + float(k));
      fx.Puff(c, th.size * 2.0f, kFxGlow, kIce, 0.45f, th.turn);
    } else if (th.kind == BossScene::kPlume) {
      SprayColumn(m, fx, c, th.size, Clamp01(th.turn), uint32_t(th.colour) * 977u + uint32_t(c.x * 3.0f), th.size * 0.35f);
    } else if (th.kind == BossScene::kRing) {
      const float age = Clamp01(th.turn);
      SeaRing(m, fx, c, th.size * (0.15f + 0.85f * std::sqrt(age)), 2.5f + 8.0f * age, th.amount * 3.0f * (1.0f - age),
              0.9f * (1.0f - age), uint32_t(th.colour) * 131u);
    } else if (th.kind == BossScene::kGlow) {
      const float age = Clamp01(th.turn);
      const int cols[4] = {kIce, kGold, kRed, kOrange};
      fx.Puff(c, th.size * (0.6f + 0.6f * age), kFxGlow, cols[th.colour % 4], 1.3f * (1.0f - age) * (1.0f - age), th.turn);
    } else if (th.kind == BossScene::kBat) {
      BuildBat(m, fx, c, Of(th.fwd), th.turn, th.colour);
    } else if (th.kind == BossScene::kGinger) {
      BuildGinger(m, fx, c, Of(th.fwd), th.turn, th.amount, (th.colour & 4) != 0, th.colour & 3);
    } else if (th.kind == BossScene::kAngel) {
      BuildAngel(m, fx, c, Of(th.fwd), th.turn, th.colour, s.stage >= 3);
    } else if (th.kind == BossScene::kBoltMark) {
      // The strike's mark: a pillar of cold light growing over it, brighter as the strike comes.
      const float u = Clamp01(th.turn), flick = 0.75f + 0.25f * std::sin(tf * 40.0f + th.pos[0]);
      fx.Streak(c, c + V3{0, 10.0f + 70.0f * u, 0}, 3.0f + 4.0f * u, kFxLine, kIce, (0.25f + 0.9f * u * u) * flick, th.pos[2]);
      fx.Puff(c + V3{0, 1.0f, 0}, 4.0f + 8.0f * u, kFxGlow, kIce, 0.4f + 0.8f * u, th.pos[0]);
    } else {
      // A burst: shards flung out (age `turn`, 0 to 1), bright then fading as they fall.
      const float age = std::clamp(th.turn, 0.0f, 1.0f);
      const int shards = th.kind == BossScene::kSparks ? 18 : th.kind == BossScene::kBlast ? 26 : 22;
      for (int i = 0; i < shards; ++i) {
        const uint32_t h = (uint32_t(i) * 2654435761u) ^ (uint32_t(th.colour) * 40503u);
        const float a = float(h % 6283) / 1000.0f, e = float((h >> 13) % 1000) / 1000.0f;
        const float up = th.kind == BossScene::kSplash ? 0.7f + 0.3f * e : (e - 0.3f);
        const V3 d = Norm(V3{std::cos(a), up, std::sin(a)});
        const float reach = th.size * (0.3f + 0.7f * std::sqrt(age));
        const V3 p = c + d * reach + V3{0, -th.size * 0.6f * age * age, 0};
        const float r = th.size * (th.kind == BossScene::kSplash ? 0.09f : 0.06f) * (1.0f - 0.7f * age);
        int kind = th.kind == BossScene::kSplash ? kSnow : (i % 3 == 0 ? kStar : i % 3 == 1 ? kOrange : kRed);
        if (th.kind == BossScene::kSparks) kind = (i % 2) ? kGold : kTinselSilver;
        const float glow = th.kind == BossScene::kSplash ? 0.3f : 3.0f * (1.0f - age) + 0.2f;
        m.Gem(p, r, kind, std::min(glow, 2.99f));
      }
      if (th.kind == BossScene::kBlast && age < 0.35f)  // its flash
        m.Sphere(c, th.size * (0.25f + age), 10, 6, kStar, 2.8f * (1.0f - age / 0.35f));
      if (s.tree) {  // (D426: their smoke, spray and light; Santa's Air Raid's bursts as they were)
        if (th.kind == BossScene::kBlast) {
          fx.Puff(c, th.size * (0.5f + 0.8f * age), kFxGlow, kOrange, 1.2f * (1.0f - age) * (1.0f - age), float(th.colour));
          for (int k = 0; k < 4; ++k)
            fx.Puff(c + V3{0, th.size * 0.4f * age * float(k + 1), 0}, th.size * (0.3f + 0.4f * age) * (1.0f + 0.3f * float(k)),
                    kFxWisp, kCoal, 0.6f * (1.0f - age), float(th.colour * 4 + k), age * 2.0f);
        } else if (th.kind == BossScene::kSplash) {
          SprayColumn(m, fx, c, th.size * 0.7f, age, uint32_t(th.colour) * 53u + 7u, th.size * 0.4f);
        } else if (th.kind == BossScene::kSparks) {
          fx.Puff(c, th.size * (0.3f + 0.5f * age), kFxGlow, kGold, 1.0f * (1.0f - age) * (1.0f - age), float(th.colour));
        }
      }
    }
  }
  // The waves (D426: a pair, one at each carrier): a wall of sea across its way, leaning forward, its crest's curling
  // foam and its spray, a band of foam left behind it.
  for (const BossScene::Wall& w : s.walls) {
    const V3 dir = Norm(V3{w.dir[0], 0, w.dir[1]}), across = Norm(Cross(V3{0, 1, 0}, dir));
    const V3 base = Of(w.at);
    const int segs = 40;
    for (int i = 0; i < segs; ++i) {
      const float u0 = float(i) / segs - 0.5f, u1 = float(i + 1) / segs - 0.5f;
      // Lower at its ends; a ripple along it.
      auto top = [&](float u) {
        const float hh = w.height * (1.0f - 3.2f * u * u) * (0.9f + 0.1f * float(std::sin(u * 31.0 + t * 3.0)));
        return std::max(hh, 0.5f);
      };
      const V3 a0 = base + across * (u0 * w.width), a1 = base + across * (u1 * w.width);
      const float h0 = top(u0), h1 = top(u1);
      const V3 back0 = a0 - dir * (h0 * 1.6f), back1 = a1 - dir * (h1 * 1.6f);
      const V3 crest0 = a0 + V3{0, h0, 0} + dir * (h0 * 0.25f), crest1 = a1 + V3{0, h1, 0} + dir * (h1 * 0.25f);
      const V3 lip0 = crest0 + dir * (h0 * 0.3f) + V3{0, -h0 * 0.35f, 0}, lip1 = crest1 + dir * (h1 * 0.3f) + V3{0, -h1 * 0.35f, 0};
      m.Frame(base, across, {0, 1, 0}, dir, 0.25f);
      m.mat = kMatWater;
      m.Quad(a0, a1, crest1, crest0, kSea, 0.05f);         // its face
      m.Quad(back0, crest0, crest1, back1, kSea, 0.05f);   // its back
      m.mat = kMatSeaFoam;
      m.Quad(crest0, crest1, lip1, lip0, kSnow, 0.15f);    // its curling foam
      if (i % 2 == 0) m.Sphere(crest0 + V3{0, h0 * 0.08f, 0}, std::max(h0 * 0.18f, 0.4f), 6, 3, kSnow, 0.15f, 0.7f);
      m.Unframe();
      if (i % 3 == 0)
        fx.Puff(crest0 + V3{0, h0 * 0.25f, 0} - dir * (h0 * 0.3f), h0 * 0.75f, kFxSpray, kSnow, 0.55f,
                float(i) + w.at[0] * 0.01f, tf * 0.4f + float(i));
      const V3 b0 = back0 - dir * 34.0f + V3{0, 0.5f, 0}, b1 = back1 - dir * 34.0f + V3{0, 0.5f, 0};
      fx.Band(back0 + V3{0, 0.5f, 0}, back1 + V3{0, 0.5f, 0}, b0, b1, kSnow, 0.55f);
    }
  }
  m.Unframe();
  // The strips: flat glowing bars a little over what they lie on (the deck's edges, a landing's mark).
  const int strip_kind[3] = {kRed, kGold, kIce};
  for (const BossScene::Strip& st : s.strips) {
    const V3 a = Of(st.from), b = Of(st.to);
    const V3 d = Norm(b - a), side = Norm(Cross(V3{0, 1, 0}, d)) * (st.width * 0.5f), lift{0, 0.06f, 0};
    const int kind = strip_kind[std::min<int>(st.colour, 2)];
    m.Quad(a - side + lift, b - side + lift, b + side + lift, a + side + lift, kind, std::min(st.glow, 2.99f));
  }
  if (!s.tree) {
    out.swap(m.data), fx_out.swap(fx.m.data);
    return;
  }
  const Pose pose(s);
  const V3 foot = Of(s.at);
  const float scale = pose.scale;
  // The rise's wake (and the sinking's): rings of swell and foam spreading from it every few seconds, the sea
  // churned white round its trunk, a curtain of spray where its tiers break the surface, mist low over it all.
  if (s.wake >= 0.0f) {
    const V3 c{foot.x, sea, foot.z};
    const float moving = s.wake_rise > 0.0f && s.wake_rise < 1.0f ? 1.0f : 1.0f - SmoothF(0.0f, 25.0f, s.wake - 26.0f);
    for (int k = 0; k < 12; ++k) {
      const float born = 2.4f * float(k);
      const float age = (s.wake - born) / 24.0f;
      if (age <= 0.0f || age >= 1.0f || born > 30.0f) continue;
      SeaRing(m, fx, c, 32.0f * scale + 210.0f * std::sqrt(age), 3.0f + 9.0f * age, 4.5f * (1.0f - age) * (k < 8 ? 1.0f : 0.5f),
              0.85f * (1.0f - age), uint32_t(k) * 977u);
    }
    if (moving > 0.01f) {
      // The churned sea: foam bands round the trunk out past its lowest tier.
      const float r0 = 8.0f * scale, r1 = 38.0f * scale;
      for (int ring = 0; ring < 3; ++ring) {
        const float ra = r0 + (r1 - r0) * float(ring) / 3.0f, rb = r0 + (r1 - r0) * float(ring + 1) / 3.0f;
        for (int i = 0; i < 32; ++i) {
          const float a0 = 6.2831853f * float(i) / 32.0f + tf * 0.05f, a1 = 6.2831853f * float(i + 1) / 32.0f + tf * 0.05f;
          fx.Band(c + V3{std::cos(a0) * ra, 0.4f, std::sin(a0) * ra}, c + V3{std::cos(a1) * ra, 0.4f, std::sin(a1) * ra},
                  c + V3{std::cos(a0) * rb, 0.4f, std::sin(a0) * rb}, c + V3{std::cos(a1) * rb, 0.4f, std::sin(a1) * rb}, kSnow,
                  0.8f * moving);
        }
      }
      // The spray curtain round it: each puff thrown up and falling on its own beat.
      for (int k = 0; k < 20; ++k) {
        const float a = 6.2831853f * (float(k) + Rand01(k * 3u)) / 20.0f;
        const float ph = std::fmod(s.wake * (0.32f + 0.12f * Rand01(k * 7u)) + Rand01(k * 11u), 1.0f);
        const float r = 30.0f * scale * (0.9f + 0.25f * ph);
        const float h = 34.0f * scale * std::sin(ph * 3.14159f) * (0.6f + 0.4f * Rand01(k * 5u));
        fx.Puff(c + V3{std::cos(a) * r, h + 3.0f, std::sin(a) * r}, (10.0f + 16.0f * ph) * scale * 0.7f, kFxSpray, kSnow,
                0.75f * (1.0f - ph * ph) * moving, float(k), ph * 2.0f + a);
      }
      // Mist low round it: six puffs (run b8: ten of 66 m, overlapping over the whole view, took the effects to 0.6 to
      // 1.2 ms a frame at 3200 x 1800 while it rose and fell; these cost about a quarter of that).
      for (int k = 0; k < 6; ++k) {
        const float a = 6.2831853f * float(k) / 6.0f + tf * 0.02f;
        const float r = 46.0f * scale;
        fx.Puff(c + V3{std::cos(a) * r, 8.0f, std::sin(a) * r}, 27.0f * scale, kFxSpray, kSilver, 0.34f * moving,
                float(k) + 40.0f, tf * 0.05f + a);
      }
    }
  }
  // The sea streaming off it: sheets of water pouring off its tiers' rims while it is soaked, thinning to rivulets;
  // drops falling from the rims to the sea (solid, catching the light).
  if (s.wet > 0.02f && s.wake_rise > 0.05f) {
    const float wet = Clamp01(s.wet);
    for (int i = 0; i < 5; ++i) {
      const Tier& tr = kTiers[i];
      for (int j = 0; j < 12; ++j) {
        const float a = 6.2831853f * (float(j) + 0.5f * Rand01(i * 50u + j)) / 12.0f + 0.37f * float(i);
        const V3 rim = pose(V3{std::cos(a) * tr.r * 1.0f, tr.bottom + 0.2f, std::sin(a) * tr.r * 1.0f});
        if (rim.y < sea + 1.0f) continue;
        const float len = std::min(rim.y - sea, (6.0f + 22.0f * wet) * scale);
        fx.Streak(rim, rim + V3{0, -len, 0}, (0.6f + 3.4f * wet * wet) * scale, kFxStreak, kSilver, 0.25f + 0.55f * wet,
                  float(i * 12 + j));
        if (wet > 0.4f && rim.y - len < sea + 2.0f)  // where a sheet meets the sea: its spray
          fx.Puff(V3{rim.x, sea + 2.0f, rim.z}, 4.0f * scale * wet, kFxSpray, kSnow, 0.5f * wet, float(j + i * 7), tf + a);
      }
    }
    const int drops = int(70.0f * wet);
    for (int k = 0; k < drops; ++k) {
      const int ti = int(Rand01(k * 3u + 1u) * 5.0f) % 5;
      const Tier& tr = kTiers[ti];
      const float a = 6.2831853f * Rand01(k * 7u + 2u);
      const V3 rim = pose(V3{std::cos(a) * tr.r * 0.98f, tr.bottom, std::sin(a) * tr.r * 0.98f});
      const float fall = rim.y - sea;
      if (fall < 1.0f) continue;
      const float T = std::sqrt(2.0f * fall / 9.8f);
      const float ph = std::fmod(tf / T + Rand01(k * 13u + 5u), 1.0f) * T;
      const V3 p = rim + V3{0, -4.9f * ph * ph, 0};
      m.Gem(p, 0.28f * scale, kIce, 0.5f);
    }
  }
  // The hurricane over its head (stage 3): a dark disc of cloud spinning round its middle, its eye over the tree's
  // star and a funnel down to it, lightning moving in it; ragged wisps round its edge.
  if (s.storm > 0.01f) {
    const V3 C = Of(s.storm_at);
    const float grow = SmoothF(0.0f, 1.0f, s.storm);
    const float R = s.storm_radius * (0.25f + 0.75f * grow);
    const float spin = tf * 0.35f;
    const int rings = 7, segs = 40;
    auto at = [&](int j, int i, float side, V3& w, V3& q) {
      const float u = float(j) / float(rings);
      const float a0 = 6.2831853f * float(i % segs) / float(segs);
      const float a = a0 + spin * (1.3f - 0.7f * u) + u * 2.2f;
      const float lump = Rand01(uint32_t(j) * 101u + uint32_t(i % segs) * 7u);
      const float rr = R * (0.12f + 0.88f * u) * (1.0f + 0.08f * (lump - 0.5f));
      const float thick = (26.0f * (1.0f - u * u) + 7.0f) * (0.7f + 0.6f * lump) * (0.4f + 0.6f * grow);
      const float y = side > 0 ? thick * 0.55f : -thick * 0.35f - 6.0f * (1.0f - u);
      w = C + V3{std::cos(a) * rr, y, std::sin(a) * rr};
      q = V3{std::cos(a0) * (0.12f + 0.88f * u) * 8.0f, y * 0.06f + side, std::sin(a0) * (0.12f + 0.88f * u) * 8.0f};
    };
    m.mat = kMatCloud;
    // Its underside first: seen from the sea, its top then fails the depth test instead of being shaded and covered
    // (run b6: the opaque pass 0.14 to 0.30 ms with the storm up, at 3200 x 1800).
    for (float side : {-1.0f, 1.0f})
      for (int j = 0; j < rings; ++j)
        for (int i = 0; i < segs; ++i) {
          V3 w[4], q[4];
          at(j, i, side, w[0], q[0]), at(j + 1, i, side, w[1], q[1]), at(j + 1, i + 1, side, w[2], q[2]), at(j, i + 1, side, w[3], q[3]);
          const V3 n = Norm(Cross(w[1] - w[0], w[2] - w[0])) * (side > 0 ? 1.0f : -1.0f);
          for (int k : {0, 1, 2, 0, 2, 3}) m.Raw(w[k], q[k], n, kCoal, 0.0f);
        }
    for (int i = 0; i < segs; ++i) {  // its rim
      V3 a[2], b[2], qa[2], qb[2];
      at(rings, i, 1.0f, a[0], qa[0]), at(rings, i + 1, 1.0f, a[1], qa[1]);
      at(rings, i, -1.0f, b[0], qb[0]), at(rings, i + 1, -1.0f, b[1], qb[1]);
      const V3 n = Norm(a[0] - C);
      const V3 ps[6] = {a[0], a[1], b[1], a[0], b[1], b[0]}, qs[6] = {qa[0], qa[1], qb[1], qa[0], qb[1], qb[0]};
      for (int k = 0; k < 6; ++k) m.Raw(ps[k], qs[k], n, kCoal, 0.0f);
    }
    // The funnel: a twisting tube of cloud from the disc's eye down to the star, once the storm is grown.
    const float reach = SmoothF(0.35f, 1.0f, s.storm);
    if (reach > 0.01f) {
      const V3 top = C + V3{0, -8.0f, 0}, star = pose(V3{0, 95.0f, 0});
      const V3 bottom = top + (star - top) * reach;
      V3 prev = top;
      for (int k = 1; k <= 6; ++k) {
        const float u = float(k) / 6.0f;
        const V3 p = top + (bottom - top) * u + V3{std::sin(tf * 1.3f + u * 5.0f) * 5.0f * u, 0, std::cos(tf * 1.1f + u * 4.0f) * 5.0f * u};
        const float r0 = 26.0f * (1.0f - float(k - 1) / 6.0f * 0.8f), r1 = 26.0f * (1.0f - u * 0.8f);
        m.Frame(C, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 0.1f);
        m.Tube(prev, p, r0, r1, 14, kCoal, 0.0f);
        prev = p;
        fx.Puff(p, r1 * 1.6f, kFxWisp, kCoal, 0.4f * reach, float(k) + 300.0f, tf * 0.9f + u * 3.0f);
      }
    }
    m.Unframe();
    // Its ragged edge: sixteen wisps (run b10: twenty-six of 74 to 115 m, seen in every view of the sky, kept the
    // effects at 0.5 to 0.9 ms a frame through stage 3 at 3200 x 1800; these cover about a third of that).
    for (int k = 0; k < 16; ++k) {
      const float a = 6.2831853f * float(k) / 16.0f + spin * 0.9f + Rand01(k * 3u) * 0.3f;
      const float r = R * (0.8f + 0.35f * Rand01(k * 7u));
      const V3 p = C + V3{std::cos(a) * r, (Rand01(k * 11u) - 0.5f) * 22.0f, std::sin(a) * r};
      fx.Puff(p, R * (0.25f + 0.13f * Rand01(k * 13u)), kFxWisp, kCoal, 0.7f * grow, float(k) + 200.0f, a + tf * 0.2f);
    }
    // Lightning moving inside it: glows that come and go.
    for (int k = 0; k < 4; ++k) {
      const float beat = std::fmod(tf * (0.7f + 0.3f * float(k)) + Rand01(k * 17u), 1.0f);
      if (beat > 0.12f) continue;
      const float a = 6.2831853f * Rand01(uint32_t(tf * (0.7f + 0.3f * float(k))) * 7u + k);
      const V3 p = C + V3{std::cos(a) * R * 0.6f, -4.0f, std::sin(a) * R * 0.6f};
      fx.Puff(p, R * 0.5f, kFxGlow, kIce, 0.6f * (1.0f - beat / 0.12f) * grow, float(k));
    }
  }
  // Lightning strikes: a jagged bolt (its core solid and white hot, its glow round it), two branches, a flash where it
  // lands; flickering out over its age.
  std::vector<V3> path, branch;
  for (const BossScene::Bolt& b : s.bolts) {
    const float age = Clamp01(b.age);
    const bool lit = age < 0.18f || (age > 0.28f && age < 0.42f) || (age > 0.55f && age < 0.62f);
    const V3 from = Of(b.from), to = Of(b.to);
    if (lit) {
      BoltPath(from, to, b.seed, 14, path);
      for (size_t i = 0; i + 1 < path.size(); ++i) {
        m.Tube(path[i], path[i + 1], 0.7f, 0.7f, 5, kIce, 2.95f);
        fx.Streak(path[i], path[i + 1], 9.0f, kFxLine, kIce, 0.9f, float(b.seed % 100u));
      }
      for (int br = 0; br < 2; ++br) {
        const V3 start = path[4 + br * 4];
        const V3 end = start + (to - from) * 0.25f + V3{(Rand01(b.seed + br * 31u) - 0.5f) * 60.0f, 0, (Rand01(b.seed + br * 37u) - 0.5f) * 60.0f};
        BoltPath(start, end, b.seed * 3u + br, 6, branch);
        for (size_t i = 0; i + 1 < branch.size(); ++i) {
          m.Tube(branch[i], branch[i + 1], 0.35f, 0.3f, 4, kIce, 2.95f);
          fx.Streak(branch[i], branch[i + 1], 4.0f, kFxLine, kIce, 0.6f, float(br));
        }
      }
    }
    fx.Puff(to + V3{0, 3.0f, 0}, 22.0f * (1.0f - 0.5f * age), kFxGlow, kIce, 1.4f * (1.0f - age) * (1.0f - age), float(b.seed % 50u));
    if (std::abs(to.y - sea) < 3.0f)
      SprayColumn(m, fx, to, 26.0f, age, b.seed, 6.0f);
  }
  out.swap(m.data), fx_out.swap(fx.m.data);
}

struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float to_sun[4];
  float key[4], sky[4];
  float gain[4];  // the sun's, the sky's, the glow's, the clock
  float boss[4];  // its foot (x, y, z) and its yaw
  float pose[4];  // its lean (x, z), its height's scale, its mouth
  float glow[4];  // its eyes, its roots, a hit's flash, its rage
  float arms[4];  // its left and right arms raised (radians)
  float eye[4];   // the camera's place (from the partition's projection: where clip x, y and w are 0)
  float more[4];   // D426: its scale, its wetness, its stage, a lightning flash
  float more2[4];  // D426: a stage's change (0 to 1), the storm (0 to 1)
};

// The camera's place from a world-view-projection's rows (clip = row . (world, 1)): the point where clip x, y and w
// are all 0. False if the rows do not meet in one point.
bool EyeOf(const float wvp[4][4], float eye[3]) {
  const float* r[3] = {wvp[0], wvp[1], wvp[3]};
  const double a = r[0][0], b = r[0][1], c = r[0][2], d = r[1][0], e = r[1][1], f = r[1][2], g = r[2][0], h = r[2][1],
               i = r[2][2];
  const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  if (!std::isfinite(det) || std::abs(det) < 1e-12) return false;
  const double y0 = -r[0][3], y1 = -r[1][3], y2 = -r[2][3];
  eye[0] = float((y0 * (e * i - f * h) - b * (y1 * i - f * y2) + c * (y1 * h - e * y2)) / det);
  eye[1] = float((a * (y1 * i - f * y2) - y0 * (d * i - f * g) + c * (d * y2 - y1 * g)) / det);
  eye[2] = float((a * (e * y2 - y1 * h) - b * (d * y2 - y1 * g) + y0 * (d * h - e * g)) / det);
  return std::isfinite(eye[0]) && std::isfinite(eye[1]) && std::isfinite(eye[2]);
}

constexpr const char* kCommon = R"GLSL(
#version 450
layout(std140, set = 0, binding = 0) uniform BossConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_sun, k_key, k_sky, k_gain;
  vec4 k_boss, k_pose, k_glow, k_arms;
  vec4 k_eye;  // the camera's place (the materials' highlights)
  vec4 k_more, k_more2;  // D426: scale, wetness, stage, flash; a stage's change, the storm
};
)GLSL";

constexpr const char* kShared = R"GLSL(
const vec3 kAlbedo[24] = vec3[](
    vec3(0.90, 0.92, 0.96), vec3(0.95, 0.42, 0.08), vec3(0.035, 0.035, 0.04), vec3(0.20, 0.12, 0.06),
    vec3(0.04, 0.17, 0.07), vec3(0.30, 0.18, 0.09), vec3(1.0, 0.10, 0.07), vec3(1.0, 0.70, 0.16),
    vec3(0.18, 0.38, 1.0), vec3(0.85, 0.90, 1.0), vec3(1.0, 0.86, 0.38), vec3(0.85, 0.62, 0.18),
    vec3(0.75, 0.80, 0.88), vec3(0.12, 1.0, 0.22), vec3(1.0, 0.62, 0.10), vec3(0.16, 0.30, 0.36),
    vec3(0.22, 0.02, 0.03), vec3(0.03, 0.11, 0.05), vec3(0.45, 0.85, 1.0), vec3(0.10, 0.55, 0.22),
    vec3(0.20, 0.45, 0.95), vec3(0.95, 0.72, 0.60), vec3(0.42, 0.27, 0.13), vec3(0.36, 0.22, 0.11));
float H3(vec3 p) {
  p = fract(p * 0.3183099 + vec3(0.11, 0.17, 0.13));
  p *= 17.0;
  return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float N3(vec3 x) {
  vec3 i = floor(x), f = fract(x);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(H3(i), H3(i + vec3(1, 0, 0)), f.x), mix(H3(i + vec3(0, 1, 0)), H3(i + vec3(1, 1, 0)), f.x), f.y),
             mix(mix(H3(i + vec3(0, 0, 1)), H3(i + vec3(1, 0, 1)), f.x), mix(H3(i + vec3(0, 1, 1)), H3(i + vec3(1, 1, 1)), f.x), f.y),
             f.z);
}
)GLSL";

constexpr const char* kVS = R"GLSL(
layout(std430, set = 0, binding = 1) readonly buffer BossVerts { vec4 g_v[]; };
layout(location = 0) out vec3 v_n;
layout(location = 1) flat out int v_kind;
layout(location = 2) out float v_glow;
layout(location = 3) flat out int v_part;
layout(location = 4) flat out int v_mat;
layout(location = 5) out vec3 v_q;  // the place in its thing's own frame (the material's pattern)
layout(location = 6) out vec3 v_w;  // the world place
vec3 TurnY(vec3 p, float a) {
  float c = cos(a), s = sin(a);
  return vec3(c * p.x + s * p.z, p.y, -s * p.x + c * p.z);
}
void main() {
  int i = gl_VertexIndex * 3;
  vec4 a = g_v[i], b = g_v[i + 1], c = g_v[i + 2];
  vec3 p = a.xyz, n = c.xyz;
  float glow = c.w;
  int part = int(b.x + 0.5);
  if (part != 0) {
    if (part == 3 || part == 4) {
      // An arm raised about its shoulder (in the x, y plane).
      float side = part == 3 ? -1.0 : 1.0;
      float ang = (part == 3 ? k_arms.x : k_arms.y) * side;
      vec3 pivot = vec3(14.0 * side, 40.0, 0.0);
      vec3 q = p - pivot;
      float cs = cos(ang), sn = sin(ang);
      p = pivot + vec3(cs * q.x - sn * q.y, sn * q.x + cs * q.y, q.z);
      n = vec3(cs * n.x - sn * n.y, sn * n.x + cs * n.y, n.z);
    } else if (part == 2) {
      p.y = 50.0 + (p.y - 50.0) * (0.35 + 1.5 * k_pose.w);  // its mouth opened about its middle
    } else if (part == 5) {
      glow *= k_glow.x;
    } else if (part == 6) {
      glow *= k_glow.y;
    }
    // Its sway and lean: more the higher (its top moved by k_pose.xy), its height scaled.
    float h = clamp(p.y / 92.0, 0.0, 1.1);
    p.y *= k_pose.z;
    p = TurnY(p, k_boss.w);
    n = TurnY(n, k_boss.w);
    p.xz += k_pose.xy * (h * h);
    p = p * k_more.x + k_boss.xyz;  // (D426: drawn at its size)
  }
  vec4 w = vec4(p, 1.0);
  vec4 clip = vec4(dot(k_wvp[0], w), dot(k_wvp[1], w), dot(k_wvp[2], w), dot(k_wvp[3], w));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_n = n;
  int code = int(a.w + 0.5);
  v_kind = code & 31;
  v_mat = code >> 5;
  v_q = b.yzw;
  v_w = p;
  v_glow = glow;
  v_part = part;
}
)GLSL";

constexpr const char* kPS = R"GLSL(
layout(location = 0) in vec3 v_n;
layout(location = 1) flat in int v_kind;
layout(location = 2) in float v_glow;
layout(location = 3) flat in int v_part;
layout(location = 4) flat in int v_mat;
layout(location = 5) in vec3 v_q;
layout(location = 6) in vec3 v_w;
layout(location = 0) out vec4 o_color;

// ---- Santa's Air Raid's materials: solid patterns from the place on the thing (v_q), faded to their mean where a
// pixel spans more than their detail (no shimmer far off).
float Fbm(vec3 x) {
  float s = 0.0, a = 0.5;
  for (int i = 0; i < 4; ++i) {
    s += a * N3(x);
    x = x * 2.03 + vec3(1.7, 9.2, 4.1);
    a *= 0.5;
  }
  return s;
}
// How much of a pattern of this frequency (per unit) a pixel still resolves: 1 near, 0 where it would alias.
float g_fw;
vec3 g_own;  // D426: a material's own light (ice, the storm's cloud)
float Keep(float freq) { return 1.0 - smoothstep(0.35, 1.1, g_fw * freq); }
// A noise's detail kept by distance: its mean (0.5) where it cannot be resolved.
float KN(vec3 x, float freq) { return mix(0.5, N3(x * freq), Keep(freq)); }
float KS(float v, float freq) { return v * Keep(freq); }  // a sine's
const vec3 kWoodCol = vec3(0.40, 0.25, 0.12);
const vec3 kRust = vec3(0.40, 0.17, 0.07);
// The material's colour, shine (strength, sharpness), how much it mirrors the sky, and its normal's bend.
void Surface(int mat, vec3 q, inout vec3 n, inout vec3 albedo, out float spec, out float sharp, out float mirror) {
  spec = 0.06, sharp = 12.0, mirror = 0.0;
  // Softer colours than the flat ones: a little less saturated and bright.
  albedo = mix(vec3(dot(albedo, vec3(0.3, 0.59, 0.11))), albedo, 0.8) * 0.82;
  if (mat == 1) {  // wrapping paper: diagonal stripes of a lighter tint, a scatter of gold dots, paper's grain
    float st = KS(smoothstep(0.35, 0.65, sin((q.x + q.y + q.z) * 7.0) * 0.5 + 0.5), 7.0);
    albedo = mix(albedo, mix(albedo, vec3(0.95, 0.93, 0.88), 0.55), st * 0.8 + (1.0 - Keep(7.0)) * 0.25);
    vec3 cell = fract(q * 2.2 + 0.25) - 0.5;
    float spot = (1.0 - smoothstep(0.12, 0.17, length(cell))) * Keep(6.0);
    albedo = mix(albedo, vec3(0.85, 0.62, 0.18), spot);
    albedo *= 0.9 + 0.1 * KN(q, 30.0);
    spec = 0.18 + 0.5 * spot, sharp = 24.0;
  } else if (mat == 2) {  // satin ribbon: fine lengthwise threads, a sheen
    albedo *= 0.85 + 0.15 * KS(sin(dot(q, vec3(3.1, 47.0, 2.3))), 47.0);
    spec = 0.6, sharp = 40.0, mirror = 0.08;
  } else if (mat == 3) {  // a balloon's rubber: smooth and glossy, a little see-through at its edges
    spec = 0.9, sharp = 70.0, mirror = 0.18;
    albedo *= 0.95 + 0.05 * KN(q, 3.0);
  } else if (mat == 4) {  // crinkled foil with a printed band of white stars along it
    float cr = KN(q * vec3(1.0, 1.0, 0.35), 4.0);
    n = normalize(n + (vec3(KN(q, 5.0), KN(q + 7.1, 5.0), KN(q + 3.3, 5.0)) - 0.5) * 0.7);
    albedo *= 0.75 + 0.45 * cr;
    float ang = atan(q.y, q.x);
    vec2 sc = vec2(ang * 1.9099, q.z * 1.2);  // six round it
    vec2 cs = fract(sc) - 0.5;
    float star = (1.0 - smoothstep(0.16, 0.24, length(cs) * (0.75 + 0.25 * cos(atan(cs.y, cs.x) * 5.0)))) * Keep(4.0);
    albedo = mix(albedo, vec3(0.92, 0.9, 0.84), star * 0.9);
    spec = mix(0.8, 0.15, star), sharp = 34.0, mirror = 0.05;
  } else if (mat == 5) {  // gold or brass: brushed, bright highlights, the sky in it
    albedo *= 0.78 + 0.22 * KN(q * vec3(1.0, 1.0, 12.0), 3.0);
    spec = 1.4, sharp = 60.0, mirror = 0.3;
  } else if (mat == 6) {  // Santa's felt: a soft weave, its folds
    albedo *= 0.8 + 0.2 * mix(0.5, Fbm(q * 9.0), Keep(9.0));
    albedo *= 0.95 + 0.05 * KS(sin(q.x * 90.0) * sin(q.y * 90.0), 90.0);
    albedo *= 0.88 + 0.12 * sin(q.y * 5.0 + 4.0 * N3(q * 1.5));
    spec = 0.05, sharp = 8.0;
  } else if (mat == 7) {  // fur trim: white and fluffy
    float fl = mix(0.5, Fbm(q * 14.0), Keep(14.0));
    albedo *= 0.72 + 0.32 * fl;
    n = normalize(n + (vec3(KN(q, 9.0), KN(q + 4.0, 9.0), KN(q + 8.0, 9.0)) - 0.5) * 0.8);
    spec = 0.04;
  } else if (mat == 8) {  // the beard: hanging strands
    albedo *= 0.74 + 0.3 * KN(vec3(q.x * 18.0, q.y * 1.5, q.z * 18.0), 1.0);
    spec = 0.08, sharp = 10.0;
  } else if (mat == 9) {  // skin: warm, a little uneven
    albedo *= 0.93 + 0.07 * KN(q, 8.0);
    spec = 0.14, sharp = 14.0;
  } else if (mat == 10) {  // wood: streaked grain along its length, darker lines
    float g = sin((q.x + q.z) * 9.0 + 6.0 * Fbm(q * vec3(1.2, 0.25, 1.2)));
    albedo = kWoodCol * (0.75 + 0.25 * KS(g, 9.0)) * (0.85 + 0.3 * KN(q, 2.0));
    spec = 0.08, sharp = 10.0;
  } else if (mat == 11) {  // a sleigh's painted boards: plank seams, a gloss, the paint worn through to wood
    float seam = 1.0 - (1.0 - smoothstep(0.0, 0.05, abs(fract(q.y * 1.4) - 0.5) - 0.42)) * Keep(9.0);
    float wear = smoothstep(0.62, 0.7, mix(0.45, Fbm(q * 1.6), Keep(2.0)));
    float grain = 0.85 + 0.15 * KS(sin(q.z * 14.0 + 5.0 * N3(q * vec3(0.5, 3.0, 0.5))), 14.0);
    albedo = mix(albedo, kWoodCol * grain, wear);
    albedo *= 0.55 + 0.45 * seam;
    spec = mix(0.45, 0.06, wear), sharp = 36.0, mirror = 0.05 * (1.0 - wear);
  } else if (mat == 12) {  // a reindeer's coat: hair lying along its body, a darker back, a pale belly
    float hair = KN(vec3(q.x * 22.0, q.y * 22.0, q.z * 2.5), 1.0);
    albedo *= 0.72 + 0.4 * hair;
    albedo = mix(albedo, albedo * 0.6, smoothstep(0.3, 0.9, n.y));
    albedo = mix(albedo, vec3(0.62, 0.52, 0.40), smoothstep(-0.2, -0.75, n.y));
    spec = 0.05;
  } else if (mat == 13) {  // antler: pale bone, streaked
    albedo = vec3(0.62, 0.55, 0.44) * (0.78 + 0.3 * KN(q * vec3(6.0, 0.8, 6.0), 4.0));
    spec = 0.2, sharp = 18.0;
  } else if (mat == 14) {  // riveted iron (painted or bare): panel seams, rivets, rust in patches and streaks
    vec2 pq = vec2(q.x + q.z, q.y);
    vec2 cell = fract(pq * vec2(0.5, 0.7));
    float seam = (1.0 - smoothstep(0.0, 0.03, min(cell.x, cell.y))) * Keep(4.0);
    vec2 rv = fract(pq * vec2(2.5, 0.7)) - vec2(0.5, 0.06);
    float rivet = (1.0 - smoothstep(0.05, 0.09, length(rv * vec2(1.0, 3.5)))) * Keep(6.0);
    float rust = smoothstep(0.5, 0.72, Fbm(q * vec3(0.5, 1.6, 0.5)) + 0.25 * (1.0 - q.y * 0.15) * KN(q, 1.0));
    albedo = mix(albedo * (0.62 + 0.25 * KN(q, 3.0)), kRust * (0.7 + 0.5 * KN(q, 6.0)), rust);
    albedo *= 1.0 - 0.45 * seam;
    albedo = mix(albedo, vec3(0.35), rivet * (1.0 - rust));
    spec = mix(0.4, 0.04, rust) + rivet * 0.6, sharp = 28.0;
  } else if (mat == 15) {  // coal: black facets with glints
    vec3 cid = floor(q * 3.0);
    float facet = H3(cid);
    albedo = vec3(0.045, 0.043, 0.045) * (0.6 + 0.9 * facet);
    n = normalize(n + (vec3(H3(cid + 1.3), H3(cid + 2.7), H3(cid + 5.1)) - 0.5) * 1.1);
    spec = 0.9 * step(0.55, facet), sharp = 45.0;
  } else if (mat == 16) {  // burlap or banner cloth: a coarse weave, darker fibres
    float w = KS(sin(q.x * 28.0 + q.z * 28.0) * sin(q.y * 28.0), 40.0);
    albedo *= 0.82 + 0.18 * w;
    albedo *= 0.8 + 0.3 * KN(q, 4.0);
    spec = 0.02;
  } else if (mat == 17) {  // leather: near black, creased, a dull shine
    albedo = vec3(0.075, 0.055, 0.045) * (0.8 + 0.4 * KN(q, 7.0));
    spec = 0.35, sharp = 22.0;
  } else if (mat == 18) {  // parachute silk: a soft sheen, faint ripstop squares
    float grid = 1.0 - (1.0 - smoothstep(0.0, 0.04, min(fract(q.x * 2.0), fract(q.z * 2.0)))) * Keep(5.0) * 0.25;
    albedo *= grid * (0.92 + 0.08 * KN(q, 2.0));
    spec = 0.35, sharp = 20.0, mirror = 0.06;
  } else if (mat == 19) {  // horn: ridged rings, darker at the root
    float ring = KS(sin(length(q) * 8.0), 8.0);
    albedo = mix(vec3(0.10, 0.08, 0.07), albedo * 0.8, smoothstep(0.0, 6.0, q.y)) * (0.8 + 0.2 * ring);
    spec = 0.3, sharp = 24.0;
  } else if (mat == 20) {  // D426: bark: furrows along its length, ridges, sea moss on its tops
    float f = N3(vec3(q.x * 0.55, q.y * 0.07, q.z * 0.55));
    float ridge = smoothstep(0.3, 0.7, f);
    albedo = mix(vec3(0.05, 0.035, 0.025), vec3(0.24, 0.16, 0.10), ridge) * (0.8 + 0.4 * KN(q, 1.7));
    albedo = mix(albedo, vec3(0.07, 0.13, 0.05), smoothstep(0.45, 0.9, n.y) * KN(q, 0.4));
    n = normalize(n + vec3(KN(q.zyx, 1.1) - 0.5, 0.0, KN(q, 1.1) - 0.5) * 0.5);
    spec = 0.05, sharp = 10.0;
  } else if (mat == 21) {  // D426: needles: tufts, lighter tips, snow lying on their tops
    float tuft = KN(q, 1.3);
    albedo *= 0.55 + 0.75 * tuft;
    albedo = mix(albedo, albedo * 1.4 + vec3(0.0, 0.03, 0.0), smoothstep(0.68, 0.9, KN(q + 3.7, 3.1)));
    // (Run b1: snow on every upward tuft read as camouflage at a distance. Now only on the flattest tops, thinner.)
    float sn = smoothstep(0.62, 0.9, n.y + (KN(q, 0.9) - 0.5) * 0.35);
    albedo = mix(albedo, vec3(0.80, 0.85, 0.92), sn * 0.55);
    n = normalize(n + (vec3(KN(q, 2.0), KN(q + 5.0, 2.0), KN(q + 9.0, 2.0)) - 0.5) * 0.8);
    spec = 0.1 + 0.2 * sn, sharp = 16.0;
  } else if (mat == 22) {  // D426: glass (a bauble): the sky mirrored in it, a sharp highlight
    albedo *= 1.15;
    spec = 1.6, sharp = 90.0, mirror = 0.45;
  } else if (mat == 23) {  // D426: ice: pale blue, cracked, a cold light in it
    albedo = vec3(0.55, 0.80, 0.95) * (0.8 + 0.3 * KN(q, 2.0));
    spec = 1.3, sharp = 70.0, mirror = 0.35;
    g_own = vec3(0.16, 0.34, 0.48);  // (run b14: at 0.10 0.22 0.32 the shards over a deck read as tan pyramids)
  } else if (mat == 24) {  // D426: snow: a soft grain, glints
    albedo = vec3(0.86, 0.90, 0.96) * (0.9 + 0.1 * KN(q, 6.0));
    float gl = step(0.985, H3(floor(q * 22.0))) * Keep(22.0);
    spec = 0.2 + 3.0 * gl, sharp = 40.0;
  } else if (mat == 25) {  // D426: gingerbread: baked, crumbs
    albedo = vec3(0.52, 0.28, 0.11) * (0.75 + 0.35 * KN(q, 3.0));
    albedo *= 1.0 - 0.35 * step(0.86, H3(floor(q * 14.0))) * Keep(14.0);
    spec = 0.12, sharp = 14.0;
  } else if (mat == 26) {  // D426: sea water: dark, rippled, the sky in it, foam streaks
    n = normalize(n + (vec3(KN(q, 1.5), 0.0, KN(q + 4.0, 1.5)) - 0.5) * 0.6);
    float foam = smoothstep(0.62, 0.8, KN(q * vec3(1.0, 3.0, 1.0) + vec3(0.0, k_gain.w * 0.6, 0.0), 0.8));
    albedo = mix(vec3(0.02, 0.09, 0.17), vec3(0.80, 0.86, 0.88), foam);
    spec = mix(1.2, 0.1, foam), sharp = 80.0, mirror = mix(0.35, 0.0, foam);
  } else if (mat == 27) {  // D426: the storm's cloud: dark billows, lightning moving in them
    // (Two octaves, not Fbm's four: a cloud half the screen at times; its billows are big and soft.)
    vec3 bq = q * 0.6 + vec3(0.0, k_gain.w * 0.03, 0.0);
    float b = 0.5 * N3(bq) + 0.25 * N3(bq * 2.03 + vec3(1.7, 9.2, 4.1)) + 0.125;
    albedo = vec3(0.13, 0.14, 0.17) * (0.5 + 1.0 * b);
    float vein = smoothstep(0.5, 0.75, N3(q * 0.9 + vec3(k_gain.w * 0.7)));
    g_own = vec3(0.55, 0.68, 1.0) * (k_more.w * 3.0 * (0.3 + vein) +
                                     0.25 * k_more2.y * vein * (0.5 + 0.5 * sin(k_gain.w * 9.0 + q.x)));
    spec = 0.0, sharp = 4.0;
  } else if (mat == 28) {  // D426: feathers: raven dark, their barbs, a gloss
    albedo = vec3(0.045, 0.04, 0.055) * (0.75 + 0.5 * KS(sin(q.y * 30.0 + q.x * 9.0) * 0.5 + 0.5, 30.0));
    spec = 0.4, sharp = 24.0, mirror = 0.05;
  } else if (mat == 30) {  // D426: the waves' foam: white water, churned
    albedo = vec3(0.92, 0.96, 1.0) * (0.95 + 0.35 * KN(q * vec3(1.0, 2.5, 1.0) + vec3(0.0, k_gain.w * 0.8, 0.0), 1.2));
    spec = 0.25, sharp = 12.0;
  } else if (mat == 29) {  // D426: a holly leaf: glossy, its veins
    albedo = vec3(0.03, 0.15, 0.06) * (0.8 + 0.3 * KN(q, 4.0));
    spec = 0.9, sharp = 50.0, mirror = 0.12;
  }
}

// D601 (TekRantGaming, 12 Dec 2026: "Can everything be textured now?"): the photo textures (christmas_textures.h)
// over the materials' own patterns. `own` how much of the photo's colour is taken as it is (bark, snow, wood), the
// rest its detail only, measured against its mean, over the material's colour (its tints, stripes and dots kept); the
// normal bent by its normal map; the shine by its roughness against its mean. `tiles` the repeats a metre (the tree is
// 150 m tall: its bark and needles big). Far off the mips give the mean: the material as it was.
void Photo(int mat, inout vec3 n, inout vec3 albedo, inout float spec, inout float sharp) {
  if (!XmasPhotoReady()) return;
  float layer = -1.0, tiles = 1.0, own = 0.0, bend = 0.6, con = 1.0;  // con: the detail's strength
  switch (mat) {
    case 1: layer = 4.0, tiles = 0.7, bend = 0.35; break;    // wrapping paper: paper
    case 2: layer = 5.0, tiles = 2.0, bend = 0.4; break;     // satin ribbon
    case 3: layer = 15.0, tiles = 0.8, bend = 0.15; break;   // a balloon: rubber
    case 4: layer = 12.0, tiles = 1.2, bend = 0.7; break;    // foil
    case 5: layer = 10.0, tiles = 1.0, bend = 0.3; break;    // gold or brass: brushed metal
    case 6: layer = 6.0, tiles = 1.6, bend = 0.6; break;     // Santa's felt
    case 7: layer = 7.0, tiles = 1.5, bend = 0.9; break;     // fur trim
    case 8: layer = 7.0, tiles = 1.2, bend = 0.7; break;     // the beard
    case 10: layer = 9.0, tiles = 0.6, own = 0.85, bend = 0.5; break;  // wood
    case 11: layer = 9.0, tiles = 0.6, bend = 0.45; break;   // painted boards: the wood's grain under the paint
    case 12: layer = 7.0, tiles = 1.0, bend = 0.6; break;    // a reindeer's coat
    case 13: layer = 9.0, tiles = 2.2, con = 0.55, bend = 0.35; break;  // antler: the wood's grain as bone's streaks (13 Dec 2026)
    case 14: layer = 11.0, tiles = 0.5, bend = 0.6; break;   // riveted iron
    case 15: layer = 16.0, tiles = 1.4, bend = 0.9; break;   // coal: a dark layered rock (13 Dec 2026)
    case 16: layer = 6.0, tiles = 1.2, bend = 0.7; break;    // burlap or banner cloth: felt
    case 17: layer = 8.0, tiles = 1.2, bend = 0.6; break;    // leather
    case 18: layer = 5.0, tiles = 1.0, bend = 0.3; break;    // parachute silk: satin
    case 19: layer = 9.0, tiles = 1.8, con = 0.5, bend = 0.4; break;    // horn: the wood's grain as its fibres (13 Dec 2026)
    case 20: layer = 0.0, tiles = 0.2, own = 0.6, bend = 1.4; break;    // bark (b25: at 0.12 and 1.0, faint)
    // (Run b22: at 0.2 a metre, a third its own colour, the moss's patches read as camouflage over the tree.)
    case 21: layer = 1.0, tiles = 0.6, con = 0.45, bend = 0.8; break;   // needles
    case 23: layer = 2.0, tiles = 0.35, con = 0.55, bend = 0.5; break;  // ice (b23: full strength read as marble)
    case 24: layer = 3.0, tiles = 0.5, bend = 0.6; break;    // snow (its grain only: b28, its own colour grey)
    case 25: layer = 13.0, tiles = 0.8, own = 0.5, bend = 0.7; break;   // gingerbread: biscuit
    default: return;  // (skin, glass, the moving water, cloud and foam, feathers, holly: their own)
  }
  vec4 c;
  float h;
  vec3 bent = n;
  if (!XmasPhoto(layer, v_q, v_w, tiles, bend, bent, c, h)) return;
  vec4 mean = textureLod(t_xmas_c, vec3(0.5, 0.5, layer), 12.0);
  vec3 detail = albedo * mix(vec3(1.0), clamp(c.rgb / max(mean.rgb, vec3(0.02)), 0.0, 3.0), con);
  albedo = mix(detail, c.rgb, own);
  n = bent;
  float rough = c.a - mean.a;  // (rougher than its mean: duller, a wider highlight)
  spec *= clamp(1.0 - 1.6 * rough, 0.3, 1.8);
  sharp *= clamp(1.0 - 1.2 * rough, 0.45, 1.6);
}

void main() {
  vec3 n = normalize(v_n);
  int kind = clamp(v_kind, 0, 23);
  vec3 albedo = kAlbedo[kind];
  float rage = k_glow.w;
  if (rage > 0.5 && (kind == 14 || (v_part == 7 && kind == 10))) albedo = vec3(1.0, 0.12, 0.05);
  if (v_part == 6) albedo = mix(albedo, kAlbedo[18], clamp(v_glow, 0.0, 1.0));
  float spec = 0.0, sharp = 1.0, mirror = 0.0;
  g_own = vec3(0.0);
  g_fw = max(length(fwidth(v_q)), 1e-5);
  if (v_mat > 0) Surface(v_mat, v_q, n, albedo, spec, sharp, mirror);
  if (v_mat > 0) Photo(v_mat, n, albedo, spec, sharp);
  vec3 v = normalize(k_eye.xyz - v_w);
  float fres = pow(clamp(1.0 - max(dot(n, v), 0.0), 0.0, 1.0), 4.0);  // (D901: never a negative base)
  // D426: the tree's own looks: the sea on it (darker, glossy, rivulets running down), its stage (rime from stage 2,
  // the storm's veins in stage 3), a stage's change (its hardened shell's glow).
  if (v_part != 0) {
    float wet = clamp(k_more.y, 0.0, 1.0);
    if (k_more.z > 1.5 && v_mat != 22 && v_mat != 23) {
      float rime = smoothstep(0.25, 0.7, n.y + (KN(v_q, 0.7) - 0.5) * 0.8) * 0.6;
      albedo = mix(albedo, vec3(0.72, 0.84, 0.95), rime);
      spec = max(spec, 0.5 * rime);
    }
    if (k_more.z > 2.5 && (v_mat == 20 || v_mat == 21)) {
      float vein = 1.0 - smoothstep(0.0, 0.05, abs(N3(v_q * 0.22) - 0.5));
      g_own += vec3(0.45, 0.55, 1.0) * (vein * (0.8 + 0.6 * sin(k_gain.w * 6.0 + v_q.y * 0.3)) * 1.2);
    }
    if (wet > 0.0) {
      albedo *= 1.0 - 0.4 * wet;
      spec = max(spec, 0.9 * wet), sharp = mix(sharp, 60.0, wet), mirror += 0.2 * wet;
      float ang = atan(v_q.z, v_q.x);
      float lane = smoothstep(0.75, 1.0, sin(ang * 60.0 + 3.0 * N3(v_q * 0.2))) * Keep(12.0);
      float run = smoothstep(0.55, 1.0, fract(v_q.y * 0.06 + k_gain.w * 0.8 + H3(vec3(floor(ang * 9.55), 1.0, 2.0))));
      mirror += lane * run * wet * 0.9;
    }
  }
  float sun = max(dot(n, k_sun.xyz), 0.0);
  vec3 flash = vec3(0.70, 0.80, 1.0) * (k_more.w * 2.2 * (0.55 + 0.45 * n.y));
  vec3 light = k_key.rgb * (sun * k_gain.x) + k_sky.rgb * ((0.6 + 0.4 * n.y) * k_gain.y) + flash;
  float glow = v_glow;
  vec3 shine = vec3(0.0);
  if (v_mat > 0 || v_part != 0) {
    if (v_mat > 0 && glow < 2.0) glow *= 0.4;  // (the flat things' own light, less now they are lit and textured)
    vec3 h = normalize(v + k_sun.xyz);
    shine = k_key.rgb * (spec * pow(max(dot(n, h), 0.0), sharp) * step(0.0, dot(n, k_sun.xyz)) * k_gain.x) +
            (k_sky.rgb * k_gain.y + flash) * ((mirror + 0.04 * spec) * (0.4 + 0.6 * fres));
  }
  if (glow >= 3.0) {  // a bulb, twinkling on its own beat (the fraction its phase)
    float beat = fract(glow) * 6.2831853;
    glow = 2.6 * (0.25 + 0.75 * smoothstep(-0.4, 0.9, sin(k_gain.w * (0.8 + 0.5 * fract(glow * 7.0)) + beat)));
  }
  if (v_mat == 26 || v_mat == 30 || v_mat == 23) {
    // The waves' sea and foam lit as the game's own sea reads, mostly by brightness, cool (run b8: lit by the dusk's
    // warm sun and sky as the tree is, a wave read as a tan dune); the ice too (b14: its shards tan).
    const vec3 cool = vec3(0.8, 0.97, 1.2);  // (cooler than the light: the game's fog warms it after this pass)
    light = mix(light, vec3(dot(light, vec3(0.3, 0.59, 0.11))) * cool, 0.75);
    shine = mix(shine, vec3(dot(shine, vec3(0.3, 0.59, 0.11))) * cool, 0.75);
  }
  vec3 col = albedo * light + albedo * (glow * k_gain.z) + shine + g_own * k_gain.z;
  if (v_part != 0) {
    col += vec3(1.0, 0.95, 0.85) * (k_glow.z * 0.6);  // a hit's flash
    // A stage's change: its shell hardened, glowing at its edges (ice blue into stage 2, the storm's violet into 3).
    vec3 sc = k_more.z > 2.5 ? vec3(0.65, 0.45, 1.0) : vec3(0.45, 0.85, 1.0);
    col += sc * (k_more2.x * (0.25 + 1.6 * fres) * (0.75 + 0.25 * sin(k_gain.w * 8.0 + v_w.y * 0.15)));
  }
  o_color = vec4(col, 1.0);
}
)GLSL";

// D426: the see-through effects (XmasBossDraw::DrawFx: after the sea and its fog, blended over the scene, the depth
// tested and not written). The material is the effect's type (FxType), the kind its colour, the glow its strength;
// light (glows, bolts) is added, the rest blended (premultiplied), hazed by distance as the fog would.
constexpr const char* kFxPS = R"GLSL(
layout(location = 0) in vec3 v_n;
layout(location = 1) flat in int v_kind;
layout(location = 2) in float v_glow;
layout(location = 3) flat in int v_part;
layout(location = 4) flat in int v_mat;
layout(location = 5) in vec3 v_q;
layout(location = 6) in vec3 v_w;
layout(location = 0) out vec4 o_color;
void main() {
  int type = v_mat;
  vec3 tint = kAlbedo[clamp(v_kind, 0, 23)];
  vec2 uv = v_q.xy;
  float seed = v_q.z;
  float a = clamp(v_glow, 0.0, 1.5);
  float t = k_gain.w;
  float flash = k_more.w;
  vec3 amb = k_sky.rgb * k_gain.y + k_key.rgb * (k_gain.x * 0.35 * clamp(k_sun.y + 0.25, 0.0, 1.0)) +
             vec3(0.7, 0.8, 1.0) * (flash * 2.0);
  // White water and spray scatter the light about: mostly its brightness, cooled a little (run b3: lit by the dusk's
  // colour as it is, the rise's spray read as orange dust and its foam as rust).
  float lum = dot(amb, vec3(0.3, 0.59, 0.11));
  // Brighter than the sea round it (run b9: at 1.15 its foam came out grey, 122 122 131 on a sea of 113 122 138,
  // and read as a sandbank, not white water).
  amb = mix(amb, vec3(lum) * vec3(0.93, 0.97, 1.05), 0.8) * 1.6;
  float d = length(v_w - k_eye.xyz);
  float haze = (1.0 - exp(-d * 0.0004)) * 0.6;
  vec3 hazec = k_sky.rgb * (k_gain.y * 0.9);
  if (type == 3 || type == 6) {  // light, added: a glow's ball, a bolt's line
    float g = type == 3 ? exp(-dot(uv, uv) * 3.5) * (1.0 - smoothstep(0.8, 1.0, length(uv))) : exp(-uv.x * uv.x * 7.0);
    o_color = vec4(tint * (g * a * 2.0 * k_gain.z * (1.0 - haze)), 0.0);
    return;
  }
  vec3 col;
  float alpha;
  if (type == 4) {  // foam on the sea (seed: across its band, 0 to 1)
    float n = N3(vec3(v_q.xy + vec2(t * 0.04, t * 0.03), 0.5)) * 0.6 + N3(vec3(v_q.xy * 3.3, t * 0.15)) * 0.4;
    float band = smoothstep(0.0, 0.3, seed) * (1.0 - smoothstep(0.65, 1.0, seed));
    alpha = smoothstep(0.42, 0.62, n * (0.6 + 0.4 * band) + 0.25 * band) * band * a;
    col = vec3(0.88, 0.92, 0.95) * amb;
  } else if (type == 5) {  // a sheet or stream of water falling (uv.y: 0 its top)
    float flow = N3(vec3(uv.x * 2.5 + seed * 11.0, uv.y * 7.0 - t * 4.0, seed));
    float shape = (1.0 - uv.x * uv.x) * smoothstep(0.0, 0.08, uv.y) * (1.0 - smoothstep(0.75, 1.0, uv.y));
    alpha = shape * a * (0.3 + 0.7 * flow);
    col = vec3(0.75, 0.84, 0.88) * amb * (0.8 + 0.4 * flow);
  } else {  // spray (1) or a wisp of the storm's cloud (2): a ragged puff
    float r2 = dot(uv, uv);
    float n1 = N3(vec3(uv * 1.8 + seed * 7.13, seed * 1.7 + t * 0.25));
    float n2 = N3(vec3(uv * 4.3 + seed * 3.1, t * 0.4));
    float shape = 1.0 - smoothstep(0.15, 1.0, r2 + (n1 - 0.5) * 0.75 + (n2 - 0.5) * 0.3);
    if (type == 2) {
      alpha = shape * a * (0.6 + 0.4 * n1);
      col = vec3(0.12, 0.13, 0.16) * (0.6 + 0.6 * n2) * amb + vec3(0.5, 0.62, 1.0) * (flash * 1.5 * n1);
    } else {
      alpha = shape * a * (0.5 + 0.5 * n1);
      col = mix(vec3(0.92, 0.95, 0.97), tint, 0.3) * amb * (0.85 + 0.3 * n2);
    }
  }
  alpha = clamp(alpha, 0.0, 1.0);
  if (alpha < 0.004) discard;  // (the clear edges of the puffs and bands: nothing to blend)
  col = mix(col, hazec, haze);
  o_color = vec4(col * alpha, alpha);
}
)GLSL";

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const char* body, const char* name,
                                  bool photos = false) {
  RefCntAutoPtr<IShader> shader;
  // (D601: the opaque pass's pixel shader with the photo textures, after the constants (0) and vertices (1).)
  const std::string photo = photos ? std::string("#define XMAS_PHOTO_BINDING 2\n") + kXmasPhotoGlsl : std::string();
  std::vector<uint32_t> spirv =
      CompileGlsl(type == SHADER_TYPE_VERTEX ? GlslStage::kVertex : GlslStage::kPixel,
                  std::string(kCommon) + (type == SHADER_TYPE_PIXEL ? kShared : "") + photo + body, name);
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}

}  // namespace

namespace {
// The effects' pass's state from the frame's opaque draw (one boss in the renderer: g_xmas_boss).
struct FxKept {
  Constants k{};
  std::array<TerrainFrame::Partition, 4> parts;
  uint32_t count = 0;
  uint64_t frame = ~0ull;
  uint8_t depth_func = 0;
  std::vector<float> verts;
} g_fx;
}  // namespace

bool XmasBossDraw::Start(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    device_ = device;
    vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer Christmas boss VS");
    ps_ = MakeShader(device, SHADER_TYPE_PIXEL, kPS, "NativeXRenderer Christmas boss PS", true);
    fx_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, kFxPS, "NativeXRenderer Christmas boss effects PS");
    BufferDesc desc;
    desc.Name = "NativeXRenderer Christmas boss constants";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = sizeof(Constants);
    device->CreateBuffer(desc, nullptr, &constants_);
    const std::vector<float> tree = BuildTree();
    BufferDesc mesh;
    mesh.Name = "NativeXRenderer Christmas boss tree";
    mesh.Usage = USAGE_IMMUTABLE;
    mesh.BindFlags = BIND_SHADER_RESOURCE;
    mesh.Mode = BUFFER_MODE_STRUCTURED;
    mesh.ElementByteStride = 16;
    mesh.Size = tree.size() * sizeof(float);
    BufferData data(tree.data(), mesh.Size);
    device->CreateBuffer(mesh, &data, &tree_);
    tree_count_ = tree_ ? uint32_t(tree.size() / 12) : 0;
    ready_ = vs_ && ps_ && constants_ && tree_count_;
    if (!ready_)
      REXLOG_ERROR("[native_x_renderer] Christmas boss: could not start (shaders, constants or the tree's mesh)");
    else
      REXLOG_INFO("[native_x_renderer] Christmas boss: the tree's mesh, {} vertices{}", tree_count_,
                  fx_ps_ ? "" : " (no effects' shader: its see-through effects not drawn)");
  }
  return ready_;
}

XmasBossDraw::Pass* XmasBossDraw::GetPass(TEXTURE_FORMAT color, TEXTURE_FORMAT depth, uint8_t depth_func, uint32_t samples,
                                          bool fx) {
  const auto key = std::make_tuple(int(color), int(depth), int(depth_func) | (fx ? 256 : 0), int(samples));
  auto it = passes_.find(key);
  if (it != passes_.end()) return it->second.srb ? &it->second : nullptr;
  Pass& pass = passes_[key];
  if (fx && !fx_ps_) return nullptr;
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = fx ? "NativeXRenderer Christmas boss effects" : "NativeXRenderer Christmas boss";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = color;
  info.GraphicsPipeline.DSVFormat = depth;
  info.GraphicsPipeline.SmplDesc.Count = Uint8(std::max(samples, 1u));
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.ScissorEnable = True;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = fx ? False : True;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(depth_func);
  RenderTargetBlendDesc& blend = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
  blend.RenderTargetWriteMask = COLOR_MASK_RGB;  // (the target's alpha kept)
  if (fx) {  // premultiplied: light added (alpha 0), the rest over what is there
    blend.BlendEnable = True;
    blend.SrcBlend = BLEND_FACTOR_ONE, blend.DestBlend = BLEND_FACTOR_INV_SRC_ALPHA, blend.BlendOp = BLEND_OPERATION_ADD;
    blend.SrcBlendAlpha = BLEND_FACTOR_ZERO, blend.DestBlendAlpha = BLEND_FACTOR_ONE, blend.BlendOpAlpha = BLEND_OPERATION_ADD;
  }
  info.pVS = vs_;
  info.pPS = fx ? fx_ps_ : ps_;
  // (D601: the opaque pass's photo textures, set at each draw: the neutral ones until the photos are read.)
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "BossVerts", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_xmas_c", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_xmas_n", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc photo;
  photo.MinFilter = photo.MagFilter = photo.MipFilter = FILTER_TYPE_ANISOTROPIC;
  photo.MaxAnisotropy = 8;
  photo.AddressU = photo.AddressV = photo.AddressW = TEXTURE_ADDRESS_WRAP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "t_xmas_c", photo}, {SHADER_TYPE_PIXEL, "t_xmas_n", photo}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = fx ? 1u : uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = fx ? nullptr : samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = fx ? 0u : uint32_t(std::size(samplers));
  device_->CreateGraphicsPipelineState(info, &pass.pso);
  if (!pass.pso) {
    REXLOG_ERROR("[native_x_renderer] Christmas boss: no {}pipeline for formats {} {}", fx ? "effects' " : "", int(color),
                 int(depth));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "BossConstants")) v->Set(constants_);
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
  return pass.srb ? &pass : nullptr;
}

// A structured buffer of vertices grown when it must be (half again), written each frame.
static bool Upload(IRenderDevice* device, IDeviceContext* context, RefCntAutoPtr<IBuffer>& buffer, uint32_t& capacity,
                   const std::vector<float>& verts, const char* name) {
  const uint32_t count = uint32_t(verts.size() / 12);
  if (count > capacity) {
    buffer.Release();
    capacity = std::max<uint32_t>(count + count / 2, 8192);
    BufferDesc desc;
    desc.Name = name;
    desc.Usage = USAGE_DEFAULT;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    desc.Mode = BUFFER_MODE_STRUCTURED;
    desc.ElementByteStride = 16;
    desc.Size = uint64_t(capacity) * 48u;
    device->CreateBuffer(desc, nullptr, &buffer);
    if (!buffer) capacity = 0;
  }
  if (!buffer || count == 0) return false;
  context->UpdateBuffer(buffer, 0, uint64_t(count) * 48u, verts.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  return true;
}

bool XmasBossDraw::Draw(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& t, double hour,
                        float weather, float noon_azimuth, ITextureView* color_rtv, ITextureView* depth_dsv,
                        uint64_t frame) {
  BossScene s;
  {
    std::lock_guard lock(g_mutex);
    if (!g_scene.on || Clock::now() - g_scene_at > std::chrono::seconds(1)) return false;
    s = g_scene;
  }
  if (!device || !context || !color_rtv || !depth_dsv || !t.valid || !t.partition_count) return false;
  if (!Start(device)) return false;
  ITexture* color = color_rtv->GetTexture();
  Pass* pass = GetPass(color_rtv->GetDesc().Format, depth_dsv->GetDesc().Format, t.depth_func,
                       color ? color->GetDesc().SampleCount : 1u, false);
  if (!pass) return false;

  // The world's things into their buffer, and the see-through effects into theirs (drawn after the sea: DrawFx). The
  // camera's place from the first partition (all share it) to turn the effects' puffs to it.
  const double now = Now();
  static std::vector<float> world;
  float eye[3] = {};
  if (!EyeOf(t.partitions[0].wvp, eye)) eye[0] = eye[1] = eye[2] = 0.0f;
  // (NXR_XMAS_MESH_OLD=1: the meshes of before, to time them: D631's A/B.)
  static const bool mesh_old = [] {
    const char* v = std::getenv("NXR_XMAS_MESH_OLD");
    return v && *v == '1';
  }();
  g_mesh_reference = mesh_old;
  const auto build_start = std::chrono::steady_clock::now();
  BuildWorld(s, now, {eye[0], eye[1], eye[2]}, world, g_fx.verts);
  {
    // D631: the world's build timed (the render thread's), and with NXR_XMAS_MESH_CHECK=1 built again by the meshes
    // of before and compared byte for byte, every 60th frame.
    static double build_ms = 0, build_max = 0;
    static uint32_t builds = 0, checks = 0, differing = 0;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - build_start).count();
    build_ms += ms, build_max = std::max(build_max, ms), ++builds;
    static const bool check = [] {
      const char* v = std::getenv("NXR_XMAS_MESH_CHECK");
      return v && *v == '1';
    }();
    if (check && builds % 60 == 0) {
      static std::vector<float> ref_world, ref_fx;
      g_mesh_reference = true;
      BuildWorld(s, now, {eye[0], eye[1], eye[2]}, ref_world, ref_fx);
      g_mesh_reference = mesh_old;
      ++checks;
      if (ref_world.size() != world.size() ||
          std::memcmp(ref_world.data(), world.data(), world.size() * sizeof(float)) != 0)
        ++differing;
    }
    if (builds == 600) {
      REXLOG_INFO("[native_x_renderer] Christmas boss: its things built in {:.3f} ms a frame on the render thread "
                  "({:.3f} at most, {} vertices, D631){}",
                  build_ms / builds, build_max, world.size() / 12,
                  check ? fmt::format("; checked against the meshes of before {} times, {} differing", checks, differing)
                        : std::string());
      build_ms = build_max = 0, builds = checks = differing = 0;
    }
  }
  const uint32_t world_count = uint32_t(world.size() / 12);
  const bool things = Upload(device, context, world_, world_capacity_, world, "NativeXRenderer Christmas boss's things");

  Constants& k = g_fx.k;
  k = Constants{};
  const SkyLight at = SkyLightUnderClouds(hour, weather);
  const float rad = 3.14159265f / 180.0f;
  const float el = at.sun_elevation * rad, az = (noon_azimuth - at.sun_turn) * rad;
  float to_sun[3] = {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
  if (at.sun_elevation < -3.0f)
    for (float& v : to_sun) v = -v;
  for (int i = 0; i < 3; ++i) {
    k.to_sun[i] = to_sun[i];
    k.key[i] = std::isfinite(at.key[i]) ? std::clamp(at.key[i], 0.0f, 4.0f) : 1.0f;
    k.sky[i] = std::isfinite(at.sky[i]) ? std::clamp(at.sky[i], 0.0f, 4.0f) : 1.0f;
  }
  k.gain[0] = 1.8f, k.gain[1] = 0.9f, k.gain[2] = 2.0f;  // (as the decorations: christmas.cpp)
  k.gain[3] = float(std::fmod(now, 3600.0));
  k.boss[0] = s.at[0], k.boss[1] = s.at[1], k.boss[2] = s.at[2], k.boss[3] = s.yaw;
  k.pose[0] = s.lean[0], k.pose[1] = s.lean[1], k.pose[2] = std::clamp(s.squash, 0.2f, 1.5f);
  k.pose[3] = std::clamp(s.mouth, 0.0f, 1.0f);
  k.glow[0] = std::clamp(s.eyes, 0.0f, 2.0f), k.glow[1] = std::clamp(s.roots, 0.0f, 1.0f);
  k.glow[2] = std::clamp(s.hurt, 0.0f, 1.0f), k.glow[3] = s.rage ? 1.0f : 0.0f;
  k.arms[0] = s.arms[0], k.arms[1] = s.arms[1];
  // D426: its size, wetness, stage and a lightning flash; a stage's change and the storm.
  k.more[0] = std::clamp(s.scale, 0.2f, 4.0f), k.more[1] = std::clamp(s.wet, 0.0f, 1.0f);
  k.more[2] = float(s.stage), k.more[3] = std::clamp(s.flash, 0.0f, 1.0f);
  k.more2[0] = std::clamp(s.shift, 0.0f, 1.0f), k.more2[1] = std::clamp(s.storm, 0.0f, 1.0f);
  // (Kept for the effects' pass later this frame: the partitions and their depth test.)
  g_fx.frame = frame, g_fx.depth_func = t.depth_func;
  g_fx.count = std::min<uint32_t>(t.partition_count, uint32_t(t.partitions.size()));
  for (uint32_t p = 0; p < g_fx.count; ++p) g_fx.parts[p] = t.partitions[p];

  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  IShaderResourceVariable* verts = pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "BossVerts");
  if (!verts) return false;
  const XmasPhotoViews photos = XmasPhotos(device);
  IShaderResourceVariable* photo_c = pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_xmas_c");
  IShaderResourceVariable* photo_n = pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_xmas_n");
  if (!photo_c || !photo_n || !photos.colour || !photos.normal) return false;
  photo_c->Set(photos.colour), photo_n->Set(photos.normal);
  for (uint32_t p = 0; p < t.partition_count && p < t.partitions.size(); ++p) {
    const TerrainFrame::Partition& part = t.partitions[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    if (!EyeOf(part.wvp, k.eye)) k.eye[0] = k.eye[1] = k.eye[2] = 0.0f;
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    void* mapped = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    if (s.tree) {  // (Santa's Air Raid draws no tree)
      verts->Set(tree_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
      context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->Draw(DrawAttribs(tree_count_, DRAW_FLAG_VERIFY_ALL));
    }
    if (things) {
      verts->Set(world_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
      context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->Draw(DrawAttribs(world_count, DRAW_FLAG_VERIFY_ALL));
    }
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  static int said = 0;
  if (said < 3 && ++said) {
    REXLOG_INFO("[native_x_renderer] Christmas boss: drawn in {} partitions ({} of the tree's vertices, {} of its things', "
                "{} of its effects')", t.partition_count, tree_count_, world_count, g_fx.verts.size() / 12);
  }
  return true;
}

bool XmasBossDraw::DrawFx(IRenderDevice* device, IDeviceContext* context, uint64_t frame, ITextureView* color_rtv,
                          ITextureView* depth_dsv) {
  if (!ready_ || frame != g_fx.frame || g_fx.verts.empty() || !g_fx.count || !device || !context || !color_rtv ||
      !depth_dsv)
    return false;
  // Tests (NXR_XMAS_FX_AB=2): the whole pass left out in every other 90 frames (the frame's own time compared).
  static const int ab_mode = [] {
    const char* v = std::getenv("NXR_XMAS_FX_AB");
    return v ? std::atoi(v) : 0;
  }();
  if (ab_mode == 2 && (frame / 90) % 2 == 1) return false;
  ITexture* color = color_rtv->GetTexture();
  Pass* pass = GetPass(color_rtv->GetDesc().Format, depth_dsv->GetDesc().Format, g_fx.depth_func,
                       color ? color->GetDesc().SampleCount : 1u, true);
  if (!pass) return false;
  if (!Upload(device, context, fx_buffer_, fx_capacity_, g_fx.verts, "NativeXRenderer Christmas boss's effects")) return false;
  const uint32_t count = uint32_t(g_fx.verts.size() / 12);
  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  IShaderResourceVariable* verts = pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "BossVerts");
  if (!verts) return false;
  // Tests (NXR_XMAS_FX_AB=1, with NXR_GPU_SECTIONS_TEST=90): the draws left out in every other 90 frames, all else
  // (the upload, the targets, the state) kept: the section's time with and without the effects' own work, side by
  // side in the same views (run b11: the section rose to 0.85 ms through stage 3 whatever was cut from it).
  static const bool ab = [] {
    const char* v = std::getenv("NXR_XMAS_FX_AB");
    return v && *v == '1';
  }();
  const bool leave_out = ab && (frame / 90) % 2 == 1;  // (=2: above, the whole pass)
  Constants k = g_fx.k;
  for (uint32_t p = 0; p < g_fx.count; ++p) {
    const TerrainFrame::Partition& part = g_fx.parts[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    if (!EyeOf(part.wvp, k.eye)) k.eye[0] = k.eye[1] = k.eye[2] = 0.0f;
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    void* mapped = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    verts->Set(fx_buffer_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
    context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    if (!leave_out) context->Draw(DrawAttribs(count, DRAW_FLAG_VERIFY_ALL));
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  static int said = 0;
  if (said < 2 && ++said)
    REXLOG_INFO("[native_x_renderer] Christmas boss: its effects drawn over the sea ({} vertices, {} partitions)", count,
                g_fx.count);
  return true;
}

namespace {
std::atomic<int64_t> g_boss_round_at{0};  // D610: when SetBossRound last said on (steady clock ticks; 0 never)
}  // namespace

void SetBossRound(bool on) {
  g_boss_round_at.store(on ? int64_t(Clock::now().time_since_epoch().count()) : 0, std::memory_order_relaxed);
}

bool BossRoundNow() {
  const int64_t at = g_boss_round_at.load(std::memory_order_relaxed);
  return at != 0 && Clock::now() - Clock::time_point(Clock::duration(at)) < std::chrono::seconds(1);
}

namespace {
std::atomic<int64_t> g_present_round_at{0};  // D613: as g_boss_round_at, for Present Run
}  // namespace

void SetPresentRound(bool on) {
  g_present_round_at.store(on ? int64_t(Clock::now().time_since_epoch().count()) : 0, std::memory_order_relaxed);
}

bool PresentRoundNow() {
  const int64_t at = g_present_round_at.load(std::memory_order_relaxed);
  return at != 0 && Clock::now() - Clock::time_point(Clock::duration(at)) < std::chrono::seconds(1);
}

float BossStormNow() {
  std::lock_guard lock(g_mutex);
  if (!g_scene.on || !g_scene.tree || Clock::now() - g_scene_at > std::chrono::seconds(1)) return 0.0f;
  return std::isfinite(g_scene.storm) ? std::clamp(g_scene.storm, 0.0f, 1.0f) : 0.0f;
}

}  // namespace native_x_renderer
