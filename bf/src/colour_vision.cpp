// Colour vision (colour_vision.h): the setting, the correction filter sent to NativeXRenderer (D1211), and the game's
// team colours swapped for the chosen palette where the game draws them: its map icons' tint (flash_mouse.cpp's hook
// on sub_8241FA58), its text's colour word (clan_tag_colours.cpp's hook on sub_826AB588), the capture point flags in
// its icon atlas (hud_glyphs.cpp's patcher), and the squad's colour (squad_colors.cpp takes the palette's squad colour
// as one of its choices). With the setting off nothing here runs past a cvar read.

#include "colour_vision.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>

REXCVAR_DECLARE(bool, server);
REXCVAR_DEFINE_STRING(bf_colour_vision, "off", "BF1943",
                      "Colour vision: off, protanopia, deuteranopia or tritanopia. The HUD's team, squad and flag "
                      "colours in a palette made for it, and the correction filter (bf_colour_filter_strength)");
REXCVAR_DEFINE_INT32(bf_colour_filter_strength, 0, "BF1943",
                     "Colour vision's correction filter over the whole picture, 0 (off) to 100 percent; only with "
                     "bf_colour_vision set");

namespace bf1943::cv {

static_assert(kPalettes[kProtanopia][kSquad].role == kSquad && kPalettes[kDeuteranopia][kEnemy].role == kEnemy &&
                  kPalettes[kTritanopia][kFriendly].role == kFriendly,
              "kPalettes lists each palette's roles in Role order");

namespace {

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i));
}
float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t v = Load32(base, a);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void StoreF(uint8_t* base, uint32_t a, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  Store32(base, a, v);
}
bool Plausible(uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); }

Vision FromCvar() {
  if (REXCVAR_GET(server)) return kOff;
  const std::string v = REXCVAR_GET(bf_colour_vision);
  if (v == "protanopia") return kProtanopia;
  if (v == "deuteranopia") return kDeuteranopia;
  if (v == "tritanopia") return kTritanopia;
  return kOff;
}

// 0xRRGGBB as 0..1 floats.
void Floats(uint32_t rgb, float (&out)[3]) {
  out[0] = float((rgb >> 16) & 255) / 255.0f, out[1] = float((rgb >> 8) & 255) / 255.0f,
  out[2] = float(rgb & 255) / 255.0f;
}
bool Near(uint32_t a, uint32_t b, int tolerance) {
  for (int s = 0; s < 24; s += 8)
    if (std::abs(int((a >> s) & 255) - int((b >> s) & 255)) > tolerance) return false;
  return true;
}

}  // namespace

Vision Chosen() { return FromCvar(); }
bool Recolouring() { return FromCvar() != kOff; }
uint32_t Colour(Role role) {
  const Vision v = FromCvar();
  return v == kOff ? kGameColours[role].rgb : kPalettes[v][role].rgb;
}

// From the pad hook (auto_join.cpp), each frame: the correction filter to the renderer when the setting or the
// strength changes (and once at the start), as I + s (M - I).
void Tick() {
  static Vision sent = kVisionCount;
  static int sent_strength = -1;
  const Vision v = FromCvar();
  const int strength = v == kOff ? 0 : std::clamp(int(REXCVAR_GET(bf_colour_filter_strength)), 0, 100);
  if (v == sent && strength == sent_strength) return;
  if (v != sent)
    REXLOG_INFO("BF colour vision: {} (palette: friendly #{:06X}, enemy #{:06X}, squad #{:06X})",
                v == kOff ? "off" : v == kProtanopia ? "protanopia" : v == kDeuteranopia ? "deuteranopia" : "tritanopia",
                Colour(kFriendly), Colour(kEnemy), Colour(kSquad));
  sent = v, sent_strength = strength;
  const float s = float(strength) / 100.0f;
  float m[9];
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) {
      const float id = r == c ? 1.0f : 0.0f;
      m[r * 3 + c] = id + s * (kFilters[v][r][c] - id);
    }
  native_x_renderer::SetColourFilter(m);
}

// The game's map icon tints (sub_8241FA58's r4, four floats, a copy for this draw): its friendly blue and enemy red
// (run probe1: friendly 0.255 0.427 0.667; the enemy's the names' red) drawn in the palette's.
void MapIcon(uint8_t* base, uint32_t vec) {
  const Vision v = FromCvar();
  if (v == kOff || !Plausible(vec)) return;
  const float r = LoadF(base, vec), g = LoadF(base, vec + 4), b = LoadF(base, vec + 8);
  for (const Role role : {kFriendly, kEnemy}) {
    float game[3];
    Floats(kGameColours[role].rgb, game);
    if (std::fabs(r - game[0]) > 0.02f || std::fabs(g - game[1]) > 0.02f || std::fabs(b - game[2]) > 0.02f) continue;
    float to[3];
    Floats(kPalettes[v][role].rgb, to);
    for (int c = 0; c < 3; ++c) StoreF(base, vec + 4 * c, to[c]);
    return;
  }
}

// A text run about to be drawn (the text renderer at r3, its colour word at +192: A, B, G, R from the top byte): the
// game's friendly blue or enemy red as the palette's, keeping the run's alpha. Returns the word to put back after it
// (0 and false when it was left alone).
bool TextColour(uint8_t* base, uint32_t renderer, uint32_t& restore) {
  const Vision v = FromCvar();
  if (v == kOff || !Plausible(renderer)) return false;
  const uint32_t word = Load32(base, renderer + 192);
  const uint32_t rgb = (word & 0xFF) << 16 | (word & 0xFF00) | ((word >> 16) & 0xFF);
  for (const Role role : {kFriendly, kEnemy}) {
    if (!Near(rgb, kGameColours[role].rgb, 3)) continue;
    const uint32_t to = kPalettes[v][role].rgb;
    Store32(base, renderer + 192,
            (word & 0xFF000000u) | (to & 0xFF) << 16 | (to & 0xFF00) | ((to >> 16) & 0xFF));
    restore = word;
    return true;
  }
  return false;
}

TeamSwap TeamSwapNow() {
  TeamSwap s;
  const Vision now = FromCvar();
  for (int r = 0; r < 2; ++r) {
    s.to_rgb[r] = now == kOff ? kGameColours[r].rgb : kPalettes[now][r].rgb;
    Floats(s.to_rgb[r], s.to[r]);
  }
  for (int v = 0; v < kVisionCount; ++v)
    for (int r = 0; r < 2; ++r) {
      const uint32_t rgb = v == 0 ? kGameColours[r].rgb : kPalettes[v][r].rgb;
      if (rgb == s.to_rgb[r] || s.n >= 8) continue;
      s.from_rgb[s.n] = rgb, s.role[s.n] = r;
      Floats(rgb, s.from[s.n]);
      ++s.n;
    }
  return s;
}

int SwapTeamAt(uint8_t* base, uint32_t at, const TeamSwap& s) {
  const uint32_t w0 = Load32(base, at);
  // A Flash colour word, alpha 0xFF only. Not 0x00 as squad_colors.cpp's squad value: 0x00AA4941 is the integer
  // 11159873, a size or a count as likely as a colour; run b_on (the Reborn benchmark, Iwo Jima) hung 47 s after the
  // scan took 12 such words with JobManager3 spinning. 0xFF...... is a NaN as a float and below -11 million as an
  // integer: only ever a colour.
  if ((w0 >> 24) == 0xFF) {
    for (int i = 0; i < s.n; ++i)
      if ((w0 & 0xFFFFFFu) == s.from_rgb[i]) {
        Store32(base, at, (w0 & 0xFF000000u) | s.to_rgb[s.role[i]]);
        return 2;
      }
  }
  float f0;
  std::memcpy(&f0, &w0, 4);
  constexpr float kTol = 0.0006f;  // the game's 0.255 0.427 0.667 (65/255 109/255 170/255 to three places; within 0.00045)
  for (int i = 0; i < s.n; ++i) {
    if (!(std::fabs(f0 - s.from[i][0]) <= kTol)) continue;
    if (!(std::fabs(LoadF(base, at + 4) - s.from[i][1]) <= kTol) ||
        !(std::fabs(LoadF(base, at + 8) - s.from[i][2]) <= kTol))
      continue;
    for (int c = 0; c < 3; ++c) StoreF(base, at + 4 * c, s.to[s.role[i]][c]);
    return 1;
  }
  return 0;
}

// The icon atlas's blue and red flags (R, G, B, A rows `width` texels wide, `s` times the game's size) in the
// palette's friendly and enemy colours. Each texel of a flag is taken as a mix of grey and the flag's own colour (the
// mean of its most coloured texels), least squares, and drawn as the same mix of grey and the palette's colour: its
// shading, its white and its dark edge stay as they were.
int RecolourFlags(std::vector<uint8_t>& rgba, uint32_t width, int s) {
  const Vision v = FromCvar();
  if (v == kOff) return 0;
  struct Area {
    int x, y, w, h;
    Role role;
  };
  // capture_points.cpp's kBig and kSmall: the HUD row's 32 x 32 flags and the maps' 20 x 14 ones.
  static constexpr Area kAreas[] = {{328, 32, 32, 32, kFriendly}, {241, 212, 32, 32, kEnemy},
                                    {352, 136, 20, 14, kFriendly}, {373, 72, 20, 14, kEnemy}};
  int done = 0;
  for (const Area& a : kAreas) {
    auto texel = [&](int x, int y) { return &rgba[(size_t(a.y * s + y) * width + size_t(a.x * s + x)) * 4]; };
    auto chroma = [](const uint8_t* t) { return float(std::max({t[0], t[1], t[2]}) - std::min({t[0], t[1], t[2]})); };
    float most = 0;
    for (int y = 0; y < a.h * s; ++y)
      for (int x = 0; x < a.w * s; ++x)
        if (const uint8_t* t = texel(x, y); t[3] > 128) most = std::max(most, chroma(t));
    if (most < 24) continue;
    double sum[3] = {}, n = 0;
    for (int y = 0; y < a.h * s; ++y)
      for (int x = 0; x < a.w * s; ++x)
        if (const uint8_t* t = texel(x, y); t[3] > 128 && chroma(t) >= 0.6f * most)
          for (int c = 0; c < 3; ++c) sum[c] += t[c], n += c == 0;
    float ref[3], to[3];
    for (int c = 0; c < 3; ++c) ref[c] = float(sum[c] / n) / 255.0f;
    Floats(kPalettes[v][a.role].rgb, to);
    // Lightness kept: the palette's colour scaled to the flag colour's luma, so a dark flag stays as dark.
    const float luma_ref = 0.2126f * ref[0] + 0.7152f * ref[1] + 0.0722f * ref[2];
    const float luma_to = 0.2126f * to[0] + 0.7152f * to[1] + 0.0722f * to[2];
    const float k = luma_to > 0 ? std::clamp(luma_ref / luma_to, 0.6f, 1.6f) : 1.0f;
    for (float& c : to) c *= k;
    // The basis: grey (1, 1, 1) and the flag's colour; the normal equations once.
    const float ww = 3, wr = ref[0] + ref[1] + ref[2], rr = ref[0] * ref[0] + ref[1] * ref[1] + ref[2] * ref[2];
    const float det = ww * rr - wr * wr;
    if (std::fabs(det) < 1e-4f) continue;
    for (int y = 0; y < a.h * s; ++y)
      for (int x = 0; x < a.w * s; ++x) {
        uint8_t* t = texel(x, y);
        if (t[3] == 0) continue;
        const float c[3] = {t[0] / 255.0f, t[1] / 255.0f, t[2] / 255.0f};
        const float cw = c[0] + c[1] + c[2], cr = c[0] * ref[0] + c[1] * ref[1] + c[2] * ref[2];
        const float share = (ww * cr - wr * cw) / det;
        if (share <= 0) continue;  // no part of the flag's colour (white, black, another colour)
        for (int i = 0; i < 3; ++i)
          t[i] = uint8_t(std::clamp((c[i] + share * (to[i] - ref[i])) * 255.0f + 0.5f, 0.0f, 255.0f));
      }
    ++done;
  }
  return done;
}

}  // namespace bf1943::cv
