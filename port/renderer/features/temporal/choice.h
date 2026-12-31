// The temporal upscaler that is asked for: the words of Reborn's setting native_x_renderer_antialiasing, "fsr_quality"
// or "dlaa". Also for the start of the program, which draws the world at a smaller scale for it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace bf::render::features::temporal {

enum class Maker : uint8_t { kNone, kFsr, kXess, kDlss };

struct Choice {
  Maker maker = Maker::kNone;
  int generation = 3;  // of FSR: 3 for 3.1, 4
  float ratio = 1.0f;  // the output's size to the view's, on an axis
  explicit operator bool() const { return maker != Maker::kNone; }
  bool operator==(const Choice&) const = default;
  bool same_upscaler(const Choice& other) const {
    return maker == other.maker && (maker != Maker::kFsr || generation == other.generation);
  }
  // How much sharper the world's textures are taken than for the view's size: AMD's rule, which NVIDIA and Intel share
  // but for a constant.
  float lod_bias() const { return -std::log2(ratio) - 1.0f; }
  // The length of the jitter's row (AMD: 8 for each pixel of the output in one of the view).
  uint32_t phases() const { return std::max(8u, uint32_t(std::ceil(8.0f * ratio * ratio))); }
};

inline Choice choice_of(const std::string& words) {
  struct Mode {
    const char* name;
    float amd, intel;  // NVIDIA's are AMD's
  };
  static constexpr Mode kModes[] = {{"native", 1.0f, 1.0f},           {"ultra_quality_plus", 1.3f, 1.3f},
                                    {"ultra_quality", 1.5f, 1.5f},    {"quality", 1.5f, 1.7f},
                                    {"balanced", 1.7f, 2.0f},         {"performance", 2.0f, 2.3f},
                                    {"ultra_performance", 3.0f, 3.0f}};
  Choice c;
  if (words == "dlaa") {
    c.maker = Maker::kDlss;
    return c;
  }
  const size_t cut = words.find('_');
  if (cut == std::string::npos) return c;
  const std::string maker = words.substr(0, cut), mode = words.substr(cut + 1);
  Choice named;
  named.maker = maker == "fsr" || maker == "fsr4" ? Maker::kFsr
                : maker == "xess"                 ? Maker::kXess
                : maker == "dlss"                 ? Maker::kDlss
                                                  : Maker::kNone;
  if (!named) return c;
  named.generation = maker == "fsr4" ? 4 : 3;
  for (const Mode& m : kModes) {
    if (mode != m.name) continue;
    named.ratio = named.maker == Maker::kXess ? m.intel : m.amd;
    return named;
  }
  return c;
}

// The setting, or for a test BF_TEMPORAL, with the same words.
inline Choice wanted_choice(const std::string& setting) {
  const char* const test = std::getenv("BF_TEMPORAL");
  return choice_of(test && *test ? std::string(test) : setting);
}

}  // namespace bf::render::features::temporal
