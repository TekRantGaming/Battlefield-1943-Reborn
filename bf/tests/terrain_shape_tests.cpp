// Terrain shaping (terrain_shape.h): the strokes' shapes on a heightfield, and a heightfield file's coarse heights and
// patch bounds following a change (as the game's files hold them, counted from the file's end).
// Build (no game, no SDK):
//   clang++ -std=c++20 -O1 -I bf/src bf/tests/terrain_shape_tests.cpp bf/src/terrain_shape.cpp -o terrain_shape_tests
#include "terrain_shape.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace bf1943::maps;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) std::printf("FAIL %s\n", what), ++failures;
}
constexpr double kY0 = 0, kY1 = 1000, kScale = (kY1 - kY0) / 65535.0;
double Metres(uint16_t v) { return kY0 + v * kScale; }

Stroke S(const char* shape, double x, double y, double z, double r, double a) {
  Stroke s;
  s.shape = shape, s.pos = {x, y, z}, s.radius = r, s.amount = a;
  return s;
}
}  // namespace

int main() {
  // A 256 x 256 field a metre a cell (0..255 m), flat at 200 m.
  const int n = 256;
  const uint16_t flat = uint16_t(std::lround(200 / kScale));
  auto field = [&] { return std::vector<uint16_t>(size_t(n) * n, flat); };
  auto at = [&](const std::vector<uint16_t>& h, int x, int z) { return Metres(h[size_t(z) * n + x]); };

  {  // erode: a 20 m cliff (a step) settles into a slope, no ground made or lost, nothing outside the brush moved
    auto h = field();
    for (int z = 0; z < n; ++z)
      for (int x = 128; x < n; ++x) h[size_t(z) * n + x] = uint16_t(std::lround(220 / kScale));
    const auto before = h;
    double sum0 = 0, sum1 = 0;
    for (size_t i = 0; i < h.size(); ++i) sum0 += Metres(h[i]);
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("erode", 128, 0, 128, 30, 1)});
    for (size_t i = 0; i < h.size(); ++i) sum1 += Metres(h[i]);
    const double step0 = at(before, 128, 128) - at(before, 127, 128), step1 = at(h, 128, 128) - at(h, 127, 128);
    Check(step0 > 19 && step1 < 12, "erode: the cliff's step gentler");
    Check(at(h, 125, 128) > 200.5 && at(h, 131, 128) < 219.5, "erode: the low side raised, the high side lowered");
    Check(std::abs(sum1 - sum0) < 2.0, "erode: no ground made or lost");
    Check(h[size_t(128) * n + 170] == before[size_t(128) * n + 170] && h[size_t(128) * n + 90] == before[size_t(128) * n + 90],
          "erode: outside the brush unchanged");
  }
  {  // a square brush reaches its corners; a round one does not
    auto h = field(), r = field();
    Stroke sq = S("raise", 128, 0, 128, 20, 10);
    sq.square = true, sq.hardness = 0.9;
    Stroke rd = sq;
    rd.square = false;
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {sq});
    ApplyStrokes(r, n, 0, 0, n - 1, n - 1, kY0, kY1, {rd});
    Check(at(h, 128 + 16, 128 + 16) > 209, "square: its corner raised");
    Check(at(r, 128 + 16, 128 + 16) < 200.1, "round: that corner (22.6 m out) left");
    Check(at(h, 128 + 25, 128) < 200.1, "square: beyond its side left");
  }
  {  // raise: the middle up by the amount, the edge and beyond untouched, falling away from the middle
    auto h = field();
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("raise", 128, 0, 128, 20, 10)});
    Check(std::abs(at(h, 128, 128) - 210) < 0.05, "raise: the middle 10 m up");
    Check(std::abs(at(h, 128 + 20, 128) - 200) < 0.05 && std::abs(at(h, 128, 128 + 25) - 200) < 0.05, "raise: the edge as it was");
    Check(at(h, 128 + 5, 128) > at(h, 128 + 10, 128) && at(h, 128 + 10, 128) > at(h, 128 + 15, 128), "raise: falling away");
    Check(std::abs(at(h, 128 + 7, 128) - at(h, 128 - 7, 128)) < 0.05 && std::abs(at(h, 128, 128 + 7) - at(h, 128 + 7, 128)) < 0.05,
          "raise: round");
  }
  {  // lower: the same down
    auto h = field();
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("lower", 100, 0, 100, 10, 4)});
    Check(std::abs(at(h, 100, 100) - 196) < 0.05, "lower: the middle 4 m down");
  }
  {  // flatten: towards the stroke's height (all the way at the middle with strength 1)
    auto h = field();
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("raise", 128, 0, 128, 30, 12), S("flatten", 128, 205, 128, 12, 1)});
    Check(std::abs(at(h, 128, 128) - 205) < 0.05, "flatten: the middle at the stroke's height");
  }
  {  // level: a flat pad at the stroke's height out to most of its radius, then a ramp back to the ground
    auto h = field();
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("level", 128, 206, 128, 20, 1)});
    Check(std::abs(at(h, 128, 128) - 206) < 0.05 && std::abs(at(h, 128 + 15, 128) - 206) < 0.05, "level: flat to 15 of 20 m");
    Check(at(h, 128 + 18, 128) < 205.9 && at(h, 128 + 18, 128) > 200.1, "level: a ramp at its edge");
    Check(std::abs(at(h, 128 + 21, 128) - 200) < 0.05, "level: beyond as it was");
  }
  {  // hardness: a raise at full strength out to half its radius
    auto h = field();
    Stroke s = S("raise", 128, 0, 128, 20, 10);
    s.hardness = 0.5;
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {s});
    Check(std::abs(at(h, 128 + 9, 128) - 210) < 0.05, "hardness: full strength within half the radius");
    Check(std::abs(at(h, 128 + 20, 128) - 200) < 0.05, "hardness: the edge as it was");
  }
  {  // noise: up and down within its height, the same for the same stroke, the edge untouched
    auto h1 = field(), h2 = field();
    ApplyStrokes(h1, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("noise", 128, 0, 128, 40, 3)});
    ApplyStrokes(h2, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("noise", 128, 0, 128, 40, 3)});
    double lo = 1e9, hi = -1e9;
    for (int z = 100; z < 156; ++z)
      for (int x = 100; x < 156; ++x) lo = std::min(lo, at(h1, x, z)), hi = std::max(hi, at(h1, x, z));
    Check(h1 == h2, "noise: the same bytes every time");
    Check(lo < 199.5 && hi > 200.5 && lo > 196.9 && hi < 203.1, "noise: up and down within its height");
    Check(std::abs(at(h1, 128 + 41, 128) - 200) < 0.05, "noise: beyond its radius as it was");
  }
  {  // smooth: a spike pulled towards its neighbours
    auto h = field();
    h[size_t(50) * n + 50] = uint16_t(std::lround(240 / kScale));
    const double before = at(h, 50, 50);
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("smooth", 50, 0, 50, 6, 1)});
    Check(at(h, 50, 50) < before - 30, "smooth: the spike far lower");
  }
  {  // strokes in order, and nothing outside the field
    auto h = field();
    ApplyStrokes(h, n, 0, 0, n - 1, n - 1, kY0, kY1, {S("raise", 0, 0, 0, 10, 5), S("raise", 0, 0, 0, 10, 5)});
    Check(std::abs(at(h, 0, 0) - 210) < 0.05, "two raises at a corner add up");
  }

  // A heightfield file as the game's: 49 bytes, 2048 x 2048 heights, then (from the end) the patch pyramid of 21845
  // (min, max) pairs and the coarse heights of 2, 3, 5 ... 257 a side.
  const int side = 2048;
  size_t coarse = 0;
  for (int c : {2, 3, 5, 9, 17, 33, 65, 129, 257}) coarse += size_t(c) * c;
  const size_t patches = 21845;
  std::vector<uint8_t> b(kHeightsAt + size_t(side) * side * 2 + patches * 4 + coarse * 2, 0);
  const size_t coarse_at = b.size() - coarse * 2, patches_at = coarse_at - patches * 4;
  auto put = [&](size_t at, uint16_t v) { b[at] = uint8_t(v >> 8), b[at + 1] = uint8_t(v); };
  auto get = [&](size_t at) { return uint16_t(b[at] << 8 | b[at + 1]); };
  std::vector<uint16_t> before(size_t(side) * side, flat);
  for (size_t i = 0; i < before.size(); ++i) SetHeightAt(b, i, flat);
  for (size_t i = 0; i < patches; ++i) put(patches_at + i * 4, flat), put(patches_at + i * 4 + 2, flat);
  for (size_t i = 0; i < coarse; ++i) put(coarse_at + i * 2, flat);
  // A 12 m raise 25 m round at x = z = 1024 (cell 1024; the box 0..2047 m).
  std::vector<uint16_t> after = before;
  ApplyStrokes(after, side, 0, 0, side - 1, side - 1, kY0, kY1, {S("raise", 1024, 0, 1024, 25, 12)});
  for (size_t i = 0; i < after.size(); ++i) SetHeightAt(b, i, after[i]);
  Check(ShapeSummaries(b, before, after, side), "summaries: the file's tail found");
  // The smallest patches (128 a side, 16 cells): the one with the hill's middle has its highest 12 m up.
  const size_t last = patches - 16384;
  const size_t mid = patches_at + (last + size_t(1024 / 16) * 128 + 1024 / 16) * 4;
  Check(std::abs(Metres(get(mid + 2)) - 212) < 0.1 && get(mid) == flat, "patches: the middle's highest up, its lowest not");
  const size_t far = patches_at + (last + 5 * 128 + 5) * 4;
  Check(get(far) == flat && get(far + 2) == flat, "patches: a far one as it was");
  Check(std::abs(Metres(get(patches_at + 2)) - 212) < 0.1, "patches: the whole map's highest follows");
  // The coarse heights' finest level (257 a side, 8 m apart): the sample on the middle up by its square's mean.
  const size_t fine = coarse_at + (coarse - size_t(257) * 257) * 2;
  const double c_mid = Metres(get(fine + (size_t(128) * 257 + 128) * 2));
  Check(c_mid > 210 && c_mid < 212, "coarse: the middle sample up by about its square's mean");
  Check(get(fine + (size_t(10) * 257 + 10) * 2) == flat, "coarse: a far sample as it was");
  // A file that does not end as the game's: refused.
  std::vector<uint8_t> small(kHeightsAt + size_t(side) * side * 2, 0);
  Check(!ShapeSummaries(small, before, after, side), "summaries: a short file refused");

  // An imported heightmap: a 2 x 2 grid of 100 m and 300 m (west and east) over the flat 200 m field.
  {
    Heightmap hm;
    const uint16_t lo = uint16_t(std::lround(100 / kScale)), hi = uint16_t(std::lround(300 / kScale));
    hm.size = 2, hm.blend = 1, hm.h = std::make_shared<std::vector<uint16_t>>(std::vector<uint16_t>{lo, hi, lo, hi});
    auto h = field();
    ApplyHeightmap(h, n, hm);
    Check(std::abs(at(h, 0, 0) - 100) < 0.05 && std::abs(at(h, n - 1, 100) - 300) < 0.05, "heightmap: its corners");
    Check(std::abs(at(h, (n - 1) / 2, 50) - (100 + 200.0 * ((n - 1) / 2) / (n - 1))) < 0.1, "heightmap: between its cells");
    hm.blend = 0.5;
    h = field();
    ApplyHeightmap(h, n, hm);
    Check(std::abs(at(h, 0, 0) - 150) < 0.05, "heightmap: blend half way");
    hm.blend = 0;
    h = field();
    ApplyHeightmap(h, n, hm);
    Check(h == field(), "heightmap: blend 0 leaves the ground");
  }

  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
