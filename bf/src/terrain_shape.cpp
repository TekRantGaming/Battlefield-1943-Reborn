// Terrain shaping (terrain_shape.h).
#include "terrain_shape.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace bf1943::maps {

void ApplyHeightmap(std::vector<uint16_t>& h, int n, const Heightmap& hm) {
  if (hm.Empty() || n < 2 || h.size() != size_t(n) * n || hm.h->size() != size_t(hm.size) * hm.size) return;
  const std::vector<uint16_t>& g = *hm.h;
  const double blend = std::clamp(hm.blend, 0.0, 1.0);
  if (blend <= 0) return;
  const int s = hm.size;
  for (int z = 0; z < n; ++z) {
    const double fz = double(z) * (s - 1) / (n - 1);
    const int iz = std::min(int(fz), s - 2);
    const double tz = fz - iz;
    for (int x = 0; x < n; ++x) {
      const double fx = double(x) * (s - 1) / (n - 1);
      const int ix = std::min(int(fx), s - 2);
      const double tx = fx - ix;
      auto at = [&](int cx, int cz) { return double(g[size_t(cz) * s + cx]); };
      const double v = (at(ix, iz) * (1 - tx) + at(ix + 1, iz) * tx) * (1 - tz) +
                       (at(ix, iz + 1) * (1 - tx) + at(ix + 1, iz + 1) * tx) * tz;
      uint16_t& cell = h[size_t(z) * n + x];
      cell = uint16_t(std::clamp(std::lround(cell + (v - cell) * blend), 0L, 65535L));
    }
  }
}

void ApplyStrokes(std::vector<uint16_t>& h, int n, double x0, double z0, double x1, double z1, double y0, double y1,
                  const std::vector<Stroke>& strokes) {
  if (n < 2 || x1 <= x0 || z1 <= z0 || y1 <= y0) return;
  const double cx = (x1 - x0) / (n - 1), cz = (z1 - z0) / (n - 1), scale = (y1 - y0) / 65535.0;
  for (const Stroke& st : strokes) {
    // A number that is not one never reaches the cell bounds (map_file.cpp refuses such files; this holds anyway).
    if (!std::isfinite(st.radius) || !std::isfinite(st.amount) || !std::isfinite(st.pos[0]) ||
        !std::isfinite(st.pos[1]) || !std::isfinite(st.pos[2]) || std::fabs(st.pos[0]) > 1e6 || std::fabs(st.pos[2]) > 1e6)
      continue;
    const double r = std::clamp(st.radius, 1.0, 500.0);
    const int i0 = std::max(0, int((st.pos[0] - r - x0) / cx)), i1 = std::min(n - 1, int((st.pos[0] + r - x0) / cx) + 1);
    const int j0 = std::max(0, int((st.pos[2] - r - z0) / cz)), j1 = std::min(n - 1, int((st.pos[2] + r - z0) / cz) + 1);
    if (i0 > i1 || j0 > j1) continue;
    // The stroke works on a copy of its square (smooth reads the neighbours as they were).
    const int w = i1 - i0 + 1;
    std::vector<double> before(size_t(w) * (j1 - j0 + 1));
    for (int j = j0; j <= j1; ++j)
      for (int i = i0; i <= i1; ++i) before[size_t(j - j0) * w + (i - i0)] = y0 + h[size_t(j) * n + i] * scale;
    auto at = [&](int i, int j) {
      i = std::clamp(i, i0, i1), j = std::clamp(j, j0, j1);
      return before[size_t(j - j0) * w + (i - i0)];
    };
    // Hardness: the share of the radius at full strength before the soft edge (0: soft all the way, the first
    // brushes'); level keeps a flat top to 80% unless given one.
    const double hard = std::clamp(st.hardness > 0 ? st.hardness : st.shape == "level" ? 0.8 : 0.0, 0.0, 0.95);
    // Noise: value noise on a lattice a third of the radius across (at least 2 m), seeded by the stroke's place, the
    // same numbers on every PC (integer hashing, then plain arithmetic).
    const double lattice = std::max(2.0, r / 3.0);
    const uint32_t seed = uint32_t(std::lround(st.pos[0] * 10)) * 73856093u ^ uint32_t(std::lround(st.pos[2] * 10)) * 19349663u;
    auto lattice_value = [&](int64_t a, int64_t b) {
      uint32_t v = uint32_t(a) * 374761393u + uint32_t(b) * 668265263u + seed;
      v = (v ^ (v >> 13)) * 1274126177u;
      v ^= v >> 16;
      return double(v & 0xFFFFFF) / double(0xFFFFFF) * 2.0 - 1.0;
    };
    auto noise = [&](double x, double z) {
      const double fx = x / lattice, fz = z / lattice;
      const int64_t a = int64_t(std::floor(fx)), b = int64_t(std::floor(fz));
      double tx = fx - double(a), tz = fz - double(b);
      tx = tx * tx * (3 - 2 * tx), tz = tz * tz * (3 - 2 * tz);
      const double v00 = lattice_value(a, b), v10 = lattice_value(a + 1, b), v01 = lattice_value(a, b + 1),
                   v11 = lattice_value(a + 1, b + 1);
      return (v00 * (1 - tx) + v10 * tx) * (1 - tz) + (v01 * (1 - tx) + v11 * tx) * tz;
    };
    // A square brush measures its distance the long way (its corners reach as far as its sides' middles).
    auto dist = [&](double x, double z) {
      const double dx = std::fabs(x - st.pos[0]), dz = std::fabs(z - st.pos[2]);
      return st.square ? std::max(dx, dz) : std::hypot(dx, dz);
    };
    auto falloff = [&](double d) {
      const double t = hard > 0 ? std::clamp((d / r - hard) / (1.0 - hard), 0.0, 1.0) : d / r;
      return 0.5 * (1.0 + std::cos(3.14159265358979323846 * t));  // 1 at the middle, 0 at the edge
    };
    if (st.shape == "erode") {
      // Thermal erosion: wherever the ground between two neighbouring cells is steeper than a settling angle (33
      // degrees), most of half the excess slides down to the lower cell, scaled by the brush; amount 0 to 1 sets the
      // passes (4 to 80). Material moves, never appears: the brush's ground settles as rain and gravity would.
      const int hgt = j1 - j0 + 1, passes = 4 + int(std::lround(std::clamp(st.amount, 0.0, 1.0) * 76));
      const double talus = std::tan(33.0 * 3.14159265358979323846 / 180.0) * cx;
      std::vector<double> cur = before, weight(cur.size(), 0.0);
      for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
          const double d = dist(x0 + i * cx, z0 + j * cz);
          if (d < r) weight[size_t(j - j0) * w + (i - i0)] = falloff(d);
        }
      static const int kNb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
      for (int pass = 0; pass < passes; ++pass)
        for (int j = 0; j < hgt; ++j)
          for (int i = 0; i < w; ++i) {
            const size_t c = size_t(j) * w + i;
            if (weight[c] <= 0) continue;
            for (const auto& nb : kNb) {
              const int ni = i + nb[0], nj = j + nb[1];
              if (ni < 0 || nj < 0 || ni >= w || nj >= hgt) continue;
              const size_t o = size_t(nj) * w + ni;
              const double excess = cur[c] - cur[o] - talus;
              if (excess <= 0) continue;
              const double move = excess * 0.45 * std::min(weight[c], weight[o] > 0 ? weight[o] : weight[c]);
              cur[c] -= move, cur[o] += move;
            }
          }
      for (int j = j0; j <= j1; ++j)
        for (int i = i0; i <= i1; ++i) {
          const size_t c = size_t(j - j0) * w + (i - i0);
          if (weight[c] > 0 || cur[c] != before[c])
            h[size_t(j) * n + i] = uint16_t(std::clamp(std::lround((cur[c] - y0) / scale), 0L, 65535L));
        }
      continue;
    }
    for (int j = j0; j <= j1; ++j)
      for (int i = i0; i <= i1; ++i) {
        const double x = x0 + i * cx, z = z0 + j * cz, d = dist(x, z);
        if (d >= r) continue;
        const double f = falloff(d);
        double y = at(i, j);
        if (st.shape == "raise") y += st.amount * f;
        else if (st.shape == "lower") y -= st.amount * f;
        else if (st.shape == "flatten" || st.shape == "level") y += (st.pos[1] - y) * f * std::clamp(st.amount, 0.0, 1.0);
        else if (st.shape == "noise") y += st.amount * f * noise(x, z);
        else if (st.shape == "smooth") {
          double s = 0;
          for (int dj = -2; dj <= 2; ++dj)
            for (int di = -2; di <= 2; ++di) s += at(i + di, j + dj);
          y += (s / 25.0 - y) * f * std::clamp(st.amount, 0.0, 1.0);
        }
        h[size_t(j) * n + i] = uint16_t(std::clamp(std::lround((y - y0) / scale), 0L, 65535L));
      }
  }
}

// A heightfield file (Heightfield-000.res) ends with summaries the game draws the ground from (decoded 18 Nov 2026; the
// same on all four levels, counted from the file's end): last, the ground's coarse heights, levels of 2, 3, 5, 9, 17,
// 33, 65, 129 and 257 samples a side, smallest first, 2048 / (n - 1) m apart (big endian u16, the heights' scale);
// before them, a pyramid of patches' lowest and highest heights (big endian u16 pairs; levels of 1, 2, 4 ... 128
// patches a side, row major, the last level's patches 16 m; a parent holds its four children's lowest and highest).
// Shaping only the heights leaves both describing the old ground (the shaped ground drawn as spikes): the strokes'
// change goes into them too. False when the file does not end that way.
bool ShapeSummaries(std::vector<uint8_t>& b, const std::vector<uint16_t>& before, const std::vector<uint16_t>& after,
                    int side) {
  static constexpr int kCoarse[] = {2, 3, 5, 9, 17, 33, 65, 129, 257};
  constexpr int kPatchLevels = 8;
  size_t coarse_count = 0;
  for (int n : kCoarse) coarse_count += size_t(n) * n;
  const size_t patch_count = ((size_t(1) << (2 * kPatchLevels)) - 1) / 3;
  if (side != 2048 || b.size() < kHeightsAt + size_t(side) * side * 2 + coarse_count * 2 + patch_count * 4) return false;
  const size_t coarse_at = b.size() - coarse_count * 2, patches_at = coarse_at - patch_count * 4;
  auto get = [&](size_t at) { return int(b[at]) << 8 | b[at + 1]; };
  auto put = [&](size_t at, double v) {
    const int u = int(std::clamp(std::lround(v), 0L, 65535L));
    b[at] = uint8_t(u >> 8), b[at + 1] = uint8_t(u);
  };
  // The change in the heights' units, where it is.
  const size_t W = size_t(side);
  int r0 = side, r1 = -1, c0 = side, c1 = -1;
  for (int r = 0; r < side; ++r)
    for (int c = 0; c < side; ++c)
      if (after[r * W + c] != before[r * W + c]) r0 = std::min(r0, r), r1 = std::max(r1, r), c0 = std::min(c0, c), c1 = std::max(c1, c);
  if (r1 < 0) return true;
  auto change = [&](int r, int c) { return int(after[r * W + c]) - int(before[r * W + c]); };
  // Sums of the change over boxes (a summed area table of the changed square).
  const int H = r1 - r0 + 1, Wd = c1 - c0 + 1;
  std::vector<int64_t> sat(size_t(H + 1) * (Wd + 1), 0);
  for (int r = 0; r < H; ++r)
    for (int c = 0; c < Wd; ++c)
      sat[size_t(r + 1) * (Wd + 1) + c + 1] = change(r0 + r, c0 + c) + sat[size_t(r) * (Wd + 1) + c + 1] +
                                               sat[size_t(r + 1) * (Wd + 1) + c] - sat[size_t(r) * (Wd + 1) + c];
  auto box_sum = [&](int ra, int rb, int ca, int cb) -> int64_t {  // inclusive, in the heightfield's cells
    ra = std::max(ra, r0) - r0, rb = std::min(rb, r1) - r0, ca = std::max(ca, c0) - c0, cb = std::min(cb, c1) - c0;
    if (ra > rb || ca > cb) return 0;
    return sat[size_t(rb + 1) * (Wd + 1) + cb + 1] - sat[size_t(ra) * (Wd + 1) + cb + 1] -
           sat[size_t(rb + 1) * (Wd + 1) + ca] + sat[size_t(ra) * (Wd + 1) + ca];
  };
  // The coarse heights: each sample moves by the change's mean over its own square.
  size_t at = coarse_at;
  for (int n : kCoarse) {
    const int step = side / (n - 1), half = step / 2;
    for (int j = 0; j < n; ++j)
      for (int i = 0; i < n; ++i, at += 2) {
        const int ra = std::max(0, j * step - half), rb = std::min(side - 1, j * step + half);
        const int ca = std::max(0, i * step - half), cb = std::min(side - 1, i * step + half);
        if (rb < r0 || ra > r1 || cb < c0 || ca > c1) continue;
        const double mean = double(box_sum(ra, rb, ca, cb)) / (double(rb - ra + 1) * (cb - ca + 1));
        if (mean != 0) put(at, get(at) + mean);
      }
  }
  // The patches: the smallest level's lowest and highest move by the change's lowest and highest over the patch (and
  // its edge's neighbours); each level above holds its children's again.
  const int cells = side >> (kPatchLevels - 1);
  const size_t last_level = (patch_count - (size_t(1) << (2 * (kPatchLevels - 1))));
  const int pn = 1 << (kPatchLevels - 1);
  for (int pj = 0; pj < pn; ++pj)
    for (int pi = 0; pi < pn; ++pi) {
      const int ra = std::max(0, pj * cells - 1), rb = std::min(side - 1, pj * cells + cells);
      const int ca = std::max(0, pi * cells - 1), cb = std::min(side - 1, pi * cells + cells);
      if (rb < r0 || ra > r1 || cb < c0 || ca > c1) continue;
      int lo = 0, hi = 0;
      for (int r = std::max(ra, r0); r <= std::min(rb, r1); ++r)
        for (int c = std::max(ca, c0); c <= std::min(cb, c1); ++c) lo = std::min(lo, change(r, c)), hi = std::max(hi, change(r, c));
      if (lo == 0 && hi == 0) continue;
      const size_t p = patches_at + (last_level + size_t(pj) * pn + pi) * 4;
      put(p, get(p) + lo), put(p + 2, get(p + 2) + hi);
    }
  for (int k = kPatchLevels - 2; k >= 0; --k) {
    const int n = 1 << k;
    const size_t level = ((size_t(1) << (2 * k)) - 1) / 3, child = ((size_t(1) << (2 * (k + 1))) - 1) / 3;
    for (int j = 0; j < n; ++j)
      for (int i = 0; i < n; ++i) {
        int lo = 65535, hi = 0;
        for (int dj = 0; dj < 2; ++dj)
          for (int di = 0; di < 2; ++di) {
            const size_t c = patches_at + (child + size_t(2 * j + dj) * (2 * n) + (2 * i + di)) * 4;
            lo = std::min(lo, get(c)), hi = std::max(hi, get(c + 2));
          }
        const size_t p = patches_at + (level + size_t(j) * n + i) * 4;
        put(p, lo), put(p + 2, hi);
      }
  }
  return true;
}

}  // namespace bf1943::maps
