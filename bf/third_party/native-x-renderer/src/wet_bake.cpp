// NativeXRenderer - D470: see wet_bake.h.

#include "wet_bake.h"

#include <rex/logging.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <set>
#include <unordered_map>
#include <vector>

#include "Sampler.h"

namespace native_x_renderer {

using namespace Diligent;

namespace {

constexpr int kSize = 512;     // the bake's texels a side (read bilinearly at the copy's own place in it)
constexpr size_t kMost = 64;   // bakes kept (as the wet copies: at most 64)

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
float BeFloat(const uint8_t* p) {
  const uint32_t v = Be32(p);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
float Half(uint16_t h) {
  const int exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  float v;
  if (exponent == 0) v = std::ldexp(float(mantissa), -24);
  else if (exponent == 31) v = mantissa ? 0.0f : 65504.0f;
  else v = std::ldexp(float(mantissa + 1024), exponent - 25);
  return (h & 0x8000) ? -v : v;
}
struct V3 {
  float x = 0, y = 0, z = 0;
};
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

// A bone's rows (3 x 4: world = R p + t), as the weapon's vertex shader has them.
struct Rows {
  float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
  V3 Apply(V3 p) const {
    return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3], m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
            m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
  }
  // Its inverse's linear part times (p - t) (a rotation with a uniform scale: the transpose over the scale squared).
  V3 Unapply(V3 w) const {
    const V3 d{w.x - m[0][3], w.y - m[1][3], w.z - m[2][3]};
    const float s2 = std::max(m[0][0] * m[0][0] + m[1][0] * m[1][0] + m[2][0] * m[2][0], 1e-12f);
    return V3{m[0][0] * d.x + m[1][0] * d.y + m[2][0] * d.z, m[0][1] * d.x + m[1][1] * d.y + m[2][1] * d.z,
              m[0][2] * d.x + m[1][2] * d.y + m[2][2] * d.z} *
           (1.0f / s2);
  }
};

struct Bake {
  RefCntAutoPtr<ITextureView> keep;            // (the texture kept alive while its bake is)
  std::set<std::array<uint32_t, 3>> meshes;    // vertex address, index address, index count: baked already
  std::vector<float> a, b;                     // kSize^2 x 4 each
  double density = 0.0, area = 0.0;            // the UVs a metre, weighted by the triangles' areas
  float down[3] = {0.0f, -1.0f, 0.0f};
  int main_bone = -1;
  float size = 1.0f;     // D474: the item's bead size factor (its places divided by it: 0.5 halves its beads and runs)
  std::string key;       // D474: its first mesh's triangles x vertices x stride, the size table's key
  bool dirty = false;
  RefCntAutoPtr<ITexture> ta, tb;
  RefCntAutoPtr<ITextureView> va, vb;
  std::chrono::steady_clock::time_point made{};
  uint64_t last_fed = 0;
};

struct State {
  std::mutex mutex;
  std::unordered_map<ITextureView*, Bake> bakes;
  RefCntAutoPtr<ISampler> point;
  uint64_t feeds = 0;
  float eye[3] = {0.0f, 0.0f, 0.0f};  // D482
  bool eye_ok = false;
};
State& S() {
  static State s;
  return s;
}

// D474 (the owner: "the scale of the wetness shader may need to be scaled smaller depending on each weapon or vehicle to
// keep consistency"): each item's bead size factor, so a bead reads as the same drop on every weapon and vehicle, keyed
// by its first mesh (triangles x vertices x vertex bytes: the same every run). 1 where not listed. Filled in from the
// per-faction sweep; NXR_WET_SIZE="key=factor,key=factor" overrides it (a developer's calibration).
struct SizeEntry {
  const char* key;
  float size;
  const char* why;
};
// (A key, else its kind: "weapon" or "vehicle".)
constexpr SizeEntry kSizes[] = {
    // (D477's cell is D217's on the Thompson, 1.4 cm, so every weapon and vehicle whose bake is in true metres is at 1.
    // An item modelled at another scale is listed here by its key. With D470's CC0 drops a "weapon" 0.5 was tried: their
    // largest read as blotches several centimetres long, runs ro9_us_inf_new and ro9_us_sco_new.)
    {"", 1.0f, ""},
};
float SizeFor(const std::string& key, bool weapon) {
  static const std::unordered_map<std::string, float> over = [] {
    std::unordered_map<std::string, float> m;
    if (const char* e = std::getenv("NXR_WET_SIZE"); e && *e) {
      std::string all(e);
      size_t at = 0;
      while (at < all.size()) {
        size_t end = all.find(',', at);
        if (end == std::string::npos) end = all.size();
        const std::string one = all.substr(at, end - at);
        if (const size_t eq = one.find('='); eq != std::string::npos) m[one.substr(0, eq)] = float(std::atof(one.c_str() + eq + 1));
        at = end + 1;
      }
    }
    return m;
  }();
  if (auto it = over.find(key); it != over.end() && it->second > 0.01f) return it->second;
  for (const SizeEntry& e : kSizes)
    if (*e.key && key == e.key) return e.size;
  const char* kind = weapon ? "weapon" : "vehicle";
  if (auto it = over.find(kind); it != over.end() && it->second > 0.01f) return it->second;
  for (const SizeEntry& e : kSizes)
    if (std::strcmp(e.key, kind) == 0) return e.size;
  return 1.0f;
}

Rows BoneRows(const float* c, int bone) {
  Rows r;
  if (!c) return r;
  const float step = c[255 * 4];
  if (!(step >= 1.0f && step <= 8.0f)) return r;
  const int first = 17 + int(std::lround(step * float(bone)));
  if (first < 0 || first + 2 >= 255) return r;
  std::memcpy(r.m, c + size_t(first) * 4, sizeof(r.m));
  return r;
}

// One triangle into the bake: in every texel whose middle it covers (and at least the one under its middle), the
// place on the mesh there (metres, the mesh's frame) and the mesh's smooth facing there (the vertices' normals, made
// from the faces round each vertex), from the texel's place in the triangle.
// D482: `controls`: the triangle is of the model's controls (its facing's w 2, else 1: no beads or runs there).
void Raster(Bake& k, const V3 p[3], const V3 nv[3], const float u[3], const float v[3], bool controls) {
  const V3 e1 = p[1] - p[0], e2 = p[2] - p[0];
  const V3 n = Cross(e1, e2);
  const float area = 0.5f * std::sqrt(std::max(Dot(n, n), 0.0f));
  const float uv_area = 0.5f * std::abs((u[1] - u[0]) * (v[2] - v[0]) - (v[1] - v[0]) * (u[2] - u[0]));
  if (!(area > 1e-9f)) return;
  if (uv_area > 1e-12f) k.density += std::sqrt(uv_area / area) * area, k.area += area;
  // (Into the texture's own tile: a model mapped once over it, its UVs a whole number of tiles off at most.)
  const float ou = std::floor(std::min({u[0], u[1], u[2]})), ov = std::floor(std::min({v[0], v[1], v[2]}));
  const float x[3] = {(u[0] - ou) * kSize, (u[1] - ou) * kSize, (u[2] - ou) * kSize};
  const float y[3] = {(v[0] - ov) * kSize, (v[1] - ov) * kSize, (v[2] - ov) * kSize};
  const int x0 = std::max(int(std::floor(std::min({x[0], x[1], x[2]}))), 0);
  const int x1 = std::min(int(std::ceil(std::max({x[0], x[1], x[2]}))), kSize - 1);
  const int y0 = std::max(int(std::floor(std::min({y[0], y[1], y[2]}))), 0);
  const int y1 = std::min(int(std::ceil(std::max({y[0], y[1], y[2]}))), kSize - 1);
  const float twice = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
  auto put = [&](int tx, int ty, float w0, float w1, float w2) {
    const size_t i = (size_t(ty) * kSize + size_t(tx)) * 4;
    const V3 at = p[0] * w0 + p[1] * w1 + p[2] * w2;
    V3 f = nv[0] * w0 + nv[1] * w1 + nv[2] * w2;
    const float l = std::sqrt(Dot(f, f));
    f = l > 1e-6f ? f * (1.0f / l) : n * (1.0f / (2.0f * area));
    k.a[i] = at.x, k.a[i + 1] = at.y, k.a[i + 2] = at.z, k.a[i + 3] = 1.0f;
    k.b[i] = f.x, k.b[i + 1] = f.y, k.b[i + 2] = f.z, k.b[i + 3] = controls ? 2.0f : 1.0f;
  };
  bool any = false;
  if (std::abs(twice) > 1e-9f && x1 - x0 < kSize && y1 - y0 < kSize) {
    for (int ty = y0; ty <= y1; ++ty)
      for (int tx = x0; tx <= x1; ++tx) {
        const float px = float(tx) + 0.5f, py = float(ty) + 0.5f;
        const float w0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / twice;
        const float w1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / twice;
        const float w2 = 1.0f - w0 - w1;
        if (w0 >= -1e-4f && w1 >= -1e-4f && w2 >= -1e-4f) put(tx, ty, w0, w1, w2), any = true;
      }
  }
  if (!any) {
    const int cx = std::clamp(int((x[0] + x[1] + x[2]) / 3.0f), 0, kSize - 1);
    const int cy = std::clamp(int((y[0] + y[1] + y[2]) / 3.0f), 0, kSize - 1);
    put(cx, cy, 1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f);
  }
}

// The baked texels spread four texels into the empty ones round them (the seams of the texture's islands, read
// bilinearly by the copy's own texels at their edges).
void Dilate(Bake& k) {
  for (int pass = 0; pass < 4; ++pass) {
    std::vector<float> a = k.a, b = k.b;
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x) {
        const size_t i = (size_t(y) * kSize + size_t(x)) * 4;
        if (k.a[i + 3] != 0.0f) continue;
        for (int d = 0; d < 4; ++d) {
          const int nx = x + (d == 0 ? 1 : d == 1 ? -1 : 0), ny = y + (d == 2 ? 1 : d == 3 ? -1 : 0);
          if (nx < 0 || ny < 0 || nx >= kSize || ny >= kSize) continue;
          const size_t j = (size_t(ny) * kSize + size_t(nx)) * 4;
          if (k.a[j + 3] == 0.0f) continue;
          std::copy(k.a.begin() + j, k.a.begin() + j + 4, a.begin() + i);
          std::copy(k.b.begin() + j, k.b.begin() + j + 4, b.begin() + i);
          break;
        }
      }
    k.a.swap(a), k.b.swap(b);
  }
}

}  // namespace

void WetBakeFeed(const WetBakeDraw& d) {
  if (!d.texture || !d.vertices || d.stride_bytes < 12 || d.position < 0 || d.uv < 0 || !d.index_count) return;
  State& s = S();
  std::lock_guard lock(s.mutex);
  ++s.feeds;
  auto it = s.bakes.find(d.texture);
  if (it == s.bakes.end()) {
    if (s.bakes.size() >= kMost) {  // (the one fed longest ago let go)
      auto oldest = s.bakes.begin();
      for (auto o = s.bakes.begin(); o != s.bakes.end(); ++o)
        if (o->second.last_fed < oldest->second.last_fed) oldest = o;
      s.bakes.erase(oldest);
    }
    it = s.bakes.emplace(d.texture, Bake{}).first;
    it->second.keep = d.texture;
    it->second.a.assign(size_t(kSize) * kSize * 4, 0.0f), it->second.b.assign(size_t(kSize) * kSize * 4, 0.0f);
  }
  Bake& k = it->second;
  k.last_fed = s.feeds;
  const uint32_t vertex_count = d.vertex_bytes / d.stride_bytes;
  auto bone_of = [&](uint32_t v) { return d.bone >= 0 ? int(d.vertices[size_t(v) * d.stride_bytes + d.bone + 3]) : 0; };
  // The world's down in the mesh's frame: the weapon's main part's (its bones' rows are the world's), a vehicle's
  // model's own (taken as upright).
  if (d.weapon && d.bone >= 0 && k.main_bone >= 0) {
    const Rows m = BoneRows(d.vs_constants, k.main_bone);
    const float x = -m.m[1][0], y = -m.m[1][1], z = -m.m[1][2], l = std::sqrt(x * x + y * y + z * z);
    if (l > 1e-6f) k.down[0] = x / l, k.down[1] = y / l, k.down[2] = z / l;
  }
  if (!d.weapon && d.vs_constants && d.world_register <= 253) {
    const float* r = d.vs_constants + size_t(d.world_register) * 4;
    const float x = -r[4], y = -r[5], z = -r[6], l = std::sqrt(x * x + y * y + z * z);
    if (l > 0.5f && l < 2.0f) k.down[0] = x / l, k.down[1] = y / l, k.down[2] = z / l;
  }
  if (!k.meshes.insert({d.vertex_address, d.index_address, d.index_count}).second) return;
  std::vector<uint32_t> idx(d.index_count);
  for (uint32_t i = 0; i < d.index_count; ++i)
    idx[i] = !d.indices ? i
             : d.index_32 ? Be32(d.indices + size_t(i) * 4)
                          : uint32_t(d.indices[size_t(i) * 2]) << 8 | d.indices[size_t(i) * 2 + 1];
  std::vector<uint32_t> tris;
  if (d.primitive == 4) {
    tris = idx;
    tris.resize(tris.size() / 3 * 3);
  } else if (d.primitive == 6) {
    for (size_t i = 0; i + 2 < idx.size(); ++i) {
      if (idx[i] == idx[i + 1] || idx[i + 1] == idx[i + 2] || idx[i] == idx[i + 2]) continue;
      if (i & 1) tris.insert(tris.end(), {idx[i + 1], idx[i], idx[i + 2]});
      else tris.insert(tris.end(), {idx[i], idx[i + 1], idx[i + 2]});
    }
  }
  uint32_t highest = 0;
  for (uint32_t i : tris) highest = std::max(highest, i);
  if (tris.empty() || highest >= vertex_count) return;
  if (d.weapon && d.bone >= 0 && k.main_bone < 0) {  // the bone most of its first draw's vertices are on: the gun's body
    std::unordered_map<int, uint32_t> count;
    for (uint32_t i : tris) ++count[bone_of(i)];
    uint32_t most = 0;
    for (const auto& [bone, n] : count)
      if (n > most) most = n, k.main_bone = bone;
  }
  if (k.key.empty()) {  // (D474: the item's key from its first mesh, and its size factor)
    k.key = std::to_string(tris.size() / 3) + "x" + std::to_string(vertex_count) + "x" + std::to_string(d.stride_bytes);
    k.size = d.sized ? SizeFor(k.key, d.weapon) : 1.0f;
    REXLOG_INFO("[native_x_renderer] wet bake (D474): a {} item, key {}, size factor {}", d.weapon ? "weapon" : "vehicle",
                k.key, k.size);
  }
  const float inv_size = 1.0f / std::max(k.size, 0.01f);
  const Rows main = d.weapon ? BoneRows(d.vs_constants, std::max(k.main_bone, 0)) : Rows{};
  auto place = [&](uint32_t v) {
    const uint8_t* p = d.vertices + size_t(v) * d.stride_bytes;
    const uint8_t* q = p + d.position;
    auto half = [&](int i) { return Half(uint16_t(q[i] << 8 | q[i + 1])); };
    V3 at = d.position_half ? V3{half(0), half(2), half(4)} : V3{BeFloat(q), BeFloat(q + 4), BeFloat(q + 8)};
    if (d.weapon && d.bone >= 0) at = main.Unapply(BoneRows(d.vs_constants, bone_of(v)).Apply(at));
    return at * inv_size;
  };
  auto uv = [&](uint32_t v, float& u, float& t) {
    const uint8_t* p = d.vertices + size_t(v) * d.stride_bytes + d.uv;
    if (d.uv_32) u = BeFloat(p), t = BeFloat(p + 4);
    else u = Half(uint16_t(p[0] << 8 | p[1])), t = Half(uint16_t(p[2] << 8 | p[3]));
  };
  // (The places once each, then the vertices' smooth normals: the faces round each, by their areas.)
  std::vector<V3> places(highest + 1), normals(highest + 1);
  std::vector<uint8_t> have(highest + 1, 0);
  for (uint32_t i : tris)
    if (!have[i]) have[i] = 1, places[i] = place(i);
  for (size_t i = 0; i + 2 < tris.size(); i += 3) {
    const V3 f = Cross(places[tris[i + 1]] - places[tris[i]], places[tris[i + 2]] - places[tris[i]]);
    if (!std::isfinite(f.x) || !std::isfinite(f.y) || !std::isfinite(f.z)) continue;
    for (int j = 0; j < 3; ++j) normals[tris[i + j]] = normals[tris[i + j]] + f;
  }
  // D482: a triangle of the controls: on one of the parts listed, or on the box's part with its middle in the box (in
  // that part's own frame: its vertices' places as stored, before D474's factor).
  auto of_controls = [&](size_t i) {
    if (!d.clear || d.weapon || d.bone < 0) return false;
    const int part = bone_of(tris[i]);
    if (part < 64 && (d.clear->parts >> part & 1u)) return true;
    if (d.clear->box_part > 63 || uint32_t(part) != d.clear->box_part) return false;
    V3 m{};
    for (int j = 0; j < 3; ++j) m = m + places[tris[i + j]] * (1.0f / 3.0f);
    m = m * std::max(k.size, 0.01f);
    const float* c = d.clear->box;
    return m.x >= c[0] && m.y >= c[1] && m.z >= c[2] && m.x <= c[3] && m.y <= c[4] && m.z <= c[5];
  };
  for (size_t i = 0; i + 2 < tris.size(); i += 3) {
    float u[3], t[3];
    V3 p[3], nv[3];
    bool ok = true;
    for (int j = 0; j < 3; ++j) {
      p[j] = places[tris[i + j]], nv[j] = normals[tris[i + j]];
      uv(tris[i + j], u[j], t[j]);
      ok = ok && std::isfinite(p[j].x) && std::isfinite(p[j].y) && std::isfinite(p[j].z) && std::isfinite(u[j]) &&
           std::isfinite(t[j]) && std::abs(u[j]) < 64.0f && std::abs(t[j]) < 64.0f && std::abs(p[j].x) < 1e4f &&
           std::abs(p[j].y) < 1e4f && std::abs(p[j].z) < 1e4f;
    }
    if (ok) Raster(k, p, nv, u, t, of_controls(i));
  }
  k.dirty = true;
  static int said = 0;
  if (said < 24) {
    ++said;
    REXLOG_INFO("[native_x_renderer] wet bake (D470): a {} mesh into a texture's bake: {} triangles, {} vertices of {} "
                "bytes, {} UVs a metre so far", d.weapon ? "weapon" : "vehicle", tris.size() / 3, vertex_count,
                d.stride_bytes, k.area > 0.0 ? k.density / k.area : 0.0);
  }
}

void WetBakeSetEye(const float eye[3]) {
  State& s = S();
  std::lock_guard lock(s.mutex);
  std::copy(eye, eye + 3, s.eye);
  s.eye_ok = true;
}

bool WetBakeGet(IRenderDevice* device, ITextureView* texture, ITextureView** a, ITextureView** b, float down[3],
                float* uv_per_metre, float eye_mesh[4]) {
  if (!device || !texture) return false;
  State& s = S();
  std::lock_guard lock(s.mutex);
  auto it = s.bakes.find(texture);
  if (it == s.bakes.end()) return false;
  Bake& k = it->second;
  const auto now = std::chrono::steady_clock::now();
  if (k.dirty && (!k.va || now - k.made > std::chrono::milliseconds(500))) {
    k.dirty = false, k.made = now;
    Bake spread = k;  // (dilated in a copy: later triangles still go into the bare bake)
    Dilate(spread);
    if (!s.point) {
      SamplerDesc sd;
      sd.MinFilter = sd.MagFilter = sd.MipFilter = FILTER_TYPE_LINEAR;
      sd.AddressU = sd.AddressV = sd.AddressW = TEXTURE_ADDRESS_CLAMP;
      device->CreateSampler(sd, &s.point);
    }
    for (int w = 0; w < 2; ++w) {
      TextureDesc t;
      t.Name = w ? "NativeXRenderer wet bake (facing)" : "NativeXRenderer wet bake (place)";
      t.Type = RESOURCE_DIM_TEX_2D;
      t.Width = t.Height = kSize;
      t.Format = TEX_FORMAT_RGBA32_FLOAT;  // (a place in metres to a tenth of a millimetre over a tank)
      t.BindFlags = BIND_SHADER_RESOURCE;
      t.Usage = USAGE_IMMUTABLE;
      TextureSubResData sub(w ? spread.b.data() : spread.a.data(), kSize * 16);
      TextureData data(&sub, 1);
      RefCntAutoPtr<ITexture>& tex = w ? k.tb : k.ta;
      tex.Release();
      device->CreateTexture(t, &data, &tex);
      RefCntAutoPtr<ITextureView>& view = w ? k.vb : k.va;
      view = tex ? RefCntAutoPtr<ITextureView>(tex->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)) : RefCntAutoPtr<ITextureView>();
      if (view && s.point) view->SetSampler(s.point);
    }
  }
  if (!k.va || !k.vb || k.area <= 0.0) return false;
  *a = k.va, *b = k.vb;
  std::copy(k.down, k.down + 3, down);
  *uv_per_metre = float(k.density / k.area);
  if (eye_mesh) std::fill(eye_mesh, eye_mesh + 4, 0.0f);  // (D482 chooses its controls by part now: no eye)
  return true;
}

void WetBakeClear() {
  State& s = S();
  std::lock_guard lock(s.mutex);
  s.bakes.clear();
}

}  // namespace native_x_renderer
