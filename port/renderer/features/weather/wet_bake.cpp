// See wet_bake.h. NativeXRenderer 0.4.8.12's bake (MIT, Copyright (c) 2026 Gustavo Garcia).
#include "wet_bake.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <set>

#include "../../sync/src/thread_name.h"

namespace bf::render::weather {

using namespace gfx;

namespace {

constexpr int kSize = 512;  // texels a side, read bilinearly
constexpr size_t kFloats = size_t(kSize) * kSize * 4;

uint32_t word_at(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
float float_at(const uint8_t* p) {
  const uint32_t v = word_at(p);
  float f;
  std::memcpy(&f, &v, sizeof(f));
  return f;
}
float half_at(const uint8_t* p) {
  const uint32_t h = uint32_t(p[0]) << 8 | p[1];
  const int exponent = int(h >> 10 & 0x1F), mantissa = int(h & 0x3FF);
  float v;
  if (exponent == 0) {
    v = std::ldexp(float(mantissa), -24);
  } else if (exponent == 31) {
    v = mantissa ? 0.0f : 65504.0f;
  } else {
    v = std::ldexp(float(mantissa + 1024), exponent - 25);
  }
  return h & 0x8000 ? -v : v;
}

struct V3 {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
bool finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// The rows of a bone: the world's place is R p + t.
struct Rows {
  float m[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
  V3 apply(V3 p) const {
    return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3],
            m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
            m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
  }
  // Back again. It is a rotation with one scale, so the transpose over the scale squared does it.
  V3 back(V3 w) const {
    const V3 d{w.x - m[0][3], w.y - m[1][3], w.z - m[2][3]};
    const float s2 = std::max(m[0][0] * m[0][0] + m[1][0] * m[1][0] + m[2][0] * m[2][0], 1e-12f);
    return V3{m[0][0] * d.x + m[1][0] * d.y + m[2][0] * d.z, m[0][1] * d.x + m[1][1] * d.y + m[2][1] * d.z,
              m[0][2] * d.x + m[1][2] * d.y + m[2][2] * d.z} *
           (1.0f / s2);
  }
};

// The rows of a gun's bone in its vertex shader's constants: from c17 on, a step apart that c255.x gives.
Rows bone_rows(const float* c, int bone) {
  Rows r;
  if (!c) return r;
  const float step = c[255 * 4];
  if (!(step >= 1.0f && step <= 8.0f)) return r;
  const int first = 17 + int(std::lround(step * float(bone)));
  if (first < 0 || first + 2 >= 255) return r;
  std::memcpy(r.m, c + size_t(first) * 4, sizeof(r.m));
  return r;
}

}  // namespace

struct WetBake::Work {
  Fields bare;           // the worker's: later triangles still go into it
  bool due = false;      // the worker's: baked since it last handed over
  std::chrono::steady_clock::time_point handed{};
  Fields ready;          // spread over the seams, for the render thread; under the lock
  bool is_ready = false;
  int main_bone = -1;    // the one most of the gun's first mesh hangs on; under the lock
};

struct WetBake::Job {
  std::shared_ptr<Work> work;
  Draw draw;
  std::vector<uint8_t> vertices, indices;
  std::vector<float> constants;
};

struct WetBake::Bake {
  std::set<std::array<uint32_t, 3>> meshes;  // the vertices' and the indices' address and their count: baked already
  std::shared_ptr<Work> work = std::make_shared<Work>();
  float uv_per_metre = 0.0f;
  float down[3] = {0.0f, -1.0f, 0.0f};
  RefCntAutoPtr<ITexture> place, facing;
  uint32_t version = 0;
};

namespace {

// One triangle into the fields: in every texel whose middle it covers, and at least in the one under its own middle.
template <typename Fields>
void raster(Fields& out, const V3 p[3], const V3 normal[3], const float u[3], const float v[3], bool controls) {
  const V3 n = cross(p[1] - p[0], p[2] - p[0]);
  const float area = 0.5f * std::sqrt(std::max(dot(n, n), 0.0f));
  const float uv_area = 0.5f * std::abs((u[1] - u[0]) * (v[2] - v[0]) - (v[1] - v[0]) * (u[2] - u[0]));
  if (!(area > 1e-9f)) return;
  if (uv_area > 1e-12f) out.density += std::sqrt(uv_area / area) * area, out.area += area;
  // Into the texture's own tile: the coordinates of a model are at most a whole number of tiles off.
  const float ou = std::floor(std::min({u[0], u[1], u[2]})), ov = std::floor(std::min({v[0], v[1], v[2]}));
  const float x[3] = {(u[0] - ou) * kSize, (u[1] - ou) * kSize, (u[2] - ou) * kSize};
  const float y[3] = {(v[0] - ov) * kSize, (v[1] - ov) * kSize, (v[2] - ov) * kSize};
  const int x0 = std::max(int(std::floor(std::min({x[0], x[1], x[2]}))), 0);
  const int x1 = std::min(int(std::ceil(std::max({x[0], x[1], x[2]}))), kSize - 1);
  const int y0 = std::max(int(std::floor(std::min({y[0], y[1], y[2]}))), 0);
  const int y1 = std::min(int(std::ceil(std::max({y[0], y[1], y[2]}))), kSize - 1);
  const float twice = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
  const auto put = [&](int tx, int ty, float w0, float w1, float w2) {
    const size_t i = (size_t(ty) * kSize + size_t(tx)) * 4;
    const V3 at = p[0] * w0 + p[1] * w1 + p[2] * w2;
    V3 f = normal[0] * w0 + normal[1] * w1 + normal[2] * w2;
    const float length = std::sqrt(dot(f, f));
    f = length > 1e-6f ? f * (1.0f / length) : n * (1.0f / (2.0f * area));
    float* const place = &out.place[i];
    float* const facing = &out.facing[i];
    place[0] = at.x, place[1] = at.y, place[2] = at.z, place[3] = 1.0f;
    facing[0] = f.x, facing[1] = f.y, facing[2] = f.z, facing[3] = controls ? 2.0f : 1.0f;
  };
  bool any = false;
  if (std::abs(twice) > 1e-9f && x1 - x0 < kSize && y1 - y0 < kSize) {
    for (int ty = y0; ty <= y1; ++ty) {
      for (int tx = x0; tx <= x1; ++tx) {
        const float px = float(tx) + 0.5f, py = float(ty) + 0.5f;
        const float w0 = ((x[1] - px) * (y[2] - py) - (x[2] - px) * (y[1] - py)) / twice;
        const float w1 = ((x[2] - px) * (y[0] - py) - (x[0] - px) * (y[2] - py)) / twice;
        const float w2 = 1.0f - w0 - w1;
        if (w0 >= -1e-4f && w1 >= -1e-4f && w2 >= -1e-4f) put(tx, ty, w0, w1, w2), any = true;
      }
    }
  }
  if (!any) {
    put(std::clamp(int((x[0] + x[1] + x[2]) / 3.0f), 0, kSize - 1),
        std::clamp(int((y[0] + y[1] + y[2]) / 3.0f), 0, kSize - 1), 1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f);
  }
}

// The covered texels spread by four into the empty ones round them: the copy reads bilinearly over the seams of the
// texture's islands.
template <typename Fields>
void spread(Fields& f) {
  for (int pass = 0; pass < 4; ++pass) {
    std::vector<float> place = f.place, facing = f.facing;
    for (int y = 0; y < kSize; ++y) {
      for (int x = 0; x < kSize; ++x) {
        const size_t i = (size_t(y) * kSize + size_t(x)) * 4;
        if (f.place[i + 3] != 0.0f) continue;
        for (int d = 0; d < 4; ++d) {
          const int nx = x + (d == 0 ? 1 : d == 1 ? -1 : 0), ny = y + (d == 2 ? 1 : d == 3 ? -1 : 0);
          if (nx < 0 || ny < 0 || nx >= kSize || ny >= kSize) continue;
          const size_t j = (size_t(ny) * kSize + size_t(nx)) * 4;
          if (f.place[j + 3] == 0.0f) continue;
          std::copy_n(&f.place[j], 4, &place[i]);
          std::copy_n(&f.facing[j], 4, &facing[i]);
          break;
        }
      }
    }
    f.place.swap(place), f.facing.swap(facing);
  }
}

}  // namespace

WetBake::WetBake() = default;
WetBake::~WetBake() { release(); }

// The worker's part of a mesh.
void WetBake::bake(Job& job) {
  const Draw& d = job.draw;
  Work& k = *job.work;
  const uint32_t vertex_count = d.vertex_bytes / d.stride;
  const auto bone_of = [&](uint32_t v) {
    return d.bone >= 0 ? int(d.vertices[size_t(v) * d.stride + size_t(d.bone) + 3]) : 0;
  };
  const auto index = [&](uint32_t i) -> uint32_t {
    if (!d.indices) return i;
    if (d.index_32) return word_at(d.indices + size_t(i) * 4);
    return uint32_t(d.indices[size_t(i) * 2]) << 8 | d.indices[size_t(i) * 2 + 1];
  };
  std::vector<uint32_t> tris;
  if (d.primitive == 4) {
    tris.resize(d.index_count / 3 * 3);
    for (uint32_t i = 0; i < tris.size(); ++i) tris[i] = index(i);
  } else if (d.primitive == 6) {
    for (uint32_t i = 0; i + 2 < d.index_count; ++i) {
      const uint32_t a = index(i), b = index(i + 1), c = index(i + 2);
      if (a == b || b == c || a == c) continue;
      if (i & 1) {
        tris.insert(tris.end(), {b, a, c});
      } else {
        tris.insert(tris.end(), {a, b, c});
      }
    }
  }
  if (tris.empty()) return;
  const uint32_t highest = *std::max_element(tris.begin(), tris.end());
  if (highest >= vertex_count) return;

  int main_bone = 0;
  if (d.weapon && d.bone >= 0) {
    std::lock_guard lock(lock_);
    if (k.main_bone < 0) {
      std::unordered_map<int, uint32_t> count;
      for (const uint32_t i : tris) ++count[bone_of(i)];
      uint32_t most = 0;
      for (const auto& [bone, n] : count) {
        if (n > most) most = n, k.main_bone = bone;
      }
    }
    main_bone = std::max(k.main_bone, 0);
  }
  const Rows main = d.weapon ? bone_rows(d.constants, main_bone) : Rows{};

  // Each vertex's place in the mesh's frame, and its normal from the faces round it, by their areas.
  std::vector<V3> places(size_t(highest) + 1), normals(size_t(highest) + 1);
  std::vector<uint8_t> have(size_t(highest) + 1, 0);
  for (const uint32_t v : tris) {
    if (have[v]) continue;
    have[v] = 1;
    const uint8_t* const p = d.vertices + size_t(v) * d.stride + size_t(d.position);
    V3 at = d.position_half ? V3{half_at(p), half_at(p + 2), half_at(p + 4)}
                            : V3{float_at(p), float_at(p + 4), float_at(p + 8)};
    if (d.weapon && d.bone >= 0) at = main.back(bone_rows(d.constants, bone_of(v)).apply(at));
    places[v] = at;
  }
  for (size_t i = 0; i + 2 < tris.size(); i += 3) {
    const V3 face = cross(places[tris[i + 1]] - places[tris[i]], places[tris[i + 2]] - places[tris[i]]);
    if (!finite(face)) continue;
    for (int j = 0; j < 3; ++j) normals[tris[i + j]] = normals[tris[i + j]] + face;
  }
  // A triangle of the controls: on one of the parts named, or on the box's part with its middle in the box.
  const auto of_controls = [&](size_t i) {
    if (d.weapon || d.bone < 0) return false;
    const int part = bone_of(tris[i]);
    if (part < 64 && (d.clear.parts >> part & 1)) return true;
    if (d.clear.box_part > 63 || uint32_t(part) != d.clear.box_part) return false;
    const V3 m = (places[tris[i]] + places[tris[i + 1]] + places[tris[i + 2]]) * (1.0f / 3.0f);
    const float* const c = d.clear.box;
    return m.x >= c[0] && m.y >= c[1] && m.z >= c[2] && m.x <= c[3] && m.y <= c[4] && m.z <= c[5];
  };
  if (k.bare.place.empty()) k.bare.place.assign(kFloats, 0.0f), k.bare.facing.assign(kFloats, 0.0f);
  for (size_t i = 0; i + 2 < tris.size(); i += 3) {
    V3 p[3], n[3];
    float u[3], v[3];
    bool ok = true;
    for (int j = 0; j < 3; ++j) {
      p[j] = places[tris[i + j]], n[j] = normals[tris[i + j]];
      const uint8_t* const uv = d.vertices + size_t(tris[i + j]) * d.stride + size_t(d.uv);
      u[j] = d.uv_32 ? float_at(uv) : half_at(uv);
      v[j] = d.uv_32 ? float_at(uv + 4) : half_at(uv + 2);
      ok = ok && finite(p[j]) && std::isfinite(u[j]) && std::isfinite(v[j]) && std::abs(u[j]) < 64.0f &&
           std::abs(v[j]) < 64.0f && std::abs(p[j].x) < 1e4f && std::abs(p[j].y) < 1e4f && std::abs(p[j].z) < 1e4f;
    }
    if (ok) raster(k.bare, p, n, u, v, of_controls(i));
  }
  k.due = true;
}

// What is baked goes to the render thread: at once the first time, then every half a second while more meshes come, and
// once more when no more do (`last`).
void WetBake::hand_over(Work& k, bool last) {
  const auto now = std::chrono::steady_clock::now();
  if (!k.due || k.bare.place.empty()) return;
  const bool first = k.handed == std::chrono::steady_clock::time_point{};
  if (!first && !last && now - k.handed < std::chrono::milliseconds(500)) return;
  k.due = false, k.handed = now;
  Fields out = k.bare;
  spread(out);
  std::lock_guard lock(lock_);
  std::swap(k.ready, out);
  k.is_ready = true;
}

void WetBake::work() {
  name_this_thread("BF Wet bake");
  std::vector<std::shared_ptr<Work>> due;
  for (;;) {
    std::unique_ptr<Job> job;
    bool last;
    {
      std::unique_lock lock(lock_);
      wake_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
      if (stop_) return;
      job = std::move(jobs_.front());
      jobs_.pop_front();
      last = jobs_.empty();
    }
    bake(*job);
    if (std::find(due.begin(), due.end(), job->work) == due.end()) due.push_back(job->work);
    for (auto it = due.begin(); it != due.end();) {
      hand_over(**it, last);
      it = (*it)->due ? it + 1 : due.erase(it);
    }
  }
}

void WetBake::feed(uint64_t id, const Draw& d) {
  if (!d.vertices || d.stride < 12 || d.position < 0 || d.uv < 0 || !d.index_count) return;
  std::lock_guard lock(lock_);
  std::unique_ptr<Bake>& slot = bakes_[id];
  if (!slot) slot = std::make_unique<Bake>();
  Bake& k = *slot;
  // The world's down in the mesh's frame: by the gun's main part (its bones' rows are the world's), or by the vehicle's
  // matrix.
  const auto take_down = [&](const float* up, float least, float most) {
    const float length = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (!(length > least && length < most)) return;
    for (int i = 0; i < 3; ++i) k.down[i] = -up[i] / length;
  };
  if (d.weapon && d.bone >= 0 && k.work->main_bone >= 0) {
    take_down(bone_rows(d.constants, k.work->main_bone).m[1], 1e-6f, 1e30f);
  }
  if (!d.weapon && d.constants && d.world_register <= 253) {
    take_down(d.constants + (size_t(d.world_register) + 1) * 4, 0.5f, 2.0f);
  }
  if (!k.meshes.insert({d.vertex_address, d.index_address, d.index_count}).second) return;
  // Copied now: the game's memory may hold something else by the time the worker reads it.
  auto job = std::make_unique<Job>();
  job->work = k.work;
  job->draw = d;
  job->vertices.assign(d.vertices, d.vertices + d.vertex_bytes);
  job->draw.vertices = job->vertices.data();
  if (d.indices) {
    job->indices.assign(d.indices, d.indices + size_t(d.index_count) * (d.index_32 ? 4 : 2));
    job->draw.indices = job->indices.data();
  }
  if (d.constants) {
    job->constants.assign(d.constants, d.constants + 256 * 4);
    job->draw.constants = job->constants.data();
  }
  jobs_.push_back(std::move(job));
  if (!worker_.joinable()) worker_ = std::thread([this] { work(); });
  wake_.notify_one();
}

bool WetBake::get(IRenderDevice& device, uint64_t id, Baked& out) {
  Fields ready;
  Bake* k = nullptr;
  {
    std::lock_guard lock(lock_);
    const auto it = bakes_.find(id);
    if (it == bakes_.end()) return false;
    k = it->second.get();
    if (k->work->is_ready) std::swap(ready, k->work->ready), k->work->is_ready = false;
  }
  if (!ready.place.empty()) {
    k->uv_per_metre = ready.area > 0.0 ? float(ready.density / ready.area) : 0.0f;
    ++k->version;
    for (int i = 0; i < 2; ++i) {
      TextureDesc t;
      t.Name = i ? "a wet model's facing" : "a wet model's places";
      t.Type = RESOURCE_DIM_TEX_2D;
      t.Width = t.Height = kSize;
      t.Format = TEX_FORMAT_RGBA32_FLOAT;  // metres, to a tenth of a millimetre over a tank
      t.BindFlags = BIND_SHADER_RESOURCE;
      t.Usage = USAGE_IMMUTABLE;
      TextureSubResData texels(i ? ready.facing.data() : ready.place.data(), kSize * 16);
      TextureData data(&texels, 1);
      RefCntAutoPtr<ITexture>& texture = i ? k->facing : k->place;
      texture.Release();
      device.CreateTexture(t, &data, &texture);
    }
  }
  if (!k->place || !k->facing || !(k->uv_per_metre > 0.0f)) return false;
  out.place = k->place->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  out.facing = k->facing->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  std::copy_n(k->down, 3, out.down);
  out.uv_per_metre = k->uv_per_metre;
  out.version = k->version;
  return true;
}

void WetBake::forget(uint64_t id) {
  std::lock_guard lock(lock_);
  bakes_.erase(id);
}

void WetBake::release() {
  {
    std::lock_guard lock(lock_);
    stop_ = true;
    jobs_.clear();
  }
  wake_.notify_one();
  if (worker_.joinable()) worker_.join();
  bakes_.clear();
  stop_ = false;
}

}  // namespace bf::render::weather
