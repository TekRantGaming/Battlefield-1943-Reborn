// The Christmas event's HUD in the game's own manner (xmas_hud.h).

#include "xmas_hud.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

#include "launcher_kit.h"

namespace bf1943::xmas_hud {
namespace {
namespace fs = std::filesystem;
constexpr float kPi = 3.14159265f;

kit::GameFont FontOf(Face f) {
  switch (f) {
    case Face::kTextSmall: return kit::GameFont::kTextMedium;
    case Face::kHeadline: return kit::GameFont::kHeadline;
    case Face::kNumbers: return kit::GameFont::kNumbers;
    default: return kit::GameFont::kText;
  }
}

int AlphaOf(ImU32 c) { return int((c >> IM_COL32_A_SHIFT) & 0xFF); }
bool Light(ImU32 c) {
  const int r = int(c & 0xFF), g = int((c >> 8) & 0xFF), b = int((c >> 16) & 0xFF);
  return r * 30 + g * 59 + b * 11 > 13000;
}

// A piece of the game's art: its place in ImGui's atlas and its size in pixels.
struct Piece {
  ImVec2 uv0, uv1;
  int w = 0, h = 0;
};
bool Get(const char* name, Piece& p) {
  const fs::path& dir = kit::MenuArtDir();
  if (dir.empty()) return false;
  return kit::ImageFileUv(dir / (std::string(name) + ".png"), p.uv0, p.uv1, p.w, p.h) && p.w > 0 && p.h > 0;
}
// The pixels [x0, x1) x [y0, y1) of a piece drawn into a..b.
void Part(ImDrawList* d, const Piece& p, float x0, float y0, float x1, float y1, ImVec2 a, ImVec2 b, ImU32 tint) {
  if (b.x <= a.x || b.y <= a.y) return;
  const float du = (p.uv1.x - p.uv0.x) / float(p.w), dv = (p.uv1.y - p.uv0.y) / float(p.h);
  d->AddImage(ImGui::GetIO().Fonts->TexRef, a, b, ImVec2(p.uv0.x + x0 * du, p.uv0.y + y0 * dv),
              ImVec2(p.uv0.x + x1 * du, p.uv0.y + y1 * dv), tint);
}
// A piece stretched across a..b in three: its first `l` and last `r` columns at the height's scale, the rest stretched.
void Three(ImDrawList* d, const Piece& p, float l, float r, ImVec2 a, ImVec2 b, ImU32 tint) {
  const float s = (b.y - a.y) / float(p.h);
  const float xl = std::min(a.x + l * s, (a.x + b.x) * 0.5f), xr = std::max(b.x - r * s, xl);
  Part(d, p, 0, 0, l, float(p.h), a, ImVec2(xl, b.y), tint);
  Part(d, p, l, 0, float(p.w) - r, float(p.h), ImVec2(xl, a.y), ImVec2(xr, b.y), tint);
  Part(d, p, float(p.w) - r, 0, float(p.w), float(p.h), ImVec2(xr, a.y), b, tint);
}

// Our wrench (the event's first HUD), until the game's is in the cache: a handle and an open ring, dark edged.
void DrawnWrench(ImDrawList* d, ImVec2 c, float s, ImU32 col) {
  const ImU32 dark = IM_COL32(12, 14, 10, 220);
  const ImVec2 head(c.x + s * 0.32f, c.y - s * 0.32f), tail(c.x - s * 0.42f, c.y + s * 0.42f);
  for (int pass = 0; pass < 2; ++pass) {
    const ImU32 k = pass ? col : dark;
    const float extra = pass ? 0.0f : s * 0.09f;
    d->AddLine(head, tail, k, s * 0.2f + extra * 2.0f);
    d->AddCircleFilled(tail, s * 0.12f + extra, k, 12);
    d->PathClear();
    d->PathArcTo(head, s * 0.24f, -kPi * 0.25f + 0.75f, -kPi * 0.25f + 2.0f * kPi - 0.75f, 20);
    d->PathStroke(k, 0, s * 0.17f + extra * 2.0f);
  }
}
}  // namespace

ImU32 WithAlpha(ImU32 c, int alpha) {
  return (c & ~IM_COL32_A_MASK) | (ImU32(std::clamp(alpha, 0, 255)) << IM_COL32_A_SHIFT);
}

ImU32 Tone(ImU32 c) {
  const int r = int(c & 0xFF), g = int((c >> 8) & 0xFF), b = int((c >> 16) & 0xFF);
  ImU32 out = kInk;
  if (b > r + 30 && b >= g) out = kBlue;
  else if (r > 200 && g > 150 && r > b + 60) out = kGold;
  else if (r > g + 70 && r > b + 70) out = kRed;
  return WithAlpha(out, AlphaOf(c));
}

Stage HudStage(const ImVec2& display) {
  Stage s;
  // Scaled to the height on a 16:9 screen or wider (the HUD in the middle), to the width on a narrower one.
  s.k = std::min(display.y / 720.0f, display.x / 1280.0f);
  s.x0 = (display.x - 1280.0f * s.k) * 0.5f, s.y0 = (display.y - 720.0f * s.k) * 0.5f;
  return s;
}

// ---- text
float Width(Face f, float cap, const std::string& t, float track) { return kit::GameTextWidth(FontOf(f), cap, t, track); }

float Text(ImDrawList* d, Face f, float cap, ImVec2 at, ImU32 col, const std::string& t, float track) {
  if (t.empty()) return 0;
  const kit::GameFont gf = FontOf(f);
  const int a = AlphaOf(col);
  // The game's edge: about a pixel at 720 lines round its 12 pixel capitals (run b21, its "... CAPTURED").
  const bool light = Light(col);
  // Ours: the edge is drawn eight times over, so that of a word that is seen through grew nearly solid and made the word grey. Each
  // copy has as much as leaves the whole as clear as the word; a solid word is as before.
  const float seen = (1 - std::pow(1 - 0.98f * float(a) / 255, 0.4f)) / 0.791f;
  const ImU32 edge = WithAlpha(light ? kShade : kHalo, int((light ? 200 : 235) * std::min(1.0f, seen)));
  const float e = std::max(1.0f, cap * 0.085f), g = e * 0.7071f;
  const ImVec2 offs[8] = {ImVec2(-e, 0), ImVec2(e, 0), ImVec2(0, -e), ImVec2(0, e),
                          ImVec2(-g, -g), ImVec2(g, -g), ImVec2(-g, g), ImVec2(g, g)};
  for (const ImVec2& o : offs) kit::GameText(d, gf, cap, ImVec2(at.x + o.x, at.y + o.y), edge, t, track);
  return kit::GameText(d, gf, cap, at, col, t, track);
}

float Centred(ImDrawList* d, Face f, float cap, float cx, float y, ImU32 col, const std::string& t, float track, float max_w) {
  float w = Width(f, cap, t, track);
  if (max_w > 0 && w > max_w) {
    const float s = max_w / w;
    // (smaller from its middle line, so a shrunk line keeps its place)
    y += cap * (1 - s) * 0.5f, cap *= s, track *= s, w = Width(f, cap, t, track);
  }
  return Text(d, f, cap, ImVec2(std::round(cx - w * 0.5f), y), col, t, track);
}

float Right(ImDrawList* d, Face f, float cap, float right, float y, ImU32 col, const std::string& t, float track) {
  const float w = Width(f, cap, t, track);
  return Text(d, f, cap, ImVec2(std::round(right - w), y), col, t, track);
}

// ---- pieces
bool Ready() {
  Piece p;
  return Get("hud_bar_home", p);
}

float Icon(ImDrawList* d, const char* name, ImVec2 c, float h, ImU32 tint, float angle) {
  Piece p;
  if (!Get(name, p)) return 0;
  const float w = h * float(p.w) / float(p.h);
  if (angle == 0) {
    d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(c.x - w * 0.5f, c.y - h * 0.5f), ImVec2(c.x + w * 0.5f, c.y + h * 0.5f),
                p.uv0, p.uv1, tint);
    return w;
  }
  const float cs = std::cos(angle), sn = std::sin(angle);
  auto at = [&](float x, float y) { return ImVec2(c.x + x * cs - y * sn, c.y + x * sn + y * cs); };
  d->AddImageQuad(ImGui::GetIO().Fonts->TexRef, at(-w * 0.5f, -h * 0.5f), at(w * 0.5f, -h * 0.5f), at(w * 0.5f, h * 0.5f),
                  at(-w * 0.5f, h * 0.5f), p.uv0, ImVec2(p.uv1.x, p.uv0.y), p.uv1, ImVec2(p.uv0.x, p.uv1.y), tint);
  return w;
}

void Wrench(ImDrawList* d, ImVec2 c, float h, ImU32 tint) {
  if (Icon(d, "hud_wrench", c, h, tint) > 0) return;
  DrawnWrench(d, c, h * 0.9f, tint == IM_COL32(255, 255, 255, 255) ? IM_COL32(236, 236, 230, 255) : tint);
}

const char* FlagIcon(int side, bool small) {
  if (side == 1) return small ? "world_flag_blue_small" : "world_flag_blue";
  if (side == 2) return small ? "world_flag_red_small" : "world_flag_red";
  return small ? "world_flag_white_small" : "world_flag_white";
}

// ---- bars
void TicketBar(ImDrawList* d, ImVec2 tl, float k, float fill, bool blue, bool flag_right, bool us_flag) {
  fill = std::clamp(fill, 0.0f, 1.0f);
  const ImVec2 br(tl.x + 180 * k, tl.y + 17 * k);
  // The well (the fill's place, its dark outline included): home x 3..158, away x 21..176, y 3..14 (hud_root_cq 371,
  // 393); the flag's place beside it.
  const float wx0 = tl.x + (flag_right ? 3 : 21) * k, wx1 = wx0 + 155 * k, wy0 = tl.y + 3 * k, wy1 = tl.y + 14 * k;
  const float fx = flag_right ? tl.x + 161 * k : tl.x + 3 * k;
  Piece frame, f, flag;
  if (!Get(flag_right ? "hud_bar_home" : "hud_bar_away", frame) || !Get(blue ? "hud_fill_blue" : "hud_fill_red", f)) {
    d->AddRectFilled(tl, br, IM_COL32(10, 10, 8, 230));
    d->AddRectFilled(ImVec2(tl.x + k, tl.y + k), ImVec2(br.x - k, br.y - k), kWhite);
    d->AddRectFilled(ImVec2(wx0, wy0), ImVec2(wx1, wy1), IM_COL32(40, 40, 38, 255));
    const float w = 155 * k * fill;
    if (w > 0.5f)
      d->AddRectFilled(flag_right ? ImVec2(wx1 - w, wy0) : ImVec2(wx0, wy0), flag_right ? ImVec2(wx1, wy1) : ImVec2(wx0 + w, wy1),
                       blue ? kBlue : kRed);
    return;
  }
  d->AddImage(ImGui::GetIO().Fonts->TexRef, tl, br, frame.uv0, frame.uv1);
  // The fill from the flag's end, its far end cut (with a dark line there, as its own edge).
  const float px = 155.0f * fill;
  if (px > 0.5f) {
    if (flag_right) {
      Part(d, f, 155.0f - px, 0, 155, 11, ImVec2(wx1 - px * k, wy0), ImVec2(wx1, wy1), IM_COL32(255, 255, 255, 255));
      if (fill < 1) d->AddRectFilled(ImVec2(wx1 - px * k, wy0), ImVec2(wx1 - px * k + k, wy1), IM_COL32(8, 8, 6, 255));
    } else {
      Part(d, f, 0, 0, px, 11, ImVec2(wx0, wy0), ImVec2(wx0 + px * k, wy1), IM_COL32(255, 255, 255, 255));
      if (fill < 1) d->AddRectFilled(ImVec2(wx0 + px * k - k, wy0), ImVec2(wx0 + px * k, wy1), IM_COL32(8, 8, 6, 255));
    }
  }
  if (Get(us_flag ? "hud_flag_us" : "hud_flag_jp", flag))
    d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(fx, wy0), ImVec2(fx + 16 * k, wy1), flag.uv0, flag.uv1);
}

void Bar(ImDrawList* d, ImVec2 a, ImVec2 b, float fill, ImU32 tint) {
  fill = std::clamp(fill, 0.0f, 1.0f);
  const float k = (b.y - a.y) / 17.0f;
  const bool own_fill = tint == kBlue || tint == kRed;
  Piece frame, f;
  if (!Get("hud_bar_home", frame) || !Get(own_fill ? (tint == kBlue ? "hud_fill_blue" : "hud_fill_red") : "hud_fill_white", f)) {
    d->AddRectFilled(a, b, IM_COL32(10, 10, 8, 230));
    d->AddRectFilled(ImVec2(a.x + k, a.y + k), ImVec2(b.x - k, b.y - k), kWhite);
    const ImVec2 w0(a.x + 3 * k, a.y + 3 * k), w1(b.x - 3 * k, a.y + 14 * k);
    d->AddRectFilled(w0, w1, IM_COL32(40, 40, 38, 255));
    if (fill > 0) d->AddRectFilled(w0, ImVec2(w0.x + (w1.x - w0.x) * fill, w1.y), tint);
    return;
  }
  // The frame without its flag's place: its left end (x 0..4), the well's run stretched (4..157), the well's right
  // outline and the frame's right end (157..159 and 177..180).
  Part(d, frame, 0, 0, 4, 17, a, ImVec2(a.x + 4 * k, b.y), IM_COL32(255, 255, 255, 255));
  Part(d, frame, 4, 0, 157, 17, ImVec2(a.x + 4 * k, a.y), ImVec2(b.x - 5 * k, b.y), IM_COL32(255, 255, 255, 255));
  Part(d, frame, 157, 0, 159, 17, ImVec2(b.x - 5 * k, a.y), ImVec2(b.x - 3 * k, b.y), IM_COL32(255, 255, 255, 255));
  Part(d, frame, 177, 0, 180, 17, ImVec2(b.x - 3 * k, a.y), b, IM_COL32(255, 255, 255, 255));
  const float x0 = a.x + 3 * k, x1 = b.x - 4 * k, y0 = a.y + 3 * k, y1 = a.y + 14 * k;
  const float x = x0 + (x1 - x0) * fill;
  if (x - x0 > 0.5f) {
    const ImU32 t = own_fill ? IM_COL32(255, 255, 255, 255) : tint;
    Part(d, f, 0, 0, 1, 11, ImVec2(x0, y0), ImVec2(std::min(x, x0 + k), y1), t);
    if (x > x0 + 2 * k) Part(d, f, 1, 0, 154, 11, ImVec2(x0 + k, y0), ImVec2(x - k, y1), t);
    if (x > x0 + k) Part(d, f, 154, 0, 155, 11, ImVec2(x - k, y0), ImVec2(x, y1), t);
  }
}

void TagBar(ImDrawList* d, ImVec2 c, float w, float fill, ImU32 tint) {
  fill = std::clamp(fill, 0.0f, 1.0f);
  // The name tag's frame: a light outline 100 x 8 in a 108 x 16 picture (x 4..103, y 4..11), its fill a white block.
  const float k = w / 100.0f, h = 16 * k, x0 = c.x - 54 * k, y0 = c.y - h * 0.5f;
  Piece frame, f;
  const ImVec2 in0(x0 + 5 * k, y0 + 5 * k), in1(x0 + 103 * k, y0 + 11 * k);
  if (!Get("world_tag_frame", frame) || !Get("world_tag_fill", f)) {
    d->AddRect(ImVec2(x0 + 3 * k, y0 + 3 * k), ImVec2(x0 + 105 * k, y0 + 13 * k), IM_COL32(10, 10, 8, 200), 0, 0, k);
    d->AddRect(ImVec2(x0 + 4 * k, y0 + 4 * k), ImVec2(x0 + 104 * k, y0 + 12 * k), kWhite, 0, 0, k);
    if (fill > 0) d->AddRectFilled(in0, ImVec2(in0.x + (in1.x - in0.x) * fill, in1.y), tint);
    return;
  }
  d->AddRectFilled(in0, in1, IM_COL32(10, 10, 8, 120));  // (the empty part a little dark, as behind the game's tags)
  if (fill > 0) Part(d, f, 4, 3, 63, 13, in0, ImVec2(in0.x + (in1.x - in0.x) * fill, in1.y), tint);
  Three(d, frame, 6, 6, ImVec2(x0, y0), ImVec2(x0 + 108 * k, y0 + h), IM_COL32(255, 255, 255, 255));
}

// ---- plates
// Ours: the rows of the brush stroke that a plate shows. The picture had 88 rows once and has 76 now: with the old numbers a
// plate read ten rows of its neighbour in the atlas, and pieces of letters stood along its foot.
float FirstRow(const Piece& p) { return p.h >= 86 ? 10.0f : 2.0f; }
float LastRow(const Piece& p) { return p.h >= 86 ? 86.0f : float(p.h - 2); }

void Plate(ImDrawList* d, ImVec2 a, ImVec2 b, bool opaque, int alpha) {
  const ImU32 core = IM_COL32(10, 10, 8, 255);
  Piece p;
  if (!Get("brush_bar", p)) {
    d->AddRectFilled(a, b, WithAlpha(core, alpha));
    return;
  }
  const float h = b.y - a.y;
  if (opaque) d->AddRectFilled(ImVec2(a.x + h * 0.1f, a.y + h * 0.08f), ImVec2(b.x - h * 0.1f, b.y - h * 0.08f), core);
  // (the stroke's solid rows are 18 to 80 of its 88; its ragged top and foot reach a little past a..b)
  Part(d, p, 0, FirstRow(p), float(p.w), LastRow(p), ImVec2(a.x, a.y - h * 0.08f), ImVec2(b.x, b.y + h * 0.06f), WithAlpha(IM_COL32(255, 255, 255, 255), alpha));
}

void PlateQuad(ImDrawList* d, const ImVec2 q[4], bool opaque) {
  const ImU32 core = IM_COL32(10, 10, 8, 255);
  Piece p;
  if (opaque || !Get("brush_bar", p)) d->AddQuadFilled(q[0], q[1], q[2], q[3], core);
  if (!Get("brush_bar", p)) return;
  const float du = (p.uv1.x - p.uv0.x), dv = (p.uv1.y - p.uv0.y) / float(p.h);
  const ImVec2 t0(p.uv0.x, p.uv0.y + FirstRow(p) * dv), t1(p.uv0.x + du, p.uv0.y + LastRow(p) * dv);
  // (a little past the quad top and foot, as Plate)
  auto out = [&](ImVec2 a, ImVec2 b, float t) { return ImVec2(a.x + (a.x - b.x) * t, a.y + (a.y - b.y) * t); };
  const ImVec2 a = out(q[0], q[3], 0.08f), b = out(q[1], q[2], 0.08f), c = out(q[2], q[1], 0.06f), e = out(q[3], q[0], 0.06f);
  d->AddImageQuad(ImGui::GetIO().Fonts->TexRef, a, b, c, e, t0, ImVec2(t1.x, t0.y), t1, ImVec2(t0.x, t1.y));
}

// ---- banners
float Banner(ImDrawList* d, float cx, float y, float u, const std::string& title, const std::string& line, ImU32 colour,
             int alpha, float max_w) {
  const ImU32 tc = WithAlpha(Tone(colour), alpha * AlphaOf(colour) / 255);
  const float tcap = 26 * u, lcap = 11.5f * u;
  Centred(d, Face::kHeadline, tcap, cx, y, tc, title, 1.0f * u, max_w);
  float h = tcap + 8 * u;
  if (!line.empty()) {
    Centred(d, Face::kText, lcap, cx, y + h, WithAlpha(kInk, alpha), line, 0.3f * u, max_w);
    h += lcap + 4 * u;
  }
  return h;
}

// ---- markers
void MarkerOn(ImDrawList* d, ImVec2 at, float u, const char* icon, ImU32 tint, const std::string& text, float h) {
  if (h <= 0) h = 18 * u;
  if (Icon(d, icon, at, h, tint) <= 0) {  // (ours: a diamond)
    const float s = h * 0.38f;
    d->AddQuadFilled(ImVec2(at.x, at.y - s), ImVec2(at.x + s, at.y), ImVec2(at.x, at.y + s), ImVec2(at.x - s, at.y), tint);
    d->AddQuad(ImVec2(at.x, at.y - s), ImVec2(at.x + s, at.y), ImVec2(at.x, at.y + s), ImVec2(at.x - s, at.y),
               IM_COL32(10, 10, 10, 200), 1.5f * u);
  }
  if (!text.empty()) Centred(d, Face::kTextSmall, 8.5f * u, at.x, at.y + h * 0.5f + 2 * u, WithAlpha(kWhite, AlphaOf(tint)), text, 0.3f * u);
}

void MarkerEdge(ImDrawList* d, ImVec2 c, ImVec2 dir, float u, ImU32 tint, const std::string& text) {
  // The game's arrow (it points up in its picture) turned to the place.
  const float angle = std::atan2(dir.x, -dir.y), h = 30 * u;
  if (Icon(d, "world_arrow", c, h, tint, angle) <= 0) {
    const ImVec2 side(-dir.y, dir.x);
    const float s = 13 * u;
    d->AddTriangleFilled(ImVec2(c.x + dir.x * s, c.y + dir.y * s),
                         ImVec2(c.x - dir.x * s * 0.6f + side.x * s * 0.7f, c.y - dir.y * s * 0.6f + side.y * s * 0.7f),
                         ImVec2(c.x - dir.x * s * 0.6f - side.x * s * 0.7f, c.y - dir.y * s * 0.6f - side.y * s * 0.7f), tint);
  }
  if (!text.empty())
    Centred(d, Face::kTextSmall, 8.5f * u, c.x - dir.x * 26 * u, c.y - dir.y * 26 * u - 5 * u, WithAlpha(kWhite, AlphaOf(tint)),
            text, 0.3f * u);
}

}  // namespace bf1943::xmas_hud
