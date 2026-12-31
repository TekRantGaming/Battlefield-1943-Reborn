// The event's bulbs as lamps of the night's pass (event/bulbs.h, weather/game/night_view.h): only those are made that
// the view can show, and only lamps in view are sorted. The lights and the glows that the pass gets must be the same, to
// the bit, as when every bulb of the level is made and sorted, as NativeXRenderer has it. That way stands below.
//
// It also times both ways: microseconds a frame.
//
// Usage: bf_event_bulbs_test
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "../bulbs.h"

using namespace bf::render;
using event::Bulb;
using weather::NightFrame;
using weather::NightLight;
using weather::NightSprite;
using weather::NightView;

namespace {

// As they were ported first (NativeXRenderer 0.4.8.12's christmas.cpp and renderer.cpp; MIT, LICENSE-NativeXRenderer in
// the folder above): all bulbs, into a list of their own, then behind the level's lamps, then the choice.
namespace all {

float twinkle_of(float t, float glow) {
  auto fract = [](float x) { return x - std::floor(x); };
  const float beat = fract(glow) * 6.2831853f;
  const float x = std::clamp((std::sin(t * (0.8f + 0.5f * fract(glow * 7.0f)) + beat) + 0.4f) / 1.3f, 0.0f, 1.0f);
  return 0.25f + 0.75f * x * x * (3.0f - 2.0f * x);
}
void colour_of(int kind, float* c) {
  switch (kind) {
    case 0: c[0] = 1.0f, c[1] = 0.10f, c[2] = 0.07f; break;
    case 1: c[0] = 1.0f, c[1] = 0.70f, c[2] = 0.16f; break;
    case 2: c[0] = 0.18f, c[1] = 0.38f, c[2] = 1.0f; break;
    default: c[0] = 0.12f, c[1] = 1.0f, c[2] = 0.22f; break;
  }
}
void bulbs(const std::vector<Bulb>& from, std::vector<api::NightLamp>& out, float t, float strength, float range, float halo) {
  for (const Bulb& b : from) {
    const float twinkle = twinkle_of(t, b.glow);
    api::NightLamp l;
    for (int i = 0; i < 3; ++i) l.position[i] = b.at[i];
    colour_of(b.colour, l.color);
    for (float& c : l.color) c *= strength * twinkle;
    l.range = range;
    l.glow = halo;
    out.push_back(l);
  }
}
void palms(const std::vector<float>& places, std::vector<api::NightLamp>& out, float t, float strength, float range,
           float height, int count) {
  for (size_t p = 0; p + 5 < places.size(); p += 6) {
    const float* o = &places[p];
    float up[3] = {o[3], o[4], o[5]};
    const float n = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    if (!(n > 1e-4f)) continue;
    for (float& v : up) v /= n;
    if (up[1] < 0.5f) up[0] = 0.0f, up[1] = 1.0f, up[2] = 0.0f;
    const uint32_t seed = uint32_t(int32_t(std::floor(o[0] * 3.0f)) * 73856093) ^ uint32_t(int32_t(std::floor(o[2] * 3.0f)) * 19349663);
    for (int k = 0; k < count; ++k) {
      const uint32_t h = (seed + uint32_t(k) * 2654435761u) * 2246822519u;
      const float along = 1.0f + (height - 1.0f) * (count > 1 ? float(k) / float(count - 1) : 1.0f);
      const float a = float(seed % 628) * 0.01f + 2.4f * float(k), side = 0.45f;
      api::NightLamp l;
      l.position[0] = o[0] + up[0] * along + std::cos(a) * side;
      l.position[1] = o[1] + up[1] * along;
      l.position[2] = o[2] + up[2] * along + std::sin(a) * side;
      colour_of(int((h >> 8) % 4), l.color);
      const float twinkle = twinkle_of(t, 3.0f + float(h >> 24) / 256.0f);
      for (float& c : l.color) c *= strength * twinkle;
      l.range = range;
      l.glow = 0.0f;
      out.push_back(l);
    }
  }
}

float luma(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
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
void choose(const NightView& view, const NightFrame& f, const std::vector<api::NightLamp>& lamps,
            std::vector<NightLight>& lights, std::vector<NightSprite>& sprites) {
  using weather::Night;
  lights.clear(), sprites.clear();
  const float(*m)[4] = view.camera.wvp;
  float planes[5][4], length[5];
  for (int c = 0; c < 4; ++c) {
    planes[0][c] = m[3][c] + m[0][c], planes[1][c] = m[3][c] - m[0][c];
    planes[2][c] = m[3][c] + m[1][c], planes[3][c] = m[3][c] - m[1][c];
    planes[4][c] = m[3][c];
  }
  for (int p = 0; p < 5; ++p) {
    length[p] = std::sqrt(planes[p][0] * planes[p][0] + planes[p][1] * planes[p][1] + planes[p][2] * planes[p][2]);
  }
  static std::vector<Near> lit, shown;
  lit.clear(), shown.clear();
  for (uint32_t i = 0; i < lamps.size(); ++i) {
    const api::NightLamp& l = lamps[i];
    const float dx = l.position[0] - f.eye[0], dy = l.position[1] - f.eye[1], dz = l.position[2] - f.eye[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    bool in_view = true;
    for (int p = 0; p < 5 && in_view; ++p) {
      const float side = planes[p][0] * l.position[0] + planes[p][1] * l.position[1] + planes[p][2] * l.position[2] + planes[p][3];
      in_view = !(length[p] > 0.0f && side < -l.range * length[p]);
    }
    if (in_view) lit.push_back({distance, i});
    if (l.glow > 0.0f) shown.push_back({distance, i});
  }
  nearest(lit, Night::kMaxLights);
  nearest(shown, shown.size());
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
    if (sprites.size() >= Night::kMaxSprites) break;
    const api::NightLamp& l = lamps[n.index];
    const float* p = l.position;
    const float cx = m[0][0] * p[0] + m[0][1] * p[1] + m[0][2] * p[2] + m[0][3];
    const float cy = m[1][0] * p[0] + m[1][1] * p[1] + m[1][2] * p[2] + m[1][3];
    const float cw = m[3][0] * p[0] + m[3][1] * p[1] + m[3][2] * p[2] + m[3][3];
    if (!(cw > 0.2f)) continue;
    const float nx = cx / cw, ny = cy / cw;
    if (std::abs(nx) > 1.1f || std::abs(ny) > 1.1f) continue;
    NightSprite o;
    o.uv[0] = (nx - f.to_ndc[2]) / f.to_ndc[0];
    o.uv[1] = (ny - f.to_ndc[3]) / f.to_ndc[1];
    const float halo = l.glow * 6.0f;
    const float least = 4.0f / std::max(1.0f, view.width / std::max(view.to_u, 1e-3f));
    o.radius[0] = std::max(std::abs(halo * row_x / cw / f.to_ndc[0]), least);
    o.radius[1] = std::max(std::abs(halo * row_y / cw / f.to_ndc[1]), least * std::abs(f.to_ndc[0] / f.to_ndc[1]));
    o.depth = 0.1f / cw;
    const float through = std::exp(-n.distance / 1800.0f);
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
  std::stable_sort(sprites.begin(), sprites.end(), [](const NightSprite& a, const NightSprite& b) { return a.flare > b.flare; });
  for (size_t i = 4; i < sprites.size(); ++i) sprites[i].flare = 0.0f;
}

}  // namespace all

using Random = std::mt19937;
float any(Random& random, float low, float high) { return std::uniform_real_distribution<float>(low, high)(random); }

// A village's worth: garlands between posts along roads, each bulb 1.5 m from the next.
std::vector<Bulb> garlands(Random& random, size_t count) {
  std::vector<Bulb> out;
  while (out.size() < count) {
    float at[3] = {any(random, -400.0f, 400.0f), any(random, 6.0f, 60.0f), any(random, -400.0f, 400.0f)};
    const float a = any(random, 0.0f, 6.28f);
    for (int i = 0, n = 10 + int(random() % 20); i < n && out.size() < count; ++i) {
      at[0] += 1.5f * std::cos(a), at[2] += 1.5f * std::sin(a);
      out.push_back({{at[0], at[1], at[2]}, uint8_t(random() % 4), 3.0f + float(random() % 256) / 256.0f});
    }
  }
  return out;
}

NightView camera(Random& random, const float* eye) {
  const float yaw = any(random, 0.0f, 6.28f), pitch = any(random, -0.6f, 0.5f), wide = any(random, 0.8f, 4.0f);
  const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  const float rows[3][3] = {{cy * wide, 0.0f, -sy * wide}, {-sy * sp * wide * 1.7778f, cp * wide * 1.7778f, -cy * sp * wide * 1.7778f}, {sy * cp, sp, cy * cp}};
  NightView v;
  for (int r = 0; r < 3; ++r) {
    float* const to = v.camera.wvp[r == 2 ? 3 : r];
    for (int c = 0; c < 3; ++c) to[c] = rows[r][c];
    to[3] = -(rows[r][0] * eye[0] + rows[r][1] * eye[1] + rows[r][2] * eye[2]);
  }
  v.camera.wvp[2][3] = 0.1f;
  for (float& s : v.camera.ndc_scale) s = 1.0f;
  v.camera.viewport.Width = 2560.0f, v.camera.viewport.Height = 1440.0f;
  v.width = 2560.0f, v.height = 1440.0f;
  return v;
}

double us(std::chrono::steady_clock::duration d) { return std::chrono::duration<double, std::micro>(d).count(); }

}  // namespace

int main() {
  Random random(1943);
  constexpr int kFrames = 4000;
  std::vector<Bulb> bulbs;
  std::vector<float> palms;
  std::vector<api::NightLamp> level, extra, lit;
  std::vector<NightLight> lights[2];
  std::vector<NightSprite> sprites[2];
  std::vector<double> took[4];
  uint64_t lights_seen = 0, sprites_seen = 0, made = 0;
  int failed = 0, most_lights = 0;
  for (int frame = 0; frame < kFrames; ++frame) {
    if (frame % 40 == 0) {  // another place
      bulbs = garlands(random, frame % 200 == 0 ? 60 : 1364);
      palms.clear();
      for (int i = 0; i < 33; ++i) {
        const float tall = any(random, -0.3f, 0.3f);
        palms.insert(palms.end(), {any(random, -120.0f, 120.0f), any(random, 0.0f, 30.0f), any(random, -120.0f, 120.0f), tall, 1.0f, -tall});
      }
      level.clear();
      for (int i = 0; i < 184; ++i) {
        api::NightLamp l;
        l.position[0] = any(random, -400.0f, 400.0f), l.position[1] = any(random, 3.0f, 60.0f), l.position[2] = any(random, -400.0f, 400.0f);
        if (i % 3 == 0) l.direction[1] = -1.0f;
        l.range = any(random, 5.0f, 40.0f);
        level.push_back(l);
      }
    }
    const Bulb& at = bulbs[random() % bulbs.size()];
    const float eye[3] = {at.at[0] + any(random, -60.0f, 60.0f), at.at[1] + any(random, -8.0f, 20.0f), at.at[2] + any(random, -60.0f, 60.0f)};
    const NightView view = camera(random, eye);
    NightFrame f;
    std::copy(eye, eye + 3, f.eye);
    f.to_ndc[0] = 2.0f, f.to_ndc[1] = -2.0f, f.to_ndc[2] = -1.0f, f.to_ndc[3] = 1.0f;
    const float t = float(frame) * 0.31f, strength = 6.0f;
    for (int way = 0; way < 2; ++way) {
      lit = level;
      const auto a = std::chrono::steady_clock::now();
      if (way == 0) {
        extra.clear();
        all::bulbs(bulbs, extra, t, strength, 10.0f, 0.06f);
        all::palms(palms, extra, t, strength, 7.0f, 7.0f, 4);
        lit.insert(lit.end(), extra.begin(), extra.end());
      } else {
        const weather::LampsInView in_view(view.camera.wvp);
        event::bulb_lamps(bulbs, in_view, t, strength, 10.0f, 0.06f, lit);
        event::palm_lamps(palms, in_view, t, strength, 7.0f, 7.0f, 4, lit);
        made += lit.size() - level.size();
      }
      const auto b = std::chrono::steady_clock::now();
      way ? weather::choose_lamps(view, f, lit, lights[1], sprites[1]) : all::choose(view, f, lit, lights[0], sprites[0]);
      const auto c = std::chrono::steady_clock::now();
      if (bulbs.size() > 1000) took[way * 2].push_back(us(b - a)), took[way * 2 + 1].push_back(us(c - b));
    }
    lights_seen += lights[0].size(), sprites_seen += sprites[0].size(), most_lights += lights[0].size() == weather::Night::kMaxLights;
    const bool same = lights[0].size() == lights[1].size() && sprites[0].size() == sprites[1].size() &&
                      (lights[0].empty() || !std::memcmp(lights[0].data(), lights[1].data(), lights[0].size() * sizeof(NightLight))) &&
                      (sprites[0].empty() || !std::memcmp(sprites[0].data(), sprites[1].data(), sprites[0].size() * sizeof(NightSprite)));
    if (!same && ++failed <= 5) {
      std::printf("frame %d: %zu lights and %zu glows, with every bulb %zu and %zu\n", frame, lights[1].size(), sprites[1].size(),
                  lights[0].size(), sprites[0].size());
    }
  }
  std::printf("%d frames, %.1f lights and %.1f glows a frame, %d frames with all the lights the pass takes: %d frames differ\n", kFrames,
              double(lights_seen) / kFrames, double(sprites_seen) / kFrames, most_lights, failed);
  double median[4];
  for (int i = 0; i < 4; ++i) {
    std::nth_element(took[i].begin(), took[i].begin() + ptrdiff_t(took[i].size() / 2), took[i].end());
    median[i] = took[i][took[i].size() / 2];
  }
  std::printf("with 1364 bulbs and 33 palms, a frame: every bulb %.1f us to make and %.1f us to choose, now %.1f us and %.1f us "
              "(%.0f of them made)\n", median[0], median[1], median[2], median[3], double(made) / kFrames);
  std::printf(failed ? "FAILED\n" : "PASSED\n");
  return failed ? 1 : 0;
}
