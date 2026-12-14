// The menus' Christmas look, Version A "Silent Night" (launcher_kit.h kChristmasMenus). Everything here is our own
// drawing: the night, the snow, the lights and the holly; nothing of the game's art. The mockups it follows are in
// Recomp\ui-xmas (scenes.py drew the same pieces as SVG).

#include "launcher_kit.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace bf1943::kit {

namespace {

constexpr float kPi = 3.14159265f;

// A small fixed sequence of numbers in 0..1, the same every frame (the stars, the trees, the flakes keep their places).
float Hash(uint32_t i, uint32_t salt) {
  uint32_t x = i * 747796405u + salt * 2891336453u + 0x9E3779B9u;
  x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
  return float(x & 0xFFFFFF) / float(0x1000000);
}

ImU32 Alpha(ImU32 c, float a) {
  const int base = int((c >> IM_COL32_A_SHIFT) & 0xFF);
  return (c & ~IM_COL32_A_MASK) | (ImU32(std::clamp(int(base * a), 0, 255)) << IM_COL32_A_SHIFT);
}

// The ranges of vertices that keep their colours, this frame.
struct Kept {
  ImDrawList* d;
  int a, b;
};
std::vector<Kept> g_kept;
int g_kept_frame = -1;
// The panels dressed this frame: a panel inside one of them (a card on the page's paper) gets nothing.
std::vector<ImVec4> g_dressed;
int g_dressed_frame = -1;
std::vector<ImVec4> g_pictures;
int g_pictures_frame = -1;

void Pine(ImDrawList* d, float x, float base, float h, ImU32 dark, ImU32 snow, uint32_t seed) {
  const int tiers = 4;
  d->AddRectFilled(ImVec2(x - h * 0.035f, base - h * 0.1f), ImVec2(x + h * 0.035f, base), IM_COL32(26, 22, 24, 255));
  for (int t = 0; t < tiers; ++t) {
    const float k = float(t) / tiers;
    const float yb = base - h * (0.08f + 0.22f * t), yt = yb - h * 0.38f;
    const float w = h * (0.62f - 0.13f * t) * (0.9f + 0.2f * Hash(seed, t + 7));
    d->AddTriangleFilled(ImVec2(x - w * 0.5f, yb), ImVec2(x + w * 0.5f, yb), ImVec2(x, yt), dark);
    // the snow on the moonlit side and along the tier's lower edge
    d->AddTriangleFilled(ImVec2(x - w * 0.5f, yb), ImVec2(x - w * 0.12f, yb - h * 0.05f), ImVec2(x, yt), Alpha(snow, 0.75f - k * 0.2f));
    d->AddRectFilled(ImVec2(x - w * 0.46f, yb - h * 0.018f), ImVec2(x + w * 0.4f, yb), Alpha(snow, 0.85f));
  }
}

// A ridge's height at x: a few long waves.
float Ridge(float x, float w, float base, float amp, uint32_t salt) {
  float y = base;
  for (int k = 0; k < 3; ++k) {
    const float f = (1.3f + 1.7f * k + Hash(salt, k) * 0.8f) * 2 * kPi / w;
    y += std::sin(x * f + Hash(salt, k + 10) * 6.28f) * amp / float(k + 1);
  }
  return y;
}

void Hill(ImDrawList* d, ImVec2 size, float base, float amp, uint32_t salt, ImU32 col) {
  std::vector<ImVec2> pts;
  const int n = 96;
  pts.reserve(n + 3);
  for (int i = 0; i <= n; ++i) {
    const float x = size.x * float(i) / n;
    pts.emplace_back(x, Ridge(x, size.x, base, amp, salt));
  }
  pts.emplace_back(size.x, size.y + 2);
  pts.emplace_back(0.0f, size.y + 2);
  d->AddConcavePolyFilled(pts.data(), int(pts.size()), col);
}

void Holly(ImDrawList* d, ImVec2 at, float u) {
  const ImU32 leaf = IM_COL32(34, 118, 62, 255), edge = IM_COL32(18, 74, 38, 255);
  d->AddEllipseFilled(ImVec2(at.x - 7 * u, at.y + 1 * u), ImVec2(8 * u, 3.4f * u), edge, -0.45f, 16);
  d->AddEllipseFilled(ImVec2(at.x - 7 * u, at.y + 0.6f * u), ImVec2(7.2f * u, 2.7f * u), leaf, -0.45f, 16);
  d->AddEllipseFilled(ImVec2(at.x + 7 * u, at.y + 1 * u), ImVec2(8 * u, 3.4f * u), edge, 0.45f, 16);
  d->AddEllipseFilled(ImVec2(at.x + 7 * u, at.y + 0.6f * u), ImVec2(7.2f * u, 2.7f * u), leaf, 0.45f, 16);
  const ImVec2 berries[] = {{-2.4f, -1.2f}, {2.4f, -1.2f}, {0, 2.2f}};
  for (const ImVec2& o : berries) {
    const ImVec2 c(at.x + o.x * u, at.y + o.y * u);
    d->AddCircleFilled(c, 2.9f * u, IM_COL32(150, 18, 30, 255), 12);
    d->AddCircleFilled(c, 2.4f * u, IM_COL32(214, 34, 46, 255), 12);
    d->AddCircleFilled(ImVec2(c.x - 0.8f * u, c.y - 0.8f * u), 0.7f * u, IM_COL32(255, 210, 210, 230), 6);
  }
}

// RGB 0..255 to hue (degrees), saturation and value (0..1), and back.
void ToHsv(float r, float g, float b, float& h, float& s, float& v) {
  const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), c = mx - mn;
  v = mx / 255.0f;
  s = mx > 0 ? c / mx : 0;
  if (c <= 0) h = 0;
  else if (mx == r) h = 60.0f * std::fmod((g - b) / c + 6.0f, 6.0f);
  else if (mx == g) h = 60.0f * ((b - r) / c + 2.0f);
  else h = 60.0f * ((r - g) / c + 4.0f);
}
void FromHsv(float h, float s, float v, float& r, float& g, float& b) {
  const float c = v * s, x = c * (1 - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1)), m = v - c;
  float r1 = 0, g1 = 0, b1 = 0;
  if (h < 60) r1 = c, g1 = x;
  else if (h < 120) r1 = x, g1 = c;
  else if (h < 180) g1 = c, b1 = x;
  else if (h < 240) g1 = x, b1 = c;
  else if (h < 300) r1 = x, b1 = c;
  else r1 = c, b1 = x;
  r = (r1 + m) * 255, g = (g1 + m) * 255, b = (b1 + m) * 255;
}

// One colour to the season's (the mockups' recolour, xmas.py): the field's green to cranberry, the olive darks to
// midnight blue; the rest as it is.
ImU32 Season(ImU32 c) {
  const float r = float(c & 0xFF), g = float((c >> 8) & 0xFF), b = float((c >> 16) & 0xFF);
  float h, s, v;
  ToHsv(r, g, b, h, s, v);
  float nr = r, ng = g, nb = b;
  if (h >= 62 && h <= 150 && s >= 0.3f && v >= 0.3f) {
    FromHsv(352, std::min(1.0f, s * 1.08f), v * 0.92f, nr, ng, nb);
  } else if (v < 0.4f && (s < 0.18f || (h >= 25 && h <= 160))) {
    const float l = 0.3f * r + 0.59f * g + 0.11f * b;
    const float t = std::clamp((0.4f - v) / 0.12f, 0.0f, 1.0f);
    nr = r + (l * 0.62f - r) * t;
    ng = g + (l * 0.86f - g) * t;
    nb = b + (std::min(255.0f, l * 1.75f + 6) - b) * t;
  } else {
    return c;
  }
  return IM_COL32(int(std::clamp(nr, 0.0f, 255.0f) + 0.5f), int(std::clamp(ng, 0.0f, 255.0f) + 0.5f),
                  int(std::clamp(nb, 0.0f, 255.0f) + 0.5f), (c >> IM_COL32_A_SHIFT) & 0xFF);
}

}  // namespace

bool Christmas() {
  if (!kChristmasMenus) return false;
#if defined(BF_DEV_TOOLS)
  static const bool off = [] {
    const char* v = std::getenv("BF_DEV_MENU_SEASON");
    return v && std::strcmp(v, "off") == 0;
  }();
  return !off;
#else
  return true;
#endif
}

KeepColours::KeepColours(ImDrawList* d) : d_(d), start_(d ? d->VtxBuffer.Size : 0) {}
KeepColours::~KeepColours() {
  if (!d_ || !Christmas() || d_->VtxBuffer.Size <= start_) return;
  const int frame = ImGui::GetFrameCount();
  if (frame != g_kept_frame) g_kept.clear(), g_kept_frame = frame;
  g_kept.push_back({d_, start_, d_->VtxBuffer.Size});
}

void ChristmasBackdrop(ImDrawList* d, ImVec2 size, float u) {
  KeepColours keep(d);
  const float t = float(ImGui::GetTime());
  const float W = size.x, H = size.y;
  // The sky: deep at the top, lighter at the horizon.
  d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H * 0.55f), IM_COL32(5, 9, 26, 255), IM_COL32(5, 9, 26, 255),
                             IM_COL32(18, 31, 66, 255), IM_COL32(18, 31, 66, 255));
  d->AddRectFilledMultiColor(ImVec2(0, H * 0.55f), size, IM_COL32(18, 31, 66, 255), IM_COL32(18, 31, 66, 255),
                             IM_COL32(40, 56, 98, 255), IM_COL32(40, 56, 98, 255));
  // The stars, twinkling slowly.
  for (uint32_t i = 0; i < 190; ++i) {
    const float x = Hash(i, 1) * W, y = Hash(i, 2) * Hash(i, 3) * H * 0.66f;
    const float tw = 0.65f + 0.35f * std::sin(t * (0.6f + Hash(i, 4) * 1.6f) + Hash(i, 5) * 6.28f);
    const float r = (0.45f + Hash(i, 6) * 1.0f) * u;
    d->AddCircleFilled(ImVec2(x, y), r, IM_COL32(236, 240, 255, int(80 + 160 * Hash(i, 7) * tw)), 6);
  }
  // The moon and its glow.
  const ImVec2 moon(W * 0.79f, H * 0.17f);
  const float mr = 24 * u;
  d->AddCircleFilled(moon, mr * 3.2f, IM_COL32(200, 214, 255, 10), 48);
  d->AddCircleFilled(moon, mr * 2.1f, IM_COL32(210, 222, 255, 18), 48);
  d->AddCircleFilled(moon, mr * 1.4f, IM_COL32(226, 232, 255, 30), 40);
  d->AddCircleFilled(moon, mr, IM_COL32(246, 242, 226, 255), 40);
  d->AddCircleFilled(ImVec2(moon.x - mr * 0.3f, moon.y - mr * 0.2f), mr * 0.22f, IM_COL32(228, 224, 206, 255), 16);
  d->AddCircleFilled(ImVec2(moon.x + mr * 0.35f, moon.y + mr * 0.3f), mr * 0.15f, IM_COL32(230, 226, 208, 255), 12);
  d->AddCircleFilled(ImVec2(moon.x + mr * 0.1f, moon.y - mr * 0.5f), mr * 0.1f, IM_COL32(232, 228, 210, 255), 10);
  // Far hills in the moonlight, their small pines, the near snow with its tall ones.
  Hill(d, size, H * 0.70f, H * 0.035f, 11, IM_COL32(74, 90, 130, 255));
  for (uint32_t i = 0; i < 46; ++i) {
    const float x = Hash(i, 21) * W;
    if (x > W * 0.3f && x < W * 0.7f && Hash(i, 22) < 0.6f) continue;  // fewer in the middle
    Pine(d, x, Ridge(x, W, H * 0.70f, H * 0.035f, 11) + 3 * u, (22 + 22 * Hash(i, 23)) * u, IM_COL32(30, 46, 70, 255),
         IM_COL32(150, 168, 205, 255), i);
  }
  Hill(d, size, H * 0.80f, H * 0.03f, 23, IM_COL32(172, 186, 216, 255));
  Hill(d, size, H * 0.86f, H * 0.025f, 37, IM_COL32(206, 216, 238, 255));
  for (uint32_t i = 0; i < 26; ++i) {
    const bool left = i % 2 == 0;
    const float x = left ? Hash(i, 31) * W * 0.26f : W - Hash(i, 31) * W * 0.26f;
    const float base = Ridge(x, W, H * 0.86f, H * 0.025f, 37) + (6 + 30 * Hash(i, 32)) * u;
    Pine(d, x, base, (80 + 110 * Hash(i, 33)) * u, IM_COL32(14, 34, 40, 255), IM_COL32(226, 234, 248, 255), i + 100);
  }
  // A shade towards the foot and the left, under the page's text.
  d->AddRectFilledMultiColor(ImVec2(0, H * 0.82f), size, IM_COL32(10, 16, 40, 0), IM_COL32(10, 16, 40, 0),
                             IM_COL32(10, 16, 40, 190), IM_COL32(10, 16, 40, 190));
  d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W * 0.45f, H), IM_COL32(4, 8, 22, 120), IM_COL32(4, 8, 22, 0),
                             IM_COL32(4, 8, 22, 0), IM_COL32(4, 8, 22, 120));
  ChristmasSnow(d, size, u, 230);
}

void ChristmasSnow(ImDrawList* d, ImVec2 size, float u, int flakes) {
  if (!Christmas()) return;
  KeepColours keep(d);
  const float t = float(ImGui::GetTime());
  const float W = size.x, H = size.y;
  for (uint32_t i = 0; i < uint32_t(flakes); ++i) {
    const float size_k = Hash(i, 41);
    const float speed = (16 + 40 * size_k) * u, r = (0.7f + 1.9f * size_k) * u;
    const float span = H + 12 * u;
    const float y = std::fmod(Hash(i, 42) * span + t * speed, span) - 6 * u;
    float x = Hash(i, 43) * W + std::sin(t * (0.4f + Hash(i, 44) * 0.6f) + Hash(i, 45) * 6.28f) * (5 + 14 * size_k) * u +
              t * 5 * u;
    x = std::fmod(x, W + 8 * u);
    d->AddCircleFilled(ImVec2(x, y), r, IM_COL32(240, 246, 255, int(110 + 120 * size_k)), 8);
  }
}

void ChristmasPicture(ImVec2 a, ImVec2 b) {
  if (!Christmas()) return;
  const int frame = ImGui::GetFrameCount();
  if (frame != g_pictures_frame) g_pictures.clear(), g_pictures_frame = frame;
  if (g_pictures.size() < 512) g_pictures.emplace_back(a.x, a.y, b.x, b.y);
}

float ChristmasPanelTop(ImVec2 a, ImVec2 b, float u) {
  if (g_pictures_frame != ImGui::GetFrameCount()) return a.y;
  const float w = b.x - a.x;
  for (const ImVec4& r : g_pictures) {
    const float over = std::min(b.x, r.z) - std::max(a.x, r.x);
    if (std::fabs(r.w - a.y) < 4 * u && over > w * 0.8f && r.y < a.y) return r.y;
  }
  return a.y;
}

void ChristmasTop(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool lights) {
  if (!Christmas()) return;
  const int frame = ImGui::GetFrameCount();
  if (frame != g_dressed_frame) g_dressed.clear(), g_dressed_frame = frame;
  const float m = 2 * u;
  for (const ImVec4& r : g_dressed)
    if (a.x >= r.x - m && a.y >= r.y - m && b.x <= r.z + m && b.y <= r.w + m) return;
  g_dressed.emplace_back(a.x, a.y, b.x, b.y);
  KeepColours keep(d);
  const float w = b.x - a.x;
  const uint32_t salt = uint32_t(a.x * 7 + b.x * 3 + a.y * 13);
  const bool top = a.y > 1;
  if (top) {
    const ImU32 snow = IM_COL32(244, 248, 255, 255);
    d->AddRectFilled(ImVec2(a.x - 2 * u, a.y + 1 * u), ImVec2(b.x + 2 * u, a.y + 3.5f * u), IM_COL32(140, 160, 200, 110));
    d->AddRectFilled(ImVec2(a.x - 3 * u, a.y - 2.5f * u), ImVec2(b.x + 3 * u, a.y + 1.5f * u), snow);
    int i = 0;
    for (float x = a.x - 1 * u; x <= b.x + 1 * u; x += 8 * u, ++i) {
      const float r = (2.2f + 3.2f * Hash(i, salt)) * u;
      d->AddEllipseFilled(ImVec2(x, a.y - 1.5f * u), ImVec2(r * 1.7f, r), snow, 0, 16);
    }
    // a few drips over the edge
    for (float x = a.x + (20 + 30 * Hash(1, salt)) * u; x < b.x - 10 * u; x += (45 + 60 * Hash(int(x), salt)) * u) {
      const float len = (2.5f + 4 * Hash(int(x) + 3, salt)) * u;
      d->AddRectFilled(ImVec2(x - 1.6f * u, a.y), ImVec2(x + 1.6f * u, a.y + len), snow);
      d->AddCircleFilled(ImVec2(x, a.y + len), 1.6f * u, snow, 8);
    }
  }
  if (lights && w > 60 * u) {
    const float t = float(ImGui::GetTime());
    const float y0 = top ? a.y + 0.5f * u : 4 * u;
    const int segs = std::max(1, int(std::round((w - 16 * u) / (110 * u))));
    const float seg = (w - 16 * u) / segs, sag = 5.5f * u;
    static const ImU32 kBulbs[] = {IM_COL32(236, 56, 64, 255), IM_COL32(56, 196, 100, 255), IM_COL32(255, 198, 60, 255),
                                   IM_COL32(66, 140, 246, 255)};
    int n = 0;
    for (int s = 0; s < segs; ++s) {
      const ImVec2 p0(a.x + 8 * u + seg * s, y0), p1(a.x + 8 * u + seg * (s + 1), y0);
      const ImVec2 c((p0.x + p1.x) * 0.5f, y0 + sag * 2);
      d->AddBezierQuadratic(p0, c, p1, IM_COL32(26, 32, 30, 235), std::max(1.0f, 1.3f * u), 24);
      const int m = std::max(2, int(seg / (24 * u)));
      for (int k = 0; k < m; ++k, ++n) {
        const float q = (k + 0.5f) / m, iq = 1 - q;
        const ImVec2 p(iq * iq * p0.x + 2 * iq * q * c.x + q * q * p1.x, iq * iq * p0.y + 2 * iq * q * c.y + q * q * p1.y);
        const ImU32 col = kBulbs[n % 4];
        const float tw = 0.7f + 0.3f * std::sin(t * 1.9f + n * 1.7f);
        const ImVec2 bulb(p.x, p.y + 4.6f * u);
        d->AddCircleFilled(bulb, 8.5f * u, Alpha(col, 0.16f * tw), 16);
        d->AddCircleFilled(bulb, 5.2f * u, Alpha(col, 0.28f * tw), 14);
        d->AddRectFilled(ImVec2(p.x - 1.3f * u, p.y), ImVec2(p.x + 1.3f * u, p.y + 2.2f * u), IM_COL32(40, 44, 40, 255));
        d->AddEllipseFilled(bulb, ImVec2(2.3f * u, 3.3f * u), col, 0, 12);
        d->AddCircleFilled(ImVec2(bulb.x - 0.7f * u, bulb.y - 1.2f * u), 0.8f * u, IM_COL32(255, 255, 255, 170), 6);
      }
    }
    if (top) Holly(d, ImVec2(a.x + 10 * u, a.y + 1 * u), u);
  }
}

void ChristmasColours(ImDrawList* d, int start) {
  if (!Christmas() || !d) return;
  const int frame = ImGui::GetFrameCount();
  std::vector<Kept> kept;
  if (frame == g_kept_frame)
    for (const Kept& k : g_kept)
      if (k.d == d) kept.push_back(k);
  std::sort(kept.begin(), kept.end(), [](const Kept& x, const Kept& y) { return x.a < y.a; });
  static std::unordered_map<ImU32, ImU32> cache;
  if (cache.size() > 8192) cache.clear();
  size_t ki = 0;
  ImDrawVert* v = d->VtxBuffer.Data;
  const int n = d->VtxBuffer.Size;
  for (int i = std::max(0, start); i < n; ++i) {
    while (ki < kept.size() && kept[ki].b <= i) ++ki;
    if (ki < kept.size() && kept[ki].a <= i) {
      i = kept[ki].b - 1;  // the whole kept range (the ranges may nest: the sort keeps the widest first enough)
      continue;
    }
    const ImU32 c = v[i].col;
    auto it = cache.find(c);
    if (it == cache.end()) it = cache.emplace(c, Season(c)).first;
    v[i].col = it->second;
  }
  g_kept.clear();
}

}  // namespace bf1943::kit
