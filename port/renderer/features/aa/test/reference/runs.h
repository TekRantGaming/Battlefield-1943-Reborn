// The picture and the methods of the comparison with NativeXRenderer's own antialiasing (run.py --reference), for our
// program (test_aa.cpp) and for theirs (reference.cpp).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace aa_reference {

constexpr uint32_t kWidth = 3200, kHeight = 1800, kFrames = 200;
// The menu's names, and which of them are timed.
constexpr const char* kMethods[] = {"fxaa",     "smaa_low",    "smaa_medium", "smaa_high", "smaa_ultra",
                                    "cmaa_low", "cmaa_medium", "cmaa",        "cmaa_ultra"};
constexpr bool timed(int method) { return method == 0 || method == 3 || method == 7; }

// A value from 0 to 1 as a half float.
inline uint64_t half(float v) {
  int exponent = 0;
  const float fraction = std::frexp(v, &exponent);  // 0.5 to 1
  if (exponent < -13) return 0;
  return uint64_t(uint32_t(exponent + 14) << 10) + uint64_t(std::lround((fraction * 2.0f - 1.0f) * 1024.0f));
}

// Curved shapes with hard edges, as leaves against the sky have them, over the part `share` of the picture; the rest is
// a smooth slope. RGBA16F as the game's scene is, rows top first.
inline std::vector<uint64_t> picture(float share) {
  std::vector<uint64_t> out(size_t(kWidth) * kHeight);
  for (uint32_t y = 0; y < kHeight; ++y) {
    for (uint32_t x = 0; x < kWidth; ++x) {
      const float a =
          std::sin(x * 0.31f + y * 0.07f) + std::sin(x * 0.053f - y * 0.23f) + std::sin(x * 0.11f + y * 0.17f);
      const bool leaf = x < uint32_t(share * kWidth) && a > 0.4f;
      const float r = leaf ? 0.16f : 0.35f + 0.24f * x / kWidth, g = leaf ? 0.27f : 0.55f + 0.16f * y / kHeight;
      out[size_t(y) * kWidth + x] = half(r) | half(g) << 16 | half(leaf ? 0.1f : 0.78f) << 32 | half(1.0f) << 48;
    }
  }
  return out;
}

struct Picture {
  std::string name;
  std::vector<uint64_t> texels;
};
// FOLDER/picture.bin (run.py --picture) alone when it is there: a real one of the game.
inline std::vector<Picture> pictures(const std::string& folder) {
  Picture real{"real", std::vector<uint64_t>(size_t(kWidth) * kHeight)};
  std::ifstream in(folder + "/picture.bin", std::ios::binary);
  if (in.read(reinterpret_cast<char*>(real.texels.data()), std::streamsize(real.texels.size() * 8))) return {real};
  return {{"few", picture(0.1f)}, {"many", picture(0.5f)}};
}

// The time that other programs' work did not get into: the lower tenth.
inline double undisturbed(std::vector<double> ms) {
  if (ms.empty()) return 0.0;
  std::sort(ms.begin(), ms.end());
  return ms[ms.size() / 10];
}

}  // namespace aa_reference
