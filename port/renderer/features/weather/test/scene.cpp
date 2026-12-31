// See scene.h.
#include "scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <thread>

namespace weather_test {
namespace {

constexpr float kPi = 3.14159265358979f;
struct Vec {
  float x = 0, y = 0, z = 0;
};
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator*(Vec a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec unit(Vec a) { return a * (1.0f / std::sqrt(std::max(dot(a, a), 1e-20f))); }

float smooth(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
bool on_road(float x, float z) { return std::fabs(x - 0.15f * z - 34.0f) < 3.0f; }

struct Box {
  Vec low, high;
  Vec color;
  uint32_t mask;  // the kind of surface
};
// Buildings, a slab on posts to stand under, a wall, and a pole.
const std::vector<Box>& boxes() {
  static const std::vector<Box> all = [] {
    std::vector<Box> out;
    auto put = [&](float x, float z, float w, float h, float d, Vec c, float lift = 0.0f, uint32_t mask = 0) {
      const float y = ground(x, z) + lift;
      out.push_back({{x - w / 2, y, z - d / 2}, {x + w / 2, y + h, z + d / 2}, c, mask});
    };
    put(-28, -190, 14, 6, 10, {0.55f, 0.5f, 0.42f});
    put(22, -170, 9, 9, 16, {0.42f, 0.4f, 0.38f});
    put(4, -205, 9, 0.3f, 8, {0.5f, 0.45f, 0.4f}, 3.0f);
    for (int i = 0; i < 4; ++i) put(4 + (i & 1 ? 4.2f : -4.2f), -205 + (i & 2 ? 3.7f : -3.7f), 0.3f, 3.1f, 0.3f, {0.3f, 0.2f, 0.15f});
    put(-6, -120, 60, 3, 1, {0.6f, 0.6f, 0.58f});
    put(12, -232, 3, 1.4f, 6, {0.25f, 0.3f, 0.2f}, 0.0f, 0xcc000000u);  // (a vehicle)
    put(40, -90, 1, 14, 1, {0.3f, 0.3f, 0.3f});
    for (int i = 0; i < 12; ++i)  // (bushes, foliage in the mask)
      put(-60.0f + 11.0f * float(i), -140.0f + 7.0f * float((i * 5) % 7), 2.2f, 1.8f, 2.0f, {0.12f, 0.22f, 0.07f}, 0.0f, 0x000000ffu);
    return out;
  }();
  return all;
}

float raw_ground(float x, float z) {
  const float r = std::sqrt(x * x + z * z) / 330.0f;
  float h = 30.0f * (1.0f - smooth(0.55f, 1.25f, r)) - 8.0f * smooth(0.9f, 1.6f, r);
  h += 9.0f * std::sin(x * 0.021f + 1.0f) * std::cos(z * 0.017f) * (1.0f - smooth(0.7f, 1.1f, r));
  h += 1.3f * std::sin(x * 0.09f) * std::sin(z * 0.083f + 0.5f) * (1.0f - smooth(0.8f, 1.1f, r));
  h -= 22.0f * smooth(0.25f, 0.95f, r);
  return h;
}

struct Hit {
  float t = 1e9f;
  Vec normal, color;
  uint32_t mask = 0;
};

// The nearest thing along a ray.
Hit trace(Vec o, Vec d, float reach, bool sea) {
  Hit hit;
  hit.t = reach;
  bool found = false;
  for (const Box& b : boxes()) {
    float lo = 0.0f, hi = hit.t;
    int axis = 0;
    const float os[3] = {o.x, o.y, o.z}, ds[3] = {d.x, d.y, d.z};
    const float l[3] = {b.low.x, b.low.y, b.low.z}, h[3] = {b.high.x, b.high.y, b.high.z};
    bool miss = false;
    for (int a = 0; a < 3 && !miss; ++a) {
      if (std::fabs(ds[a]) < 1e-8f) {
        miss = os[a] < l[a] || os[a] > h[a];
        continue;
      }
      float t0 = (l[a] - os[a]) / ds[a], t1 = (h[a] - os[a]) / ds[a];
      if (t0 > t1) std::swap(t0, t1);
      if (t0 > lo) lo = t0, axis = a;
      hi = std::min(hi, t1);
      miss = lo > hi;
    }
    if (miss || lo <= 0.0f || lo >= hit.t) continue;
    hit.t = lo, hit.color = b.color, hit.mask = b.mask;
    hit.normal = {axis == 0 ? -std::copysign(1.0f, d.x) : 0.0f, axis == 1 ? -std::copysign(1.0f, d.y) : 0.0f,
                  axis == 2 ? -std::copysign(1.0f, d.z) : 0.0f};
    found = true;
  }
  if (sea && d.y < -1e-6f) {
    const float t = (kSea - o.y) / d.y;
    if (t > 0.0f && t < hit.t) hit.t = t, hit.color = {0.03f, 0.08f, 0.1f}, hit.normal = {0, 1, 0}, hit.mask = 0, found = true;
  }
  // The ground: marched, then halved.
  float t = 0.05f, last = 0.0f;
  while (t < hit.t) {
    const Vec p = o + d * t;
    const float over = p.y - ground(p.x, p.z);
    if (over < 0.0f) {
      float a = last, b = t;
      for (int i = 0; i < 24; ++i) {
        const float m = 0.5f * (a + b);
        const Vec q = o + d * m;
        (q.y < ground(q.x, q.z) ? b : a) = m;
      }
      hit.t = b;
      const Vec q = o + d * b;
      const float e = 0.5f;
      hit.normal = unit({ground(q.x - e, q.z) - ground(q.x + e, q.z), 2.0f * e, ground(q.x, q.z - e) - ground(q.x, q.z + e)});
      const float sand = 1.0f - smooth(1.0f, 3.5f, q.y);
      const float road = on_road(q.x, q.z) ? 1.0f : 0.0f;
      hit.color = Vec{0.13f, 0.2f, 0.07f} * (1.0f - sand) + Vec{0.5f, 0.44f, 0.32f} * sand;
      if (road > 0.0f) hit.color = {0.3f, 0.27f, 0.23f};
      hit.mask = road > 0.0f ? 0x0000ff00u : sand < 0.5f && std::sin(q.x * 0.35f) * std::sin(q.z * 0.31f) > 0.2f ? 0x00ff0000u : 0u;
      found = true;
      break;
    }
    if (p.y > 45.0f && d.y >= 0.0f) break;
    last = t;
    t += std::max({0.02f, over * 0.35f, t * 0.002f});
  }
  if (!found) hit.t = 1e9f;
  return hit;
}

void rows(uint32_t count, const std::function<void(uint32_t)>& each) {
  const uint32_t threads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
  std::vector<std::thread> pool;
  for (uint32_t i = 0; i < threads; ++i)
    pool.emplace_back([=, &each] {
      for (uint32_t y = i; y < count; y += threads) each(y);
    });
  for (std::thread& t : pool) t.join();
}

}  // namespace

const std::vector<float>& blocker_corners() {
  static const std::vector<float> made = [] {
    std::vector<float> out;
    constexpr int kFaces[6][4] = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
    for (const Box& b : boxes())
      for (const auto& face : kFaces)
        for (const int i : {0, 1, 2, 0, 2, 3}) {
          const int c = face[i];
          out.insert(out.end(), {c & 1 ? b.high.x : b.low.x, c & 2 ? b.high.y : b.low.y, c & 4 ? b.high.z : b.low.z, 1.0f});
        }
    return out;
  }();
  return made;
}

const std::vector<std::vector<uint8_t>>& road_map() {
  static const std::vector<std::vector<uint8_t>> made = [] {
    std::vector<std::vector<uint8_t>> out(1);
    const Terrain& t = terrain();
    out[0].resize(size_t(kRoadSize) * kRoadSize);
    for (uint32_t y = 0; y < kRoadSize; ++y)
      for (uint32_t x = 0; x < kRoadSize; ++x) {
        const float u = (float(x) + 0.5f) / float(kRoadSize), v = (float(y) + 0.5f) / float(kRoadSize);
        out[0][size_t(y) * kRoadSize + x] = on_road((u - t.uv[2]) / t.uv[0] * t.scale[0] + t.offset[0],
                                                    (v - t.uv[3]) / t.uv[1] * t.scale[2] + t.offset[2]) ? 255 : 0;
      }
    for (uint32_t n = kRoadSize / 2; n; n /= 2) {
      const std::vector<uint8_t>& from = out.back();
      std::vector<uint8_t> to(size_t(n) * n);
      for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) {
          const uint8_t* a = &from[size_t(y) * 2 * (n * 2) + x * 2];
          to[size_t(y) * n + x] = uint8_t((a[0] + a[1] + a[n * 2] + a[n * 2 + 1] + 2) / 4);
        }
      out.push_back(std::move(to));
    }
    return out;
  }();
  return made;
}

float ground(float x, float z) {
  // As the heightmap has it: straight between its texels, so the picture's ground is the terrain's to the texel.
  const Terrain& t = terrain();
  const float gx = std::clamp((x - t.offset[0]) / t.scale[0], 0.0f, float(kTerrainSize) - 1.001f);
  const float gz = std::clamp((z - t.offset[2]) / t.scale[2], 0.0f, float(kTerrainSize) - 1.001f);
  const uint32_t ix = uint32_t(gx), iz = uint32_t(gz);
  const float fx = gx - float(ix), fz = gz - float(iz);
  const float* h = &t.heights[size_t(iz) * kTerrainSize + ix];
  const float a = h[0] + (h[1] - h[0]) * fx, b = h[kTerrainSize] + (h[kTerrainSize + 1] - h[kTerrainSize]) * fx;
  return (a + (b - a) * fz) * t.scale[1] + t.offset[1];
}

const Terrain& terrain() {
  static const Terrain made = [] {
    Terrain t;
    t.heights.resize(size_t(kTerrainSize) * kTerrainSize);
    for (uint32_t z = 0; z < kTerrainSize; ++z)
      for (uint32_t x = 0; x < kTerrainSize; ++x)
        t.heights[size_t(z) * kTerrainSize + x] =
            (raw_ground(float(x) * t.scale[0] + t.offset[0], float(z) * t.scale[2] + t.offset[2]) - t.offset[1]) / t.scale[1];
    return t;
  }();
  return made;
}

void Camera::look(uint32_t width, uint32_t height) {
  const float y = yaw * kPi / 180.0f, p = pitch * kPi / 180.0f;
  const Vec f{std::sin(y) * std::cos(p), std::sin(p), std::cos(y) * std::cos(p)};
  const Vec r{std::cos(y), 0.0f, -std::sin(y)};
  const Vec u{-std::sin(y) * std::sin(p), std::cos(p), -std::cos(y) * std::sin(p)};
  const float sx = 1.0f / std::tan(fov * kPi / 360.0f), sy = sx * float(width) / float(height);
  const Vec row[3] = {r * sx, u * sy, f};
  const Vec back[3] = {r * (1.0f / sx), u * (1.0f / sy), f};  // (the axes are at right angles)
  for (int i = 0; i < 3; ++i) {
    forward[i][0] = row[i].x, forward[i][1] = row[i].y, forward[i][2] = row[i].z;
    inverse[0][i] = back[i].x, inverse[1][i] = back[i].y, inverse[2][i] = back[i].z;
    inverse_t[i] = -(row[i].x * eye[0] + row[i].y * eye[1] + row[i].z * eye[2]);
  }
}

uint16_t to_half(float value) {
  uint32_t bits;
  std::memcpy(&bits, &value, 4);
  const uint32_t sign = (bits >> 16) & 0x8000u;
  const float a = std::fabs(value);
  if (!(a < 65504.0f)) return uint16_t(sign | 0x7bffu);
  if (a < 6.103515625e-05f) return uint16_t(sign | uint32_t(std::lround(a * 16777216.0f)));
  std::memcpy(&bits, &a, 4);
  const uint32_t rounded = bits + 0x1000u - ((~(bits >> 13)) & 1u & uint32_t((bits & 0x1fffu) == 0x1000u ? 1u : 0u));
  return uint16_t(sign | ((rounded >> 13) - (112u << 10)));
}

std::vector<float> glass(const Camera& camera, uint32_t width, uint32_t height) {
  struct Pane {
    Vec middle, along;
    float half_width, low, high;
  };
  const float base = ground(4.0f, -206.0f);
  const Pane panes[] = {{{3.0f, base, -199.0f}, {1.0f, 0.0f, 0.0f}, 1.6f, 0.4f, 2.6f},
                        {{7.2f, base, -200.5f}, {0.34f, 0.0f, 0.94f}, 2.2f, 0.4f, 2.6f},
                        {{22.0f, base, -168.0f}, {1.0f, 0.0f, 0.0f}, 3.0f, 0.0f, 8.0f}};
  std::vector<float> out(size_t(width) * height);
  const Vec eye{camera.eye[0], camera.eye[1], camera.eye[2]};
  for (size_t i = 0; i < out.size(); ++i) {
    const float cx = (float(i % width) + 0.5f) / float(width) * camera.to_ndc[0] + camera.to_ndc[2];
    const float cy = (float(i / width) + 0.5f) / float(height) * camera.to_ndc[1] + camera.to_ndc[3];
    const Vec ray{camera.inverse[0][0] * cx + camera.inverse[0][1] * cy + camera.inverse[0][2],
                  camera.inverse[1][0] * cx + camera.inverse[1][1] * cy + camera.inverse[1][2],
                  camera.inverse[2][0] * cx + camera.inverse[2][1] * cy + camera.inverse[2][2]};
    for (const Pane& p : panes) {
      const Vec normal{p.along.z, 0.0f, -p.along.x};
      const float down = dot(ray, normal);
      if (std::fabs(down) < 1e-6f) continue;
      const float t = dot(p.middle + eye * -1.0f, normal) / down;
      const Vec at = eye + ray * t;
      if (t <= 0.05f || std::fabs(dot(at + p.middle * -1.0f, p.along)) > p.half_width) continue;
      if (at.y > base + p.low && at.y < base + p.high) out[i] = std::max(out[i], 0.1f / t);
    }
  }
  return out;
}

View render(const Camera& camera, uint32_t width, uint32_t height, bool weapon, bool sea) {
  View out;
  out.width = width, out.height = height;
  const size_t n = size_t(width) * height;
  out.color.resize(n * 4), out.depth.resize(n), out.world_depth.resize(n), out.mask.resize(n), out.finished.resize(n);
  terrain(), boxes();
  const Vec eye{camera.eye[0], camera.eye[1], camera.eye[2]};
  const Vec sun = unit({0.5f, 0.75f, -0.35f});
  rows(height, [&](uint32_t y) {
    for (uint32_t x = 0; x < width; ++x) {
      const float u = (float(x) + 0.5f) / float(width), v = (float(y) + 0.5f) / float(height);
      const float cx = u * camera.to_ndc[0] + camera.to_ndc[2], cy = v * camera.to_ndc[1] + camera.to_ndc[3];
      // The ray whose length along the view is 1.
      const Vec ray{camera.inverse[0][0] * cx + camera.inverse[0][1] * cy + camera.inverse[0][2],
                    camera.inverse[1][0] * cx + camera.inverse[1][1] * cy + camera.inverse[1][2],
                    camera.inverse[2][0] * cx + camera.inverse[2][1] * cy + camera.inverse[2][2]};
      const float length = std::sqrt(dot(ray, ray));
      const Hit hit = trace(eye, ray * (1.0f / length), 9000.0f, sea);
      const size_t i = size_t(y) * width + x;
      Vec c{0.35f, 0.5f, 0.75f};  // the game's own sky
      if (hit.t < 1e8f) {
        out.world_depth[i] = 0.1f / (hit.t / length);
        c = hit.color * (0.35f + 1.3f * std::max(dot(hit.normal, sun), 0.0f));
        out.mask[i] = hit.mask;
      }
      out.depth[i] = out.world_depth[i];
      if (weapon && u > 0.62f && v > 0.7f && u - v < 0.12f) {  // (the first person weapon, half a metre off)
        out.depth[i] = 0.1f / 0.5f;
        c = {0.08f, 0.08f, 0.09f};
      }
      const float texel[4] = {c.x, c.y, c.z, 1.0f};
      for (int k = 0; k < 4; ++k) out.color[i * 4 + k] = to_half(texel[k]);
      for (int k = 0; k < 4; ++k) {
        const float dark = k < 3 ? std::pow(texel[k] / 12.0f, 1.0f / 2.2f) : 1.0f;
        out.finished[i] |= uint32_t(std::lround(std::clamp(dark, 0.0f, 1.0f) * 255.0f)) << (8 * k);
      }
    }
  });
  return out;
}

Shadow shadow(const float to_light[3], const float middle[3]) {
  Shadow out;
  const Vec l = unit({to_light[0], to_light[1], to_light[2]});
  const Vec r = unit({l.z, 0.0f, -l.x}), u = unit({l.y * r.z - l.z * r.y, l.z * r.x - l.x * r.z, l.x * r.y - l.y * r.x});
  const Vec m{middle[0], middle[1], middle[2]};
  const float spans[3] = {40.0f, 160.0f, 640.0f};
  constexpr float kDepth = 800.0f;
  terrain(), boxes();
  for (int c = 0; c < 3; ++c) {
    const float s = spans[c];
    out.depth[c].resize(size_t(kShadowSize) * kShadowSize);
    // x and y less a half across the texture, y down; z 0 at the light's side to 1.
    const Vec rows_of[3] = {r * (1.0f / s), u * (-1.0f / s), l * (-1.0f / kDepth)};
    const float shift[3] = {-dot(rows_of[0], m), -dot(rows_of[1], m), 0.5f - dot(rows_of[2], m)};
    for (int row = 0; row < 3; ++row) {
      out.cascades[c][row][0] = rows_of[row].x, out.cascades[c][row][1] = rows_of[row].y;
      out.cascades[c][row][2] = rows_of[row].z, out.cascades[c][row][3] = shift[row];
    }
    rows(kShadowSize, [&](uint32_t y) {
      for (uint32_t x = 0; x < kShadowSize; ++x) {
        const float ax = (float(x) + 0.5f) / float(kShadowSize) - 0.5f, ay = (float(y) + 0.5f) / float(kShadowSize) - 0.5f;
        const Vec from = m + r * (ax * s) + u * (-ay * s) + l * (kDepth * 0.5f);
        const Hit hit = trace(from, l * -1.0f, kDepth, false);
        out.depth[c][size_t(y) * kShadowSize + x] = hit.t < 1e8f ? hit.t / kDepth : 1.0f;
      }
    });
  }
  return out;
}

}  // namespace weather_test
