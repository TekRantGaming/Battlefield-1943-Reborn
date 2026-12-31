// See night_view.h. NativeXRenderer 0.4.8.12's (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "night_view.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "sky_camera.h"

namespace bf::render::weather {

namespace {

float luma(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

// A lamp's colour toward `color` at `times` the brightness `lum`, by `share`.
void toward(float c[3], const float color[3], float lum, float times, float share) {
  const float own = std::sqrt(std::max(luma(color), 0.05f));
  for (int i = 0; i < 3; ++i) c[i] += (color[i] / own * lum * times - c[i]) * share;
}

struct Near {
  float distance;
  uint32_t index;
};
void nearest(std::vector<Near>& v, size_t keep) {
  const auto closer = [](const Near& a, const Near& b) { return a.distance < b.distance; };
  if (v.size() > keep) {
    std::partial_sort(v.begin(), v.begin() + ptrdiff_t(keep), v.end(), closer);
    v.resize(keep);
  } else {
    std::sort(v.begin(), v.end(), closer);
  }
}

}  // namespace

LampsInView::LampsInView(const float (&m)[4][4]) {
  std::memcpy(row_[0], m[0], sizeof(row_[0])), std::memcpy(row_[1], m[1], sizeof(row_[1]));
  std::memcpy(row_[2], m[3], sizeof(row_[2]));
  for (int c = 0; c < 4; ++c) {
    plane_[0][c] = m[3][c] + m[0][c], plane_[1][c] = m[3][c] - m[0][c];
    plane_[2][c] = m[3][c] + m[1][c], plane_[3][c] = m[3][c] - m[1][c];
    plane_[4][c] = m[3][c];
  }
  for (int p = 0; p < 5; ++p) {
    length_[p] = std::sqrt(plane_[p][0] * plane_[p][0] + plane_[p][1] * plane_[p][1] + plane_[p][2] * plane_[p][2]);
  }
}

bool night_camera(const NightView& view, NightFrame& f) {
  const SceneCamera& c = view.camera;
  const gfx::Viewport& vp = c.viewport;
  double inv[3][3];
  if (!(vp.Width > 0.0f) || !(vp.Height > 0.0f) || c.ndc_scale[0] == 0.0f || c.ndc_scale[1] == 0.0f ||
      !inverse_xyw(c.wvp, inv)) {
    return false;
  }
  const double t[3] = {c.wvp[0][3], c.wvp[1][3], c.wvp[3][3]};
  for (int r = 0; r < 3; ++r) {
    for (int q = 0; q < 3; ++q) f.inverse[r][q] = float(inv[r][q]);
    f.inverse_t[r] = float(t[r]);
    f.eye[r] = float(-(inv[r][0] * t[0] + inv[r][1] * t[1] + inv[r][2] * t[2]));
  }
  f.to_ndc[0] = view.to_u * view.width * 2.0f / (vp.Width * c.ndc_scale[0]);
  f.to_ndc[1] = -view.to_v * view.height * 2.0f / (vp.Height * c.ndc_scale[1]);
  f.to_ndc[2] = (-vp.TopLeftX * 2.0f / vp.Width - 1.0f - c.ndc_offset[0]) / c.ndc_scale[0];
  f.to_ndc[3] = (vp.TopLeftY * 2.0f / vp.Height + 1.0f - c.ndc_offset[1]) / c.ndc_scale[1];
  return f.camera = true;
}

void light_lamps(std::vector<api::NightLamp>& lamps, float t, const api::Disco& disco) {
  const float theme = disco.theme == 1 ? std::clamp(disco.theme_amount, 0.0f, 1.0f) : 0.0f;
  const float show = disco.show == 2 || disco.show == 3 ? std::clamp(disco.show_amount, 0.0f, 1.0f) : 0.0f;
  const float beat = 0.55f + 1.6f * std::clamp(disco.pulse, 0.0f, 1.0f);
  for (api::NightLamp& l : lamps) {
    const float* p = l.position;
    const float phase = std::fmod(std::abs(p[0] * 0.73f + p[2] * 1.37f + p[1] * 0.31f), 6.2831853f);
    if (l.flicker > 0.0f) {
      const float w = 0.5f * std::sin(t * 7.3f + phase) + 0.3f * std::sin(t * 13.1f + phase * 2.1f) +
                      0.2f * std::sin(t * 23.7f + phase * 3.7f);
      const float breath = 0.5f + 0.5f * std::sin(t * 0.9f + phase * 0.5f);
      const float k = 1.0f + l.flicker * (0.28f * w - 0.12f * breath);
      for (float& c : l.color) c *= std::max(0.3f, k);
    }
    if (l.spin != 0.0f) {
      const float a = t * l.spin + phase, ca = std::cos(a), sa = std::sin(a);
      const float x = l.direction[0], z = l.direction[2];
      l.direction[0] = x * ca - z * sa, l.direction[2] = x * sa + z * ca;
    }
    const uint32_t pick = uint32_t(std::abs(p[0] * 0.37f + p[2] * 0.61f));
    if (theme > 0.001f) {
      constexpr float kNeon[3][3] = {{1.0f, 0.05f, 0.65f}, {0.0f, 0.85f, 1.0f}, {0.6f, 0.05f, 1.0f}};
      constexpr float kBeam[3] = {0.1f, 0.9f, 1.0f};
      toward(l.color, l.spin != 0.0f ? kBeam : kNeon[pick % 3u], luma(l.color), 1.3f, theme);
    }
    if (show > 0.001f) {
      constexpr float kClub[6][3] = {{1.0f, 0.05f, 0.1f}, {1.0f, 0.75f, 0.0f}, {0.1f, 1.0f, 0.15f},
                                     {0.0f, 0.85f, 1.0f}, {0.2f, 0.2f, 1.0f},  {1.0f, 0.1f, 0.9f}};
      toward(l.color, kClub[(pick + disco.song_beat) % 6u], std::max(luma(l.color), 0.05f), 1.3f * beat, show);
    }
  }
}

void choose_lamps(const NightView& view, const NightFrame& f, const std::vector<api::NightLamp>& lamps,
                  std::vector<NightLight>& lights, std::vector<NightSprite>& sprites) {
  lights.clear(), sprites.clear();
  const float(*m)[4] = view.camera.wvp;
  const LampsInView in_view(view.camera.wvp);
  float clip[3];
  static thread_local std::vector<Near> lit, shown;
  lit.clear(), shown.clear();
  for (uint32_t i = 0; i < lamps.size(); ++i) {
    const api::NightLamp& l = lamps[i];
    const float dx = l.position[0] - f.eye[0], dy = l.position[1] - f.eye[1], dz = l.position[2] - f.eye[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (in_view.lights(l.position, l.range)) lit.push_back({distance, i});
    if (l.glow > 0.0f && in_view.shows(l.position, clip)) shown.push_back({distance, i});
  }
  nearest(lit, Night::kMaxLights);
  nearest(shown, Night::kMaxSprites);

  constexpr float kRad = 3.14159265f / 180.0f;
  for (const Near& n : lit) {
    const api::NightLamp& l = lamps[n.index];
    NightLight o;
    std::memcpy(o.position, l.position, sizeof(o.position));
    o.range = l.range;
    std::memcpy(o.color, l.color, sizeof(o.color));
    std::memcpy(o.direction, l.direction, sizeof(o.direction));
    o.cos_outer = std::cos(l.cone_outer * kRad);
    o.cos_inner = std::cos(l.cone_inner * kRad);
    lights.push_back(o);
  }
  const float row_x = std::sqrt(m[0][0] * m[0][0] + m[0][1] * m[0][1] + m[0][2] * m[0][2]);
  const float row_y = std::sqrt(m[1][0] * m[1][0] + m[1][1] * m[1][1] + m[1][2] * m[1][2]);
  for (const Near& n : shown) {
    const api::NightLamp& l = lamps[n.index];
    const float* p = l.position;
    if (!in_view.shows(p, clip)) continue;
    const float cw = clip[2], nx = clip[0] / cw, ny = clip[1] / cw;
    NightSprite o;
    o.uv[0] = (nx - f.to_ndc[2]) / f.to_ndc[0];
    o.uv[1] = (ny - f.to_ndc[3]) / f.to_ndc[1];
    // The bloom reaches six times the glass, and four pixels of the view at least.
    const float halo = l.glow * 6.0f;
    const float least = 4.0f / std::max(1.0f, view.width / std::max(view.to_u, 1e-3f));
    o.radius[0] = std::max(std::abs(halo * row_x / cw / f.to_ndc[0]), least);
    o.radius[1] = std::max(std::abs(halo * row_y / cw / f.to_ndc[1]), least * std::abs(f.to_ndc[0] / f.to_ndc[1]));
    o.depth = 0.1f / cw;
    const float through = std::exp(-n.distance / 1800.0f);
    // A lamp with a shade is bright from where it points, and dim from behind.
    float seen = 1.0f;
    const float* d = l.direction;
    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 0.25f) {
      const float toward_eye =
          (d[0] * (f.eye[0] - p[0]) + d[1] * (f.eye[1] - p[1]) + d[2] * (f.eye[2] - p[2])) / std::max(n.distance, 1e-3f);
      const float t = std::clamp((toward_eye + 0.25f) / 0.75f, 0.0f, 1.0f);
      seen = 0.08f + 0.92f * t * t * (3.0f - 2.0f * t);
    }
    for (int c = 0; c < 3; ++c) o.color[c] = l.color[c] * 0.35f * through * seen;
    std::memcpy(o.world, p, sizeof(o.world));
    o.bulb = std::clamp(l.glow, 0.04f, 1.0f);
    const float closeness = n.distance / 35.0f;
    o.flare = std::clamp(luma(o.color) * 0.25f / (1.0f + closeness * closeness), 0.0f, 1.0f);
    sprites.push_back(o);
  }
  // The flare is the four strongest's.
  std::stable_sort(sprites.begin(), sprites.end(), [](const NightSprite& a, const NightSprite& b) { return a.flare > b.flare; });
  for (size_t i = 4; i < sprites.size(); ++i) sprites[i].flare = 0.0f;
}

}  // namespace bf::render::weather
