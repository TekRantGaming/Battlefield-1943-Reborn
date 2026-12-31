// SPDX-License-Identifier: MIT OR Apache-2.0
// See bulbs.h. From NativeXRenderer christmas.cpp of 1943 Reborn 0.4.8.12 (D539; MIT, LICENSE-NativeXRenderer beside
// this file).
#include "bulbs.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bf::render::event {

namespace {

constexpr float kColours[4][3] = {{1.0f, 0.10f, 0.07f}, {1.0f, 0.70f, 0.16f}, {0.18f, 0.38f, 1.0f}, {0.12f, 1.0f, 0.22f}};

float twinkle(float t, float glow) {  // as the glass's (kPS)
  const auto fract = [](float x) { return x - std::floor(x); };
  const float beat = fract(glow) * 6.2831853f;
  const float x = std::clamp((std::sin(t * (0.8f + 0.5f * fract(glow * 7.0f)) + beat) + 0.4f) / 1.3f, 0.0f, 1.0f);
  return 0.25f + 0.75f * x * x * (3.0f - 2.0f * x);
}

void add(std::vector<NightLamp>& out, const float at[3], uint32_t colour, float bright, float range, float halo) {
  NightLamp& l = out.emplace_back();
  std::memcpy(l.position, at, sizeof(l.position));
  for (int i = 0; i < 3; ++i) l.color[i] = kColours[colour & 3][i] * bright;
  l.range = range, l.glow = halo;
}

}  // namespace

void bulb_lamps(const std::vector<Bulb>& bulbs, const weather::LampsInView& view, float seconds, float strength,
                float range, float halo, std::vector<NightLamp>& out) {
  if (!(strength > 0.0f)) return;
  for (const Bulb& b : bulbs) {
    if (view.may_show(b.at, range)) add(out, b.at, b.colour, strength * twinkle(seconds, b.glow), range, halo);
  }
}

void palm_lamps(const std::vector<float>& places, const weather::LampsInView& view, float seconds, float strength,
                float range, float height, int count, std::vector<NightLamp>& out) {
  if (!(strength > 0.0f)) return;
  for (size_t p = 0; p + 5 < places.size(); p += 6) {
    const float* const o = &places[p];
    float up[3] = {o[3], o[4], o[5]};
    const float n = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (!(n > 1e-4f)) continue;
    for (float& v : up) v /= n;
    if (up[1] < 0.5f) up[0] = 0.0f, up[1] = 1.0f, up[2] = 0.0f;  // (a palm stands; a matrix that says not is not one)
    const uint32_t seed =
        uint32_t(int32_t(std::floor(o[0] * 3.0f)) * 73856093) ^ uint32_t(int32_t(std::floor(o[2] * 3.0f)) * 19349663);
    for (int k = 0; k < count; ++k) {
      const uint32_t h = (seed + uint32_t(k) * 2654435761u) * 2246822519u;
      const float along = 1.0f + (height - 1.0f) * (count > 1 ? float(k) / float(count - 1) : 1.0f);
      const float a = float(seed % 628) * 0.01f + 2.4f * float(k), side = 0.45f;
      const float at[3] = {o[0] + up[0] * along + std::cos(a) * side, o[1] + up[1] * along,
                           o[2] + up[2] * along + std::sin(a) * side};
      // (Its glass and halo are the palm lights' own.)
      if (view.may_show(at, range))
        add(out, at, h >> 8, strength * twinkle(seconds, 3.0f + float(h >> 24) / 256.0f), range, 0.0f);
    }
  }
}

}  // namespace bf::render::event
