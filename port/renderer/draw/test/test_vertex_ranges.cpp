// The test of the vertex ranges (task T-0041, item 4): src/vertex_ranges.cpp against its reference, the vertex part of
// NativeXRenderer's DrawInternal on the SDK's own RegisterFile and xe_gpu_vertex_fetch_t (nxr_vertex_ranges.cc).
//
// Random fetch registers: most constants of type kVertex, some of the three other types; addresses anywhere, often
// near the end of the 512 MiB of guest memory or above it; sizes of 0, small, or up to the 24 bit field. Random
// bitmaps of the vertex fetch constants a shader reads: none, one, a few, many, all. Each with allow_invalid off and
// on. Compared: dropped, the first invalid constant, the ranges in order, and the refused count. Also, for every
// constant, our words against GetVertexFetch's and our fields against its bit fields.
//
// Usage: test_vertex_ranges [--seed N] [--rounds N]
#include "../src/vertex_ranges.h"
#include "reference_vertex_ranges.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 30) std::printf("FAIL %s\n", what.c_str());
  }
  return ok;
}

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull ^ 0xD1B54A32D192ED03ull) { next(); }
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
};

void random_constant(Rng& rng, uint32_t& word0, uint32_t& word1) {
  const uint32_t type = rng.below(8) ? 3 : rng.below(3);
  uint32_t address;  // in bytes
  switch (rng.below(5)) {
    case 0: address = uint32_t(rng.next()); break;                                // anywhere in 32 bits
    case 1: address = kGuestMemoryBytes - rng.below(1u << 16); break;             // near the end
    case 2: address = kGuestMemoryBytes + rng.below(1u << 16) - (1u << 15); break;  // around the end
    default: address = rng.below(kGuestMemoryBytes); break;
  }
  uint32_t size;  // in dwords
  switch (rng.below(5)) {
    case 0: size = 0; break;
    case 1: size = rng.below(1u << 24); break;
    case 2: size = (1u << 24) - 1 - rng.below(4); break;
    default: size = rng.below(1u << 14); break;
  }
  word0 = type | (address & ~3u);
  word1 = rng.below(4) | (size << 2) | (uint32_t(rng.below(64)) << 26);
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t seed = 1, rounds = 100000;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
  }
  Rng rng(seed);
  uint32_t fetch[32][6];
  uint64_t dropped = 0, ranges = 0, refused = 0, empty = 0;
  for (uint32_t round = 0; round < rounds; ++round) {
    for (uint32_t k = 0; k < 96; ++k) {
      uint32_t w0, w1;
      random_constant(rng, w0, w1);
      fetch[k / 3][(k % 3) * 2] = w0;
      fetch[k / 3][(k % 3) * 2 + 1] = w1;
    }
    if (round < 64) {
      // The fields of every constant against the SDK's.
      for (uint32_t k = 0; k < 96; ++k) {
        uint32_t ours[2], theirs[2], type, address, size;
        vertex_fetch_words(fetch, k, ours[0], ours[1]);
        ref::vertex_fetch(&fetch[0][0], k, theirs, type, address, size);
        expect(ours[0] == theirs[0] && ours[1] == theirs[1] && (ours[0] & 3) == type && (ours[0] >> 2) == address &&
                   ((ours[1] >> 2) & 0xFFFFFF) == size,
               "the words of constant " + std::to_string(k));
      }
    }
    bf_shaders::ShaderAnalysis analysis;
    const uint32_t pick = rng.below(6);
    for (uint32_t i = 0; i < 3; ++i) {
      uint32_t bits = 0;
      switch (pick) {
        case 0: bits = 0; break;
        case 1: bits = i == rng.below(3) ? 1u << rng.below(32) : 0; break;
        case 2: bits = uint32_t(rng.next() & rng.next() & rng.next()); break;
        case 3: bits = uint32_t(rng.next()); break;
        case 4: bits = 0xFFFFFFFFu; break;
        default: bits = uint32_t(rng.next() & rng.next()); break;
      }
      analysis.vertex_fetch_bitmap[i] = bits;
    }
    // Often every used constant a vertex fetch, so that the ranges are reached.
    if (rng.below(2)) {
      for (uint32_t k = 0; k < 96; ++k) {
        if ((analysis.vertex_fetch_bitmap[k / 32] >> (k % 32)) & 1) fetch[k / 3][(k % 3) * 2] |= 3;
      }
    }
    for (uint32_t allow = 0; allow < 2; ++allow) {
      VertexRanges ours;
      ref::VertexRanges theirs;
      const bool ours_ok = vertex_ranges(analysis, fetch, allow != 0, ours);
      const bool theirs_ok = ref::vertex_ranges(analysis.vertex_fetch_bitmap, &fetch[0][0], allow != 0, theirs);
      const std::string what = "seed " + std::to_string(seed) + " round " + std::to_string(round) +
                               (allow ? " (invalid allowed)" : "");
      expect(ours_ok == theirs_ok && ours.dropped == theirs.dropped, what + ": dropped");
      if (ours.dropped) {
        expect(ours.invalid_constant == theirs.invalid_constant, what + ": the invalid constant");
        ++dropped;
        continue;
      }
      bool same = ours.ranges.size() * 2 == theirs.ranges.size() && ours.refused == theirs.refused;
      for (size_t r = 0; same && r < ours.ranges.size(); ++r) {
        same = ours.ranges[r].start == theirs.ranges[2 * r] && ours.ranges[r].length == theirs.ranges[2 * r + 1];
      }
      expect(same, what + ": the ranges");
      ranges += ours.ranges.size();
      refused += ours.refused;
      empty += ours.ranges.empty();
    }
  }
  std::printf("seed %u: %u rounds, %llu draws dropped, %llu ranges, %llu refused, %llu draws without a range\n", seed,
              rounds, (unsigned long long)dropped, (unsigned long long)ranges, (unsigned long long)refused,
              (unsigned long long)empty);
  std::printf("test_vertex_ranges: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
