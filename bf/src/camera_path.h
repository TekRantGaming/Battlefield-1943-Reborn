// Camera paths for scripted views (the benchmark, benchmark.cpp; tools/bench's free camera, bench_freecam.cpp): a small
// vector type, the game's camera matrix written from a place and a point looked at, and a closed centripetal
// Catmull-Rom spline sampled by distance, so a path flies at a steady speed through its points.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace bf1943::camera_path {

constexpr float kPi = 3.14159265f;

struct V3 {
  float x = 0, y = 0, z = 0;
};
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float Length(V3 a) { return std::sqrt(Dot(a, a)); }
inline V3 Norm(V3 a) {
  const float l = Length(a);
  return l > 1e-6f ? a * (1.f / l) : V3{0, 0, 1};
}
inline V3 Lerp(V3 a, V3 b, float t) { return a + (b - a) * t; }
// Smooth in and out: 0 to 1 with no jerk at either end.
inline float Ease(float t) {
  t = std::clamp(t, 0.f, 1.f);
  return t * t * (3.f - 2.f * t);
}

// Guest memory (big endian).
inline uint32_t Load32(const uint8_t* base, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, base + at, 4);
  return __builtin_bswap32(v);
}
inline float LoadF(const uint8_t* base, uint32_t at) {
  const uint32_t v = Load32(base, at);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void StoreF(uint8_t* base, uint32_t at, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(base + at, &v, 4);
}
inline V3 LoadV(const uint8_t* base, uint32_t at) { return {LoadF(base, at), LoadF(base, at + 4), LoadF(base, at + 8)}; }
inline void StoreRow(uint8_t* base, uint32_t at, V3 v, float w) {
  StoreF(base, at, v.x), StoreF(base, at + 4, v.y), StoreF(base, at + 8, v.z), StoreF(base, at + 12, w);
}

// The game's free camera's matrix (client +0xA4's camera, at +0x10: rows right, up, forward, place; it looks along
// minus forward), from where it is and what it looks at. `handed`: +1 when right = up x forward (the soldier's
// matrices), -1 the other way.
inline void WriteCamera(uint8_t* base, uint32_t camera, V3 place, V3 look, float handed) {
  const V3 forward = Norm(place - look);
  const V3 right = Norm(Cross(V3{0, 1, 0}, forward) * handed);
  const V3 up = Norm(Cross(forward, right) * handed);
  StoreRow(base, camera + 0x10, right, 0);
  StoreRow(base, camera + 0x20, up, 0);
  StoreRow(base, camera + 0x30, forward, 0);
  StoreRow(base, camera + 0x40, place, 1);
}

// A closed centripetal Catmull-Rom spline through the points, sampled into a polyline with the distance along it.
struct Spline {
  std::vector<V3> at;
  std::vector<float> dist;  // from the start, at each sample; the last is the whole length (back at the start)
  void Build(const std::vector<V3>& p) {
    at.clear(), dist.clear();
    const size_t n = p.size();
    if (n < 3) return;
    constexpr int kSteps = 200;
    for (size_t i = 0; i < n; ++i) {
      const V3 p0 = p[(i + n - 1) % n], p1 = p[i], p2 = p[(i + 1) % n], p3 = p[(i + 2) % n];
      auto knot = [](float t, V3 a, V3 b) { return t + std::sqrt(std::sqrt(Dot(b - a, b - a))) + 1e-3f; };
      const float t0 = 0, t1 = knot(t0, p0, p1), t2 = knot(t1, p1, p2), t3 = knot(t2, p2, p3);
      for (int s = 0; s < kSteps; ++s) {
        const float t = t1 + (t2 - t1) * s / kSteps;
        const V3 a1 = p0 * ((t1 - t) / (t1 - t0)) + p1 * ((t - t0) / (t1 - t0));
        const V3 a2 = p1 * ((t2 - t) / (t2 - t1)) + p2 * ((t - t1) / (t2 - t1));
        const V3 a3 = p2 * ((t3 - t) / (t3 - t2)) + p3 * ((t - t2) / (t3 - t2));
        const V3 b1 = a1 * ((t2 - t) / (t2 - t0)) + a2 * ((t - t0) / (t2 - t0));
        const V3 b2 = a2 * ((t3 - t) / (t3 - t1)) + a3 * ((t - t1) / (t3 - t1));
        at.push_back(b1 * ((t2 - t) / (t2 - t1)) + b2 * ((t - t1) / (t2 - t1)));
      }
    }
    at.push_back(at.front());
    dist.assign(at.size(), 0);
    for (size_t i = 1; i < at.size(); ++i) dist[i] = dist[i - 1] + camera_path::Length(at[i] - at[i - 1]);
  }
  float Length() const { return dist.empty() ? 0 : dist.back(); }
  V3 At(float s) const {
    const float len = Length();
    if (len <= 0) return {};
    s = std::fmod(s, len);
    if (s < 0) s += len;
    const size_t i = size_t(std::upper_bound(dist.begin(), dist.end(), s) - dist.begin());
    const size_t a = i == 0 ? 0 : i - 1, b = std::min(i, at.size() - 1);
    const float span = dist[b] - dist[a];
    return span > 0 ? at[a] + (at[b] - at[a]) * ((s - dist[a]) / span) : at[a];
  }
};

}  // namespace bf1943::camera_path
