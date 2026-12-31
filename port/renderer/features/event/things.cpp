// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer xmas_boss.cpp of 1943 Reborn 0.4.8.14 (MIT, LICENSE-NativeXRenderer beside this file): the shapes
// of the Christmas boss mode, Santa's Air Raid and Present Run (docs/CHRISTMAS-BOSS.md there). Ours is how they are worked
// out: a shared corner once, and what stands still once for as long as it stands.

#include "things.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "hats.h"

namespace bf::render::event {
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

// The circle of a tube, a cone or a sphere: slices + 1 directions, the last at the whole turn (its cosine and sine are not
// the first's to the last bit).
struct Turn {
  float c, s;
};
const std::vector<Turn>& Circle(int slices) {
  static std::vector<std::vector<Turn>> circles;
  if (circles.size() <= size_t(slices)) circles.resize(size_t(slices) + 1);
  std::vector<Turn>& circle = circles[size_t(slices)];
  if (circle.empty())
    for (int j = 0; j <= slices; ++j) {
      const float p = 6.2831853f * float(j) / float(slices);
      circle.push_back({std::cos(p), std::sin(p)});
    }
  return circle;
}

// A sphere's grid of unit normals (a dome's: its top half), (stacks + 1) x (slices + 1), made once a size.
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

// The shapes. A corner that several triangles share is worked out once and copied: the place in the thing's own frame is
// most of a vertex's work. The numbers are the original's to the last bit (test/test_things.cpp).
struct Mesh {
  ThingVertices& out;
  int part = kWorld;
  // The material the next vertices take, and the thing's own frame they are placed in for it (its middle, its axes
  // and a scale: the pattern's units).
  int mat = kPlain;
  V3 o{}, ox{1, 0, 0}, oy{0, 1, 0}, oz{0, 0, 1};
  float os = 1.0f;
  explicit Mesh(ThingVertices& to) : out(to) {}
  void Frame(V3 at, V3 x, V3 y, V3 z, float scale) { o = at, ox = x, oy = y, oz = z, os = scale; }
  void Unframe() { mat = kPlain, Frame({}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0f); }
  // (The kind's float carries the material too: kind + 32 x material; the second vec4's y, z, w the place in the
  // thing's frame.)
  ThingVertex At(V3 p, V3 n, int kind, float glow) const {
    const V3 q = p - o;
    return {{p.x, p.y, p.z, float(kind + 32 * mat), float(part), Dot(q, ox) * os, Dot(q, oy) * os, Dot(q, oz) * os, n.x,
             n.y, n.z, glow}};
  }
  // A vertex with its pattern place given (an effect's corner and seed; a cloud's own place as it turns).
  ThingVertex Given(V3 p, V3 q, V3 n, int kind, float glow) const {
    return {{p.x, p.y, p.z, float(kind + 32 * mat), float(part), q.x, q.y, q.z, n.x, n.y, n.z, glow}};
  }
  static ThingVertex Turned(ThingVertex a, V3 n) {
    a.v[8] = n.x, a.v[9] = n.y, a.v[10] = n.z;
    return a;
  }
  static void Two(ThingVertex* to, const ThingVertex& a, const ThingVertex& b, const ThingVertex& c, const ThingVertex& d) {
    to[0] = a, to[1] = b, to[2] = c, to[3] = a, to[4] = c, to[5] = d;
  }
  void Raw(V3 p, V3 q, V3 n, int kind, float glow) { *out.add(1) = Given(p, q, n, kind, glow); }
  void Tri(V3 a, V3 b, V3 c, int kind, float glow) {
    const V3 n = Norm(Cross(b - a, c - a));
    ThingVertex* const to = out.add(3);
    to[0] = At(a, n, kind, glow), to[1] = At(b, n, kind, glow), to[2] = At(c, n, kind, glow);
  }
  void Quad(V3 a, V3 b, V3 c, V3 d, int kind, float glow) {
    const V3 n = Norm(Cross(b - a, c - a)), n2 = Norm(Cross(c - a, d - a));
    ThingVertex* const to = out.add(6);
    to[0] = At(a, n, kind, glow), to[1] = At(b, n, kind, glow), to[2] = At(c, n, kind, glow);
    to[3] = Turned(to[0], n2), to[4] = Turned(to[2], n2), to[5] = At(d, n2, kind, glow);
  }
  // The triangles of a grid of (stacks + 1) x (slices + 1) points, those of every other slice from `odd`.
  void Grid(const ThingVertex* even, const ThingVertex* odd, int stacks, int slices) {
    ThingVertex* to = out.add(size_t(stacks) * size_t(slices) * 6);
    const int row = slices + 1;
    for (int i = 0; i < stacks; ++i)
      for (int j = 0; j < slices; ++j, to += 6) {
        const ThingVertex* const p = ((j & 1) ? odd : even) + i * row + j;
        Two(to, p[0], p[row], p[row + 1], p[1]);
      }
  }
  // (Room for the points of the shape at work: the drawing thread's alone.)
  static ThingVertex* Points(size_t count) {
    static std::vector<ThingVertex> points;
    if (points.size() < count) points.resize(count);
    return points.data();
  }
  void Sphere(V3 c, float r, int slices, int stacks, int kind, float glow = 0, float sy = 1) {
    const std::vector<V3>& g = UnitGrid(stacks, slices, false);
    ThingVertex* const p = Points(g.size());
    for (size_t k = 0; k < g.size(); ++k) p[k] = At(c + V3{g[k].x * r, g[k].y * r * sy, g[k].z * r}, g[k], kind, glow);
    Grid(p, p, stacks, slices);
  }
  // A dome (a sphere's top half) over c, its gores alternately kind and kind2.
  void Dome(V3 c, float r, int slices, int stacks, int kind, int kind2, float glow = 0, float sy = 1) {
    const std::vector<V3>& g = UnitGrid(stacks, slices, true);
    ThingVertex* const p = Points(g.size() * 2);
    ThingVertex* const p2 = p + g.size();
    for (size_t k = 0; k < g.size(); ++k) {
      p[k] = p2[k] = At(c + V3{g[k].x * r, g[k].y * r * sy, g[k].z * r}, g[k], kind, glow);
      p2[k].v[3] = float(kind2 + 32 * mat);
    }
    Grid(p, p2, stacks, slices);
  }
  // An ellipsoid about c, its axes x, y, z (unit) and radii r.
  void Ellipsoid(V3 c, V3 x, V3 y, V3 z, V3 r, int slices, int stacks, int kind, float glow = 0) {
    const std::vector<V3>& g = UnitGrid(stacks, slices, false);
    ThingVertex* const p = Points(g.size());
    for (size_t k = 0; k < g.size(); ++k) {
      const float sx = g[k].x, sy = g[k].y, sz = g[k].z;
      p[k] = At(c + x * (sx * r.x) + y * (sy * r.y) + z * (sz * r.z),
                Norm(x * (sx / r.x) + y * (sy / r.y) + z * (sz / r.z)), kind, glow);
    }
    Grid(p, p, stacks, slices);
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
    ThingVertex* to = out.add(size_t(slices) * 6);
    const ThingVertex top = At(tip, {}, kind, glow), foot = At(base, {}, kind, glow);
    V3 b0 = rim(0);
    ThingVertex at0 = At(b0, {}, kind, glow);
    for (int j = 0; j < slices; ++j, to += 6) {
      const V3 b1 = rim(j + 1);
      const ThingVertex at1 = At(b1, {}, kind, glow);
      const V3 n = Norm(Cross(b1 - b0, tip - b0)), n2 = Norm(Cross(b1 - base, b0 - base));
      to[0] = Turned(at0, n), to[1] = Turned(at1, n), to[2] = Turned(top, n);
      to[3] = Turned(foot, n2), to[4] = Turned(at1, n2), to[5] = Turned(at0, n2);
      b0 = b1, at0 = at1;
    }
  }
  // An open tube from `from` to `to`, its radius r0 to r1.
  void Tube(V3 from, V3 end, float r0, float r1, int slices, int kind, float glow = 0) {
    const V3 a = Norm(end - from), side = Norm(Cross(std::abs(a.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}, a)), up = Cross(a, side);
    const std::vector<Turn>& circle = Circle(slices);
    ThingVertex* to = out.add(size_t(slices) * 6);
    ThingVertex b0, t0;
    for (int j = 0; j <= slices; ++j) {
      const V3 d = side * circle[size_t(j)].c + up * circle[size_t(j)].s;
      const ThingVertex b1 = At(from + d * r0, d, kind, glow), t1 = At(end + d * r1, d, kind, glow);
      if (j) Two(to, b0, b1, t1, t0), to += 6;
      b0 = b1, t0 = t1;
    }
  }
  // A bulb (an octahedron).
  void Gem(V3 c, float r, int kind, float glow) {
    const V3 p[6] = {{r, 0, 0}, {-r, 0, 0}, {0, r, 0}, {0, -r, 0}, {0, 0, r}, {0, 0, -r}};
    ThingVertex at[6];
    for (int k = 0; k < 6; ++k) at[k] = At(c + p[k], {}, kind, glow);
    ThingVertex* to = out.add(24);
    for (int x : {0, 1})
      for (int y : {2, 3})
        for (int z : {4, 5}) {
          const V3 n = Norm(p[x] + p[y] + p[z]);
          to[0] = Turned(at[x], n), to[1] = Turned(at[y], n), to[2] = Turned(at[z], n), to += 3;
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
// star's top and drawn kBossScale times that (api::BossScene::scale: 1.65 since the three stage fight, D426); its hit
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

}  // namespace

ThingVertices BuildTree() {
  ThingVertices out;
  Mesh m(out);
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
  return out;
}

namespace {

// The world's things this frame: presents, bauble bombs, bursts, the waves' walls and the warning strips.
// Santa's Air Raid's things (docs/CHRISTMAS-CORAL.md): their sizes match the game's hit spheres
// (bf/src/xmas_coral_shared.h): a gift's 4.5 m, a cracker's 6 m, the sleigh's 7 m and its reindeer's 4.5 m (at 9 to
// 27 m ahead of it), a depot's 9 m.
void BuildRaidThing(Mesh& m, const api::BossScene::Thing& th, double t) {
  const V3 c = Of(th.pos);
  const float sz = std::max(th.size, 0.1f);
  const float amount = std::isfinite(th.amount) ? std::clamp(th.amount, 0.0f, 1.0f) : 1.0f;
  V3 f = Norm(Of(th.fwd));
  if (std::abs(f.y) > 0.97f) f = Norm(V3{f.x + 0.05f, 0, f.z + 0.05f});
  const V3 side = Norm(Cross(V3{0, 1, 0}, f)), up = Cross(f, side);
  const int paper[5] = {kRed, kPaperGreen, kPaperBlue, kSilver, kGold};
  const int ribbon[5] = {kGold, kRed, kSilver, kRed, kRed};
  switch (th.kind) {
    case api::BossScene::kGift: {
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
    case api::BossScene::kCracker: {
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
    case api::BossScene::kSleigh: {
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
    case api::BossScene::kDepot: {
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
    case api::BossScene::kBeam: {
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
    case api::BossScene::kConfetti: {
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
    case api::BossScene::kCrown: {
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
    case api::BossScene::kChute: {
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
    case api::BossScene::kCoal: {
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
  explicit Pose(const api::BossScene& s) {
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

// The see-through effects (drawn after the sea and its fog: boss.h): puffs facing the camera, streaks
// along a line, flat bands on the sea. The vertex's material is the effect's type (kFxPS), its kind its colour, its
// glow its strength; its pattern place the corner (-1 to 1) and a seed.
enum FxType { kFxSpray = 1, kFxWisp = 2, kFxGlow = 3, kFxFoam = 4, kFxStreak = 5, kFxLine = 6 };
struct Fx {
  Mesh m;
  V3 eye{};
  Fx(ThingVertices& to, V3 at) : m(to), eye(at) {}
  ThingVertex Corner(V3 p, float u, float v, float seed, V3 n, int colour, float alpha) const {
    return m.Given(p, {u, v, seed}, n, colour, alpha);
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
    Mesh::Two(m.out.add(6), Corner(c - a - b, -1, -1, seed, n, colour, alpha), Corner(c + a - b, 1, -1, seed, n, colour, alpha),
              Corner(c + a + b, 1, 1, seed, n, colour, alpha), Corner(c - a + b, -1, 1, seed, n, colour, alpha));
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
    Mesh::Two(m.out.add(6), Corner(a - s, -1, 0, seed, n, colour, alpha), Corner(a + s, 1, 0, seed, n, colour, alpha),
              Corner(b + s, 1, 1, seed, n, colour, alpha), Corner(b - s, -1, 1, seed, n, colour, alpha));
  }
  // A band lying flat (foam): its pattern from the world's x, z; v 0 to 1 across the band.
  void Band(V3 a0, V3 a1, V3 b0, V3 b1, int colour, float alpha) {
    if (alpha <= 0.004f) return;
    m.mat = kFxFoam;
    const V3 n{0, 1, 0};
    auto c = [&](V3 p, float v) { return m.Given(p, {p.x * 0.08f, p.z * 0.08f, v}, n, colour, alpha); };
    Mesh::Two(m.out.add(6), c(a0, 0), c(a1, 0), c(b1, 1), c(b0, 1));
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

// A tree's lights: their colour by its holder, and the glow of light i, twinkling.
constexpr int kTreeLights = 40, kGemVertices = 24;
int TreeLight(int owner) { return owner == 1 ? kGreen : owner == 2 ? kRed : kStar; }
float TreeGlow(int owner, int i, double t) {
  const float bright = owner ? 2.8f : 1.4f;
  const float tw = 0.6f + 0.4f * float(std::sin(t * 3.0 + i * 2.1));
  return bright * tw;
}
// The glow of its star, and of all of it in its holder's colour.
void TreeEffects(Fx& fx, const api::BossScene::Thing& th) {
  const V3 c = Of(th.pos), up{0, 1, 0};
  const float H = std::clamp(th.size, 2.0f, 30.0f);
  const int owner = th.colour & 3;
  const V3 top = c + up * (H * 0.96f);
  fx.Puff(top, 0.22f * H, kFxGlow, kGold, 0.45f, th.turn);
  if (owner) fx.Puff(c + up * (H * 0.5f), H * 0.45f, kFxGlow, TreeLight(owner), 0.12f, th.turn + 1.0f);
}

// `lights` becomes the place of a tree's first light among the vertices.
void BuildPresentThing(Mesh& m, Fx& fx, const api::BossScene::Thing& th, double t, size_t& lights) {
  const V3 c = Of(th.pos);
  const float amount = std::isfinite(th.amount) ? std::clamp(th.amount, 0.0f, 1.0f) : 0.0f;
  switch (th.kind) {
    case api::BossScene::kFirTree: {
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
      // Its lights in a spiral, in its holder's colour (nobody's: warm white and dim), twinkling. Small: run p3's
      // 0.022 H lights read as big white diamonds in daylight.
      const int light = TreeLight(owner);
      lights = m.out.size();
      for (int i = 0; i < kTreeLights; ++i) {
        const float f = float(i) / 40.0f;
        const float y = H * (0.18f + 0.72f * f), a = f * 6.2831853f * 3.2f + th.turn;
        const float r = H * 0.33f * (1.0f - f * 0.88f) + 0.05f;
        m.Gem(c + V3{std::cos(a) * r, y, std::sin(a) * r}, 0.011f * H, light, TreeGlow(owner, i, t));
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
      TreeEffects(fx, th);
      if (amount > 0.0f) {  // a delivery's flash: a burst of gold round it
        fx.Puff(c + up * (H * 0.45f), H * (0.5f + 0.6f * (1.0f - amount)), kFxGlow, kGold, 0.9f * amount, th.turn + 2.0f);
        for (int i = 0; i < 10; ++i) {
          const float a = 0.628f * float(i) + th.turn, rise = (1.0f - amount) * H * 0.6f;
          m.Gem(c + V3{std::cos(a) * H * 0.4f, H * 0.3f + rise, std::sin(a) * H * 0.4f}, 0.05f * H * amount, kStar, 3.2f);
        }
      }
      break;
    }
    case api::BossScene::kPile: {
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
    case api::BossScene::kParcel: {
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
    case api::BossScene::kCarried: {
      V3 f = Of(th.fwd);
      f.y = 0;
      f = Dot(f, f) < 1e-6f ? V3{0, 0, 1} : Norm(f);
      // On the soldier drawn nearest (his head's top and the way his face looks), else where the state has him.
      float top[3], front[2];
      V3 back;
      ChristmasWantHeads();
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

// One of a frame's things.
void BuildThing(Mesh& m, Fx& fx, const api::BossScene& s, const api::BossScene::Thing& th, double t, size_t& lights) {
  const float tf = float(std::fmod(t, 3600.0));
  const int paper[4] = {kRed, kPaperGreen, kPaperBlue, kGold};
  const int ribbon[4] = {kGold, kRed, kSilver, kRed};
  m.Unframe();
  const V3 c = Of(th.pos);
  if (th.kind == api::BossScene::kPresent) {
    const float h = th.size * 0.5f, a = th.turn;
    const V3 z{-std::sin(a), 0, std::cos(a)}, y = Norm(V3{0.25f * std::sin(a * 0.7f), 1, 0.25f * std::cos(a * 0.6f)});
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
  } else if (th.kind == api::BossScene::kBauble) {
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
  } else if (th.kind >= api::BossScene::kGift && th.kind <= api::BossScene::kCoal) {
    m.Frame(c, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 1.0f);  // (a thing that sets none: metres about its middle)
    BuildRaidThing(m, th, t);
    m.Unframe();
  } else if (th.kind >= api::BossScene::kFirTree && th.kind <= api::BossScene::kCarried) {
    BuildPresentThing(m, fx, th, t, lights);
    m.Unframe();
  } else if (th.kind == api::BossScene::kShardIce) {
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
  } else if (th.kind == api::BossScene::kPlume) {
    SprayColumn(m, fx, c, th.size, Clamp01(th.turn), uint32_t(th.colour) * 977u + uint32_t(c.x * 3.0f), th.size * 0.35f);
  } else if (th.kind == api::BossScene::kRing) {
    const float age = Clamp01(th.turn);
    SeaRing(m, fx, c, th.size * (0.15f + 0.85f * std::sqrt(age)), 2.5f + 8.0f * age, th.amount * 3.0f * (1.0f - age),
            0.9f * (1.0f - age), uint32_t(th.colour) * 131u);
  } else if (th.kind == api::BossScene::kGlow) {
    const float age = Clamp01(th.turn);
    const int cols[4] = {kIce, kGold, kRed, kOrange};
    fx.Puff(c, th.size * (0.6f + 0.6f * age), kFxGlow, cols[th.colour % 4], 1.3f * (1.0f - age) * (1.0f - age), th.turn);
  } else if (th.kind == api::BossScene::kBat) {
    BuildBat(m, fx, c, Of(th.fwd), th.turn, th.colour);
  } else if (th.kind == api::BossScene::kGinger) {
    BuildGinger(m, fx, c, Of(th.fwd), th.turn, th.amount, (th.colour & 4) != 0, th.colour & 3);
  } else if (th.kind == api::BossScene::kAngel) {
    BuildAngel(m, fx, c, Of(th.fwd), th.turn, th.colour, s.stage >= 3);
  } else if (th.kind == api::BossScene::kBoltMark) {
    // The strike's mark: a pillar of cold light growing over it, brighter as the strike comes.
    const float u = Clamp01(th.turn), flick = 0.75f + 0.25f * std::sin(tf * 40.0f + th.pos[0]);
    fx.Streak(c, c + V3{0, 10.0f + 70.0f * u, 0}, 3.0f + 4.0f * u, kFxLine, kIce, (0.25f + 0.9f * u * u) * flick, th.pos[2]);
    fx.Puff(c + V3{0, 1.0f, 0}, 4.0f + 8.0f * u, kFxGlow, kIce, 0.4f + 0.8f * u, th.pos[0]);
  } else {
    // A burst: shards flung out (age `turn`, 0 to 1), bright then fading as they fall.
    const float age = std::clamp(th.turn, 0.0f, 1.0f);
    const int shards = th.kind == api::BossScene::kSparks ? 18 : th.kind == api::BossScene::kBlast ? 26 : 22;
    for (int i = 0; i < shards; ++i) {
      const uint32_t h = (uint32_t(i) * 2654435761u) ^ (uint32_t(th.colour) * 40503u);
      const float a = float(h % 6283) / 1000.0f, e = float((h >> 13) % 1000) / 1000.0f;
      const float up = th.kind == api::BossScene::kSplash ? 0.7f + 0.3f * e : (e - 0.3f);
      const V3 d = Norm(V3{std::cos(a), up, std::sin(a)});
      const float reach = th.size * (0.3f + 0.7f * std::sqrt(age));
      const V3 p = c + d * reach + V3{0, -th.size * 0.6f * age * age, 0};
      const float r = th.size * (th.kind == api::BossScene::kSplash ? 0.09f : 0.06f) * (1.0f - 0.7f * age);
      int kind = th.kind == api::BossScene::kSplash ? kSnow : (i % 3 == 0 ? kStar : i % 3 == 1 ? kOrange : kRed);
      if (th.kind == api::BossScene::kSparks) kind = (i % 2) ? kGold : kTinselSilver;
      const float glow = th.kind == api::BossScene::kSplash ? 0.3f : 3.0f * (1.0f - age) + 0.2f;
      m.Gem(p, r, kind, std::min(glow, 2.99f));
    }
    if (th.kind == api::BossScene::kBlast && age < 0.35f)  // its flash
      m.Sphere(c, th.size * (0.25f + age), 10, 6, kStar, 2.8f * (1.0f - age / 0.35f));
    if (s.tree) {  // (D426: their smoke, spray and light; Santa's Air Raid's bursts as they were)
      if (th.kind == api::BossScene::kBlast) {
        fx.Puff(c, th.size * (0.5f + 0.8f * age), kFxGlow, kOrange, 1.2f * (1.0f - age) * (1.0f - age), float(th.colour));
        for (int k = 0; k < 4; ++k)
          fx.Puff(c + V3{0, th.size * 0.4f * age * float(k + 1), 0}, th.size * (0.3f + 0.4f * age) * (1.0f + 0.3f * float(k)),
                  kFxWisp, kCoal, 0.6f * (1.0f - age), float(th.colour * 4 + k), age * 2.0f);
      } else if (th.kind == api::BossScene::kSplash) {
        SprayColumn(m, fx, c, th.size * 0.7f, age, uint32_t(th.colour) * 53u + 7u, th.size * 0.4f);
      } else if (th.kind == api::BossScene::kSparks) {
        fx.Puff(c, th.size * (0.3f + 0.5f * age), kFxGlow, kGold, 1.0f * (1.0f - age) * (1.0f - age), float(th.colour));
      }
    }
  }
}

// What is there beside the things: the waves, the warning strips, the sea about the tree, its storm and its lightning.
void BuildRest(Mesh& m, Fx& fx, const api::BossScene& s, double t) {
  const float tf = float(std::fmod(t, 3600.0));
  const float sea = s.on ? 215.0f : 0.0f;  // (bf/src/xmas_boss_shared.h kSeaLevel: the boss mode's things only)
  // The waves (D426: a pair, one at each carrier): a wall of sea across its way, leaning forward, its crest's curling
  // foam and its spray, a band of foam left behind it.
  for (const api::BossScene::Wall& w : s.walls) {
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
  for (const api::BossScene::Strip& st : s.strips) {
    const V3 a = Of(st.from), b = Of(st.to);
    const V3 d = Norm(b - a), side = Norm(Cross(V3{0, 1, 0}, d)) * (st.width * 0.5f), lift{0, 0.06f, 0};
    const int kind = strip_kind[std::min<int>(st.colour, 2)];
    m.Quad(a - side + lift, b - side + lift, b + side + lift, a + side + lift, kind, std::min(st.glow, 2.99f));
  }
  if (!s.tree) {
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
    constexpr int rings = 7, segs = 40;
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
    // (Each point of its two sides once: the ones about its turn's end are its beginning's.)
    struct Point {
      V3 w, q;
    };
    static Point points[2][rings + 1][segs];
    for (int k : {0, 1})
      for (int j = 0; j <= rings; ++j)
        for (int i = 0; i < segs; ++i) at(j, i, k ? 1.0f : -1.0f, points[k][j][i].w, points[k][j][i].q);
    m.mat = kMatCloud;
    const auto quad = [&](const Point& a, const Point& b, const Point& c, const Point& d, V3 n) {
      Mesh::Two(m.out.add(6), m.Given(a.w, a.q, n, kCoal, 0.0f), m.Given(b.w, b.q, n, kCoal, 0.0f),
                m.Given(c.w, c.q, n, kCoal, 0.0f), m.Given(d.w, d.q, n, kCoal, 0.0f));
    };
    // Its underside first: seen from the sea, its top then fails the depth test instead of being shaded and covered
    // (run b6: the opaque pass 0.14 to 0.30 ms with the storm up, at 3200 x 1800).
    for (int k : {0, 1})
      for (int j = 0; j < rings; ++j)
        for (int i = 0; i < segs; ++i) {
          const Point &a = points[k][j][i], &b = points[k][j + 1][i], &c = points[k][j + 1][(i + 1) % segs],
                      &d = points[k][j][(i + 1) % segs];
          quad(a, b, c, d, Norm(Cross(b.w - a.w, c.w - a.w)) * (k ? 1.0f : -1.0f));
        }
    for (int i = 0; i < segs; ++i) {  // its rim
      const Point &a = points[1][rings][i], &b = points[1][rings][(i + 1) % segs], &c = points[0][rings][(i + 1) % segs],
                  &d = points[0][rings][i];
      quad(a, b, c, d, Norm(a.w - C));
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
  for (const api::BossScene::Bolt& b : s.bolts) {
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
}


bool Same(const float* a, const float* b, size_t count) { return !std::memcmp(a, b, count * sizeof(float)); }
bool Same(const api::BossScene::Thing& a, const api::BossScene::Thing& b) {
  return a.kind == b.kind && a.colour == b.colour && Same(a.pos, b.pos, 3) && Same(&a.size, &b.size, 1) &&
         Same(&a.turn, &b.turn, 1) && Same(a.ground, b.ground, std::size(a.ground));
}

// Whether nothing of a thing but a tree's lights moves with the clock or the camera: a tree without a delivery's flash, a
// pile, a present that lies where it was put (not the golden one, not one that somebody dropped).
bool StandsStill(const api::BossScene::Thing& th) {
  if (th.kind == api::BossScene::kPile) return true;
  if (std::isfinite(th.amount) && th.amount > 0.0f) return false;
  return th.kind == api::BossScene::kFirTree || (th.kind == api::BossScene::kParcel && th.colour % 5 != 4);
}

}  // namespace

void ThingVertices::grow(size_t least) {
  const size_t room = std::max({least, room_ + room_ / 2, size_t(8192)});
  std::unique_ptr<ThingVertex[]> data(new ThingVertex[room]);
  if (room_) std::memcpy(data.get(), data_.get(), room_ * sizeof(ThingVertex));
  data_ = std::move(data), room_ = room;
}

void Things::change(size_t first, size_t count) {
  if (!count) return;
  // (Two ranges with little between them cost more than one.)
  if (!changed_.empty() && first <= changed_.back().first + changed_.back().count + 128) {
    changed_.back().count = first + count - changed_.back().first;
  } else {
    changed_.push_back({first, count});
  }
}

void Things::build(const api::BossScene& scene, double now, const float eye[3], bool anew) {
  changed_.clear();
  solid_.go_to(0), effects_.go_to(0);
  Mesh m(solid_);
  Fx fx(effects_, Of(eye));
  kept_.resize(scene.things.size());
  bool moved = anew;  // what comes now does not lie where it lay
  for (size_t i = 0; i < scene.things.size(); ++i) {
    const api::BossScene::Thing& th = scene.things[i];
    Kept& kept = kept_[i];
    const size_t first = solid_.size();
    const bool still = StandsStill(th);
    if (still && kept.still && !moved && Same(th, kept.thing)) {
      if (th.kind == api::BossScene::kFirTree) {
        TreeEffects(fx, th);
        solid_.go_to(first + kept.lights);
        ThingVertex* at = solid_.add(kTreeLights * kGemVertices);
        for (int light = 0; light < kTreeLights; ++light) {
          const float glow = TreeGlow(th.colour & 3, light, now);
          for (int k = 0; k < kGemVertices; ++k, ++at) at->v[11] = glow;
        }
        change(first + kept.lights, kTreeLights * kGemVertices);
      }
      solid_.go_to(first + kept.count);
      continue;
    }
    size_t lights = first;
    BuildThing(m, fx, scene, th, now, lights);
    const size_t count = solid_.size() - first;
    moved = moved || count != kept.count;
    kept = {th, count, lights - first, still};
    change(first, count);
  }
  m.Unframe();
  const size_t first = solid_.size();
  BuildRest(m, fx, scene, now);
  change(first, solid_.size() - first);
}

}  // namespace bf::render::event
