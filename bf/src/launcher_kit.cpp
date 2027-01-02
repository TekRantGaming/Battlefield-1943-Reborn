// The launcher's Version 1 look and its button glyphs (launcher_kit.h).

#include "launcher_kit.h"
#include <bf/reborn/menu_scene.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <vector>

#include <imgui_internal.h>
#include <bf/reborn/smaller_picture.h>
#include <bf/reborn/split_screen.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/image_decode.h>

#include "lang.h"
#include "picture_decode.h"

// The stamp on every launcher page, BF's main menu and its pause (TekRantGaming, 8 Nov 2026); a release build can leave it
// off by default (BF_NO_PLAYTEST_WATERMARK).
#if defined(BF_NO_PLAYTEST_WATERMARK)
REXCVAR_DEFINE_BOOL(bf_playtest_watermark, false, "BF1943", "The EARLY PLAYTEST stamp on our menus");
#else
REXCVAR_DEFINE_BOOL(bf_playtest_watermark, true, "BF1943", "The EARLY PLAYTEST stamp on our menus");
#endif
// The playtest's note on the stats, medals and leaderboards (TekRantGaming, 22 Dec 2026: "we should have a note we are still
// in playtesting the stats are not final and could be reset at anytime"); off with the stamp after the playtest.
#if defined(BF_NO_PLAYTEST_WATERMARK)
REXCVAR_DEFINE_BOOL(bf_playtest_stats_notice, false, "BF1943", "The playtest's note on the stats pages");
#else
REXCVAR_DEFINE_BOOL(bf_playtest_stats_notice, true, "BF1943", "The playtest's note on the stats pages");
#endif

namespace bf1943 {
std::string PadFamily();  // game_menu.cpp: the controller in use
}  // namespace bf1943

namespace bf1943::kit {

namespace fs = std::filesystem;

namespace {
Fonts g_fonts;
fs::path g_glyph_dir;
}  // namespace

const Fonts& GetFonts() { return g_fonts; }

// Japanese (lang.h, 1 Dec 2026): none of our Latin fonts has it, so a Japanese font is merged into each of them and
// ImGui (1.92, glyphs made as they are needed) takes from it whatever the Latin font lacks. Ours first, Noto Sans JP
// (SIL OFL, fonts\NotoSansJP-*.otf, shipped beside the exe on Windows and Linux alike), else the PC's own.
namespace {
struct JapaneseFont {
  fs::path path;
  int index = 0;  // a collection's font (.ttc)
};
JapaneseFont FindJapanese(const fs::path& exe_dir, bool bold) {
  std::error_code ec;
  const fs::path ours = exe_dir / "fonts" / (bold ? "NotoSansJP-Bold.otf" : "NotoSansJP-Medium.otf");
  if (fs::exists(ours, ec)) return {ours, 0};
  const fs::path other = exe_dir / "fonts" / (bold ? "NotoSansJP-Medium.otf" : "NotoSansJP-Bold.otf");
  if (fs::exists(other, ec)) return {other, 0};
#if defined(_WIN32)
  for (const char* f : bold ? std::initializer_list<const char*>{"YuGothB.ttc", "meiryob.ttc", "meiryo.ttc", "msgothic.ttc"}
                            : std::initializer_list<const char*>{"YuGothM.ttc", "meiryo.ttc", "msgothic.ttc"}) {
    const fs::path p = fs::path("C:\\Windows\\Fonts") / f;
    if (fs::exists(p, ec)) return {p, 0};
  }
#else
  // The distribution's own, by file name (Noto Sans CJK, Source Han Sans, VL Gothic, IPA Gothic), searched once.
  static const std::vector<fs::path> found = [] {
    std::vector<fs::path> out(2);
    static const char* kBold[] = {"NotoSansCJK-Bold.ttc", "NotoSansCJKjp-Bold.otf", "SourceHanSans-Bold.ttc"};
    static const char* kRegular[] = {"NotoSansCJK-Medium.ttc", "NotoSansCJK-Regular.ttc", "NotoSansCJKjp-Regular.otf",
                                     "SourceHanSans-Regular.ttc", "VL-Gothic-Regular.ttf", "ipag.ttf", "ipagp.ttf"};
    std::error_code e;
    for (fs::recursive_directory_iterator it("/usr/share/fonts", fs::directory_options::skip_permission_denied, e), end;
         !e && it != end; it.increment(e)) {
      const std::string name = it->path().filename().string();
      for (const char* n : kBold)
        if (name == n && out[1].empty()) out[1] = it->path();
      for (const char* n : kRegular)
        if (name == n && out[0].empty()) out[0] = it->path();
    }
    if (out[1].empty()) out[1] = out[0];
    if (out[0].empty()) out[0] = out[1];
    return out;
  }();
  if (!found[bold ? 1 : 0].empty()) {
    // Noto Sans CJK's collections hold JP first.
    return {found[bold ? 1 : 0], 0};
  }
#endif
  return {};
}
}  // namespace

void MergeJapanese(ImFontAtlas* atlas, const fs::path& exe_dir, ImFont* into, float size, bool bold, float scale, float drop) {
  if (!atlas || !into || atlas->Fonts.empty() || atlas->Fonts.back() != into) return;  // only into the font just added
  static int logged = 0;
  const JapaneseFont jf = FindJapanese(exe_dir, bold);
  if (jf.path.empty()) {
    if (!logged++) REXLOG_WARN("BF menu fonts: no Japanese font (fonts\\NotoSansJP-*.otf missing, none on the PC)");
    return;
  }
  ImFontConfig cfg;
  cfg.MergeMode = true;
  cfg.FontNo = ImU32(jf.index);
  // Noto's glyphs fill more of their em than Oswald's capitals: a little smaller (`scale` of the size), and down onto
  // the Latin font's line (`drop` of the size); a typewriter face (wide line gap) takes them at full size.
  cfg.GlyphOffset = ImVec2(0, size * drop);
  atlas->AddFontFromFileTTF(jf.path.string().c_str(), size * scale, &cfg);
  if (logged++ < 2) REXLOG_INFO("BF menu fonts: Japanese from {}", jf.path.string());
}

void LoadFonts(ImFontAtlas* atlas, const fs::path& exe_dir, ImFont* ui, ImFont* ui_bold) {
  auto add = [&](const fs::path& p, float size) -> ImFont* {
    std::error_code ec;
    if (!fs::exists(p, ec)) return nullptr;
    ImFont* f = atlas->AddFontFromFileTTF(p.string().c_str(), size);
    MergeJapanese(atlas, exe_dir, f, size, true);
    return f;
  };
  const fs::path ours = exe_dir / "fonts";
#if defined(_WIN32)
  const fs::path stencil = "C:\\Windows\\Fonts\\STENCIL.TTF", courier = "C:\\Windows\\Fonts\\courbd.ttf";
#elif defined(__APPLE__)
  const fs::path stencil;  // macOS has no Stencil
  const fs::path courier = "/System/Library/Fonts/Supplemental/Courier New Bold.ttf";
#else
  const fs::path stencil = "/usr/share/fonts/STENCIL.TTF", courier = "/usr/share/fonts/courbd.ttf";
#endif
  for (const char* f : {"BigShouldersStencilDisplay-Black.ttf", "BigShouldersStencilDisplay-ExtraBold.ttf",
                        "BigShouldersStencilDisplay-Bold.ttf"})
    if (!g_fonts.stencil) g_fonts.stencil = add(ours / f, 64);
  const char* stencil_from = "Big Shoulders Stencil Display";
  if (!g_fonts.stencil && (g_fonts.stencil = add(stencil, 64))) {
    g_fonts.stencil_squeeze = 0.74f, stencil_from = "Windows' Stencil, narrowed";
  }
  if (!g_fonts.stencil) g_fonts.stencil = ui_bold, stencil_from = "Oswald Bold";
  auto add_typed = [&](const fs::path& p, float size) -> ImFont* {
    std::error_code ec;
    if (!fs::exists(p, ec)) return nullptr;
    ImFont* f = atlas->AddFontFromFileTTF(p.string().c_str(), size);
    MergeJapanese(atlas, exe_dir, f, size, true, 1.0f, 0.1f);
    return f;
  };
  g_fonts.typed = add_typed(ours / "SpecialElite-Regular.ttf", 26);
  const char* typed_from = "Special Elite";
  if (!g_fonts.typed && (g_fonts.typed = add_typed(courier, 26))) typed_from = "Courier New Bold";
  if (!g_fonts.typed) g_fonts.typed = ui, typed_from = "Oswald";
  g_fonts.ui = ui, g_fonts.ui_bold = ui_bold;
  REXLOG_INFO("BF launcher fonts: headings {}, captions {}", stencil_from, typed_from);
  g_glyph_dir = exe_dir / "glyphs";
}

// ImGui 1.92 makes each font's glyphs at the size asked for, times that font's CurrentRasterizerDensity. ImGui sets
// that density from the window's framebuffer scale only for the font it has current (PushFont, Begin); a font only
// ever drawn through ImDrawList::AddText, as all of ours are, kept its ImFontConfig's 1.0. So with Windows display
// scaling at S, every menu letter was made at 1/S of the pixels it covers and stretched (23 Nov 2026: TekRantGaming's
// 3840 x 2160 display at 250%; a 1080p laptop at 150% the same, less so). At 100% nothing changes.
void MatchTextToDisplay(ImGuiIO& io) {
  float density = io.DisplayFramebufferScale.x > 0 ? io.DisplayFramebufferScale.x : 1.0f;
#if defined(BF_DEV_TOOLS)
  // Before and after pictures from one build on one display: BF_DEV_TEXT_DENSITY=old draws as before this fix;
  // =<percent> draws as before on a display scaled that much (the raster 100/percent of the pixels covered).
  static const float dev = [] {
    const char* v = std::getenv("BF_DEV_TEXT_DENSITY");
    if (!v || !*v) return 0.0f;
    if (std::strcmp(v, "old") == 0) return -1.0f;
    return float(std::atof(v));
  }();
  if (dev < 0) density = 1.0f;
  else if (dev > 0) density = std::max(0.25f, density * 100.0f / dev);
#endif
  density = std::clamp(density, 0.25f, 4.0f);
  for (ImFont* f : io.Fonts->Fonts)
    if (f->CurrentRasterizerDensity != density) f->CurrentRasterizerDensity = density;
#if defined(BF_DEV_TOOLS)
  // The cost: glyphs made at the real size take more of the font texture (the log, when it grows).
  static int atlas_w = 0, atlas_h = 0;
  if (const ImTextureData* tex = io.Fonts->TexData; tex && (tex->Width != atlas_w || tex->Height != atlas_h)) {
    atlas_w = tex->Width, atlas_h = tex->Height;
    REXLOG_INFO("BF menu text: font texture {} x {} (glyphs made at {:.2f}x)", atlas_w, atlas_h, density);
  }
#endif
}

void SetGlyphDir(const fs::path& dir) { g_glyph_dir = dir; }

bool WatermarkOn() { return REXCVAR_GET(bf_playtest_watermark); }
bool StatsNoticeOn() { return REXCVAR_GET(bf_playtest_stats_notice); }

// ---- text

namespace {
// Vertices added since `start` scaled along x round x0 (the stencil stand in, narrowed).
void ScaleX(ImDrawList* d, int start, float x0, float f) {
  if (f == 1) return;
  for (int i = start; i < d->VtxBuffer.Size; ++i) d->VtxBuffer[i].pos.x = x0 + (d->VtxBuffer[i].pos.x - x0) * f;
}
// ImDrawList::AddText starts its text at a whole pixel of the window's logical size (IM_TRUNC). With Windows display
// scaling that is up to 2.5 real pixels at 250%, so letters drawn one at a time (letter spacing) landed unevenly
// ("SC REEN"), which the stretched lettering used to blur away. The text's vertices are moved back to where it was
// asked for, on the display's own pixel (the glyphs are made at that density: MatchTextToDisplay).
void TextAt(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const char* t, float wrap = 0) {
  const int start = d->VtxBuffer.Size;
  d->AddText(f, size, at, col, t, nullptr, wrap);
  const float dens = f && f->CurrentRasterizerDensity > 0 ? f->CurrentRasterizerDensity : 1.0f;
  const float dx = std::round(at.x * dens) / dens - std::floor(at.x);
  const float dy = std::round(at.y * dens) / dens - std::floor(at.y);
  if (dx == 0 && dy == 0) return;
  for (int i = start; i < d->VtxBuffer.Size; ++i) d->VtxBuffer[i].pos.x += dx, d->VtxBuffer[i].pos.y += dy;
}
size_t CharLen(const std::string& t, size_t i) {
  size_t n = 1;
  while (i + n < t.size() && (static_cast<unsigned char>(t[i + n]) & 0xC0) == 0x80) ++n;
  return n;
}
}  // namespace

float TypedScale(ImFont* f, float size);
void PixelText(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const char* t) {
  if (const float k = TypedScale(f, size); k != 1.0f) at.y -= size * (k - 1.0f) * 0.6f, size *= k;  // as Spaced
  TextAt(d, f, size, at, col, t);
}

void AddText(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const char* t, const char* end, float wrap) {
  if (!d || !t) return;
  if (const float k = TypedScale(f, size); k != 1.0f) at.y -= size * (k - 1.0f) * 0.6f, size *= k;
  d->AddText(f, size, at, col, t, end, wrap);
}

namespace {
float RawTextWidth(ImFont* f, float size, const std::string& t) {
  if (!f) return 0;
  return f->CalcTextSizeA(size, FLT_MAX, 0, t.c_str()).x;
}
}  // namespace

float TextWidth(ImFont* f, float size, const std::string& t) {
  size *= TypedScale(f, size);
  if (!f) return 0;
  return f->CalcTextSizeA(size, FLT_MAX, 0, t.c_str()).x;
}

// 13 Nov 2026 ("increase size of that small font scale across all menu so it's more readable"): the typed font's
// small sizes (captions, values, eyebrows: up to 10 of the 720 line stage's units) are drawn a quarter larger,
// everywhere it is measured or drawn through these functions, so what is laid out by its width still fits it.
// Pull request 16 drew the typed font's small sizes a quarter larger here. 0.4.1 had already made those captions
// larger where they are drawn (6c7b28f, TekRantGaming's own request), so both together drew them larger twice: kept at
// 1, the call sites' sizes are the ones that count.
//
// 17 Dec 2026 (TekRantGaming: "the entire user interface has always suffered from hard to read texts"): the new UI's
// small text, every font, is drawn larger the smaller it is, toward 14 of the stage's units (21 px at 1080p): a
// caption of 9.5 is drawn at 11.8, a note of 11 at 12.8, a line of 14 and up as set. Text is already made at the
// display's own pixel density (MatchTextToDisplay); this is its size against the screen, read from a sofa. Applied
// wherever the kit measures and draws text (PixelText, TextWidth, Spaced, SpacedWidth, Wrapped), so what is laid out
// by its measured width still fits.
float TypedScale(ImFont* f, float size) {
  if (!kNewUi || !f || size <= 0) return 1.0f;
  const ImVec2 ds = ImGui::GetIO().DisplaySize;
  const float u = std::max(0.1f, std::min(ds.y / 720.0f, ds.x / 1280.0f));
  // Ours: in a split screen the stage has three quarters of its size, and a caption of 1080p came out 9 pixels high. A
  // half that has fewer than 900 lines for the stage's 720 lifts its small text further, up to 18 units. Not the typed
  // captions: they are wide, and ran into the headings in German.
  float floor = 14.0f;
  if (f != g_fonts.typed && (bf::reborn::split_screen::first() || bf::reborn::split_screen::second())) {
    const float pixels = u * std::max(0.25f, ImGui::GetIO().DisplayFramebufferScale.x);
    floor += 4.0f * std::clamp((1.25f - pixels) * 2.0f, 0.0f, 1.0f);
  }
  const float units = size / u;
  if (units >= floor) return 1.0f;
  return (floor - (floor - units) * 0.5f) / units;
}

// Japanese (lang.h) in letter spaced text: almost no added spacing (its glyphs are square and already apart), never
// narrowed with the stencil stand in (its glyphs are not the stencil's), and in the typewriter captions a little
// larger, as tall as their capitals.
namespace {
float WideSqueeze(ImFont* f, const std::string& t) {
  if (f != g_fonts.stencil) return 1.0f;
  return lang::NeedsWideFont(t) ? 1.0f : g_fonts.stencil_squeeze;
}
}  // namespace

namespace {
int g_keep_case = 0;
}  // namespace
KeepCase::KeepCase() { ++g_keep_case; }
KeepCase::~KeepCase() { --g_keep_case; }

float SpacedWidth(ImFont* f, float size, const std::string& t_in, float track) {
  // The new UI's typed captions: sentence case, the letters not spread (docs/UI-REVAMP.md).
  const bool typed_new = kNewUi && f == g_fonts.typed;
  if (typed_new && g_keep_case) track *= 0.15f;
  const bool sentence_case = typed_new && !g_keep_case;
  const std::string sentence = sentence_case ? Sentence(t_in) : std::string();
  const std::string& t = sentence_case ? sentence : t_in;
  if (sentence_case) track *= 0.15f;
  if (const float k = TypedScale(f, size); k != 1.0f) size *= k, track *= k;
  if (lang::NeedsWideFont(t)) {
    track *= 0.15f;
    if (f == g_fonts.typed) size *= 1.15f;
  }
  if (track == 0) return RawTextWidth(f, size, t) * WideSqueeze(f, t);
  float w = 0;
  for (size_t i = 0; i < t.size();) {
    const size_t n = CharLen(t, i);
    w += RawTextWidth(f, size, t.substr(i, n)) + track;
    i += n;
  }
  if (!t.empty()) w -= track;
  return w * WideSqueeze(f, t);
}

float Spaced(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const std::string& t_in, float track) {
  if (!f || t_in.empty()) return 0;
  const bool typed_new = kNewUi && f == g_fonts.typed;  // as SpacedWidth
  if (typed_new && g_keep_case) track *= 0.15f;
  const bool sentence_case = typed_new && !g_keep_case;
  const std::string sentence = sentence_case ? Sentence(t_in) : std::string();
  const std::string& t = sentence_case ? sentence : t_in;
  if (sentence_case) track *= 0.15f;
  if (const float k = TypedScale(f, size); k != 1.0f) {
    at.y -= size * (k - 1.0f) * 0.6f;  // about the line it was set on
    size *= k, track *= k;
  }
  if (lang::NeedsWideFont(t)) {
    track *= 0.15f;
    if (f == g_fonts.typed) at.y -= size * 0.08f, size *= 1.15f;
  }
  const int start = d->VtxBuffer.Size;
  float x = at.x;
  if (track == 0) {
    TextAt(d, f, size, at, col, t.c_str());
    x += RawTextWidth(f, size, t);
  } else {
    for (size_t i = 0; i < t.size();) {
      const size_t n = CharLen(t, i);
      const std::string ch = t.substr(i, n);
      TextAt(d, f, size, ImVec2(x, at.y), col, ch.c_str());
      x += RawTextWidth(f, size, ch) + track;
      i += n;
    }
    x -= track;
  }
  const float squeeze = WideSqueeze(f, t);
  ScaleX(d, start, at.x, squeeze);
  return (x - at.x) * squeeze;
}

float Heading(ImDrawList* d, float size, ImVec2 at, ImU32 col, const std::string& t, float track, float max_w) {
  // Field glass: the game's own brush lettering (below), as the released menus; Oswald until the font is there.
  if (kNewUi && !(kFieldGlass && GameFontReady(GameFont::kHeadline))) {  // a clean condensed heading (Oswald Bold)
    ImFont* f = g_fonts.ui_bold;
    const std::string sentence = Sentence(t);  // headings in sentence case, as every other new heading
    size *= 0.86f, track *= 0.3f;
    float w = SpacedWidth(f, size, sentence, track);
    if (max_w > 0 && w > max_w) {
      const float k = max_w / w;
      size *= k, track *= k;
    }
    return Spaced(d, f, size, ImVec2(at.x, at.y + size * 0.04f), col, sentence, track);
  }
  // The game's own headline lettering once its font is there (bf_font.cpp, the new look): capitals about 0.72 of the
  // stencil's size, on the same line.
  if (GameFontReady(GameFont::kHeadline)) {
    float cap = size * 0.72f;
    float w = GameTextWidth(GameFont::kHeadline, cap, t);
    if (max_w > 0 && w > max_w) cap *= max_w / w, w = max_w;
    GameText(d, GameFont::kHeadline, cap, ImVec2(at.x, at.y + (size - cap) * 0.5f), col, t);
    return w;
  }
  ImFont* f = g_fonts.stencil;
  float w = SpacedWidth(f, size, t, track);
  if (max_w > 0 && w > max_w) {
    const float k = max_w / w;
    size *= k, track *= k;
    at.y += size * (1 / k - 1) * 0.5f;  // shrunk text stays centred on its line
  }
  return Spaced(d, f, size, at, col, t, track);
}

float WrappedHeight(ImFont* f, float size, const std::string& t, float wrap) {
  if (!f) return 0;
  size *= TypedScale(f, size);
  return f->CalcTextSizeA(size, FLT_MAX, wrap, t.c_str()).y;
}

float Wrapped(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const std::string& t, float wrap) {
  if (!f) return 0;
  const float k = TypedScale(f, size);
  TextAt(d, f, size * k, at, col, t.c_str(), wrap);
  return WrappedHeight(f, size, t, wrap);
}

// ---- turning

Turn::Turn(ImDrawList* d, ImVec2 centre, float degrees)
    : d_(d), start_(d->VtxBuffer.Size), centre_(centre), degrees_(degrees) {}

Turn::~Turn() {
  if (degrees_ == 0) return;
  const float r = degrees_ * 3.14159265f / 180.0f, c = std::cos(r), s = std::sin(r);
  for (int i = start_; i < d_->VtxBuffer.Size; ++i) {
    ImVec2& p = d_->VtxBuffer[i].pos;
    const float x = p.x - centre_.x, y = p.y - centre_.y;
    p = ImVec2(centre_.x + x * c - y * s, centre_.y + x * s + y * c);
  }
}

// ---- the paper's grain: a 48 px tile of soft dots on a 6 px grid (the mockups' radial gradient dots), once in
// ImGui's font atlas.

namespace {
bool AtlasRect(ImFontAtlasRectId& id, int w, int h, const std::function<void(uint8_t* rgba, int stride)>& fill,
               ImFontAtlasRect& out) {
  ImFontAtlas* atlas = ImGui::GetIO().Fonts;
  if (id != ImFontAtlasRectId_Invalid && atlas->GetCustomRect(id, &out)) return true;
  id = atlas->AddCustomRect(w, h, &out);
  ImTextureData* tex = atlas->TexData;
  if (id == ImFontAtlasRectId_Invalid || !tex || !tex->Pixels || tex->Format != ImTextureFormat_RGBA32) {
    id = ImFontAtlasRectId_Invalid;
    return false;
  }
  fill(static_cast<uint8_t*>(tex->GetPixelsAt(out.x, out.y)), tex->GetPitch());
  ImFontAtlasTextureBlockQueueUpload(atlas, tex, out.x, out.y, w, h);
  return atlas->GetCustomRect(id, &out);
}
}  // namespace

namespace {
void Grain(ImDrawList* d, ImVec2 a, ImVec2 b, float u) {
  static ImFontAtlasRectId id = ImFontAtlasRectId_Invalid;
  ImFontAtlasRect r;
  constexpr int kTile = 48;
  if (!AtlasRect(id, kTile, kTile,
                 [](uint8_t* p, int stride) {
                   for (int y = 0; y < kTile; ++y)
                     for (int x = 0; x < kTile; ++x) {
                       const float dx = float(x % 6) - 2.5f, dy = float(y % 6) - 2.5f;
                       const float dist = std::sqrt(dx * dx + dy * dy);
                       uint8_t* px = p + y * stride + x * 4;
                       px[0] = px[1] = px[2] = 255;
                       px[3] = uint8_t(std::clamp(1.0f - dist / 1.4f, 0.0f, 1.0f) * 255);
                     }
                 },
                 r))
    return;
  const float tile = kTile * 0.5f * u;  // the dots 6 px apart at 720 lines (3 texels a dot step at 2x)
  const ImU32 tint = IM_COL32(120, 100, 60, 26);
  for (float y = a.y; y < b.y; y += tile)
    for (float x = a.x; x < b.x; x += tile) {
      const float x1 = std::min(b.x, x + tile), y1 = std::min(b.y, y + tile);
      const ImVec2 uv1(r.uv0.x + (r.uv1.x - r.uv0.x) * (x1 - x) / tile, r.uv0.y + (r.uv1.y - r.uv0.y) * (y1 - y) / tile);
      d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(x, y), ImVec2(x1, y1), r.uv0, uv1, tint);
    }
}
}  // namespace

void Backdrop(ImDrawList* d, ImVec2 size, float u, float over_game) {
  if (kNewUi) {  // the softened backdrop; over a match its darkening alone
    if (over_game > 0) d->AddRectFilled(ImVec2(0, 0), size, IM_COL32(14, 16, 18, int(255 * std::clamp(over_game, 0.0f, 1.0f))));
    else SoftBackdrop(d, size, u);
    return;
  }
  if (over_game <= 0 && ChristmasLook()) {
    ChristmasBackdrop(d, size, u);
  } else if (over_game > 0) {
    d->AddRectFilled(ImVec2(0, 0), size, IM_COL32(16, 18, 12, int(255 * std::clamp(over_game, 0.0f, 1.0f))));
  } else {
    // radial-gradient(ellipse at 50% 30%, #343a29, #1f2318 60%, #15180f): top lighter, edges darker.
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(size.x, size.y * 0.3f), IM_COL32(40, 45, 32, 255),
                               IM_COL32(40, 45, 32, 255), IM_COL32(48, 54, 38, 255), IM_COL32(48, 54, 38, 255));
    d->AddRectFilledMultiColor(ImVec2(0, size.y * 0.3f), size, IM_COL32(48, 54, 38, 255), IM_COL32(48, 54, 38, 255),
                               IM_COL32(21, 24, 15, 255), IM_COL32(21, 24, 15, 255));
    // the ellipse's darker sides
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(size.x * 0.3f, size.y), IM_COL32(15, 18, 10, 150),
                               IM_COL32(15, 18, 10, 0), IM_COL32(15, 18, 10, 0), IM_COL32(15, 18, 10, 150));
    d->AddRectFilledMultiColor(ImVec2(size.x * 0.7f, 0), size, IM_COL32(15, 18, 10, 0), IM_COL32(15, 18, 10, 150),
                               IM_COL32(15, 18, 10, 150), IM_COL32(15, 18, 10, 0));
  }
  const float step = 40 * u;
  const ImU32 line = IM_COL32(214, 203, 170, 13);
  for (float x = 0; x < size.x; x += step) d->AddLine(ImVec2(x, 0), ImVec2(x, size.y), line, std::max(1.0f, u));
  for (float y = 0; y < size.y; y += step) d->AddLine(ImVec2(0, y), ImVec2(size.x, y), line, std::max(1.0f, u));
}

void Paper(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool torn) {
  if (kNewUi) return kFieldGlass ? Card(d, a, b, u) : Glass(d, a, b, u);
  // box-shadow: 0 18px 40px rgba(0,0,0,0.5), as layers growing out and down
  for (int i = 6; i >= 1; --i) {
    const float g = float(i) * 4 * u;
    d->AddRectFilled(ImVec2(a.x - g * 0.6f, a.y - g * 0.2f + 10 * u), ImVec2(b.x + g * 0.6f, b.y + g + 10 * u),
                     IM_COL32(0, 0, 0, 20), g);
  }
  if (torn) {  // clip-path: polygon(0 1%, 2% 0, 98% 1%, 100% 0, 99% 99%, 97% 100%, 1% 99%, 0 100%)
    const float w = b.x - a.x, h = b.y - a.y;
    const ImVec2 pts[] = {{a.x, a.y + h * 0.01f},          {a.x + w * 0.02f, a.y},
                          {a.x + w * 0.98f, a.y + h * 0.01f}, {b.x, a.y},
                          {b.x - w * 0.01f, a.y + h * 0.99f}, {a.x + w * 0.97f, b.y},
                          {a.x + w * 0.01f, b.y - h * 0.01f}, {a.x, b.y}};
    // concave in places: one concave fill (a fan of triangles showed their antialiased seams)
    d->AddConcavePolyFilled(pts, 8, kPaper);
  } else {
    d->AddRectFilled(a, b, kPaper);
  }
  Grain(d, ImVec2(a.x + 2 * u, a.y + 2 * u), ImVec2(b.x - 2 * u, b.y - 2 * u), u);
  if (ChristmasLook() && b.x - a.x > 120 * u && b.y - a.y > 80 * u)
    ChristmasTop(d, a, b, u, b.x - a.x > 240 * u && b.y - a.y > 150 * u);
}

void Tape(ImDrawList* d, ImVec2 centre, float w, float h, float degrees) {
  if (kNewUi) return;  // no tape on glass
  Turn t(d, centre, degrees);
  const ImVec2 a(centre.x - w * 0.5f, centre.y - h * 0.5f), b(centre.x + w * 0.5f, centre.y + h * 0.5f);
  d->AddRectFilled(ImVec2(a.x, a.y + 1), ImVec2(b.x, b.y + 2), IM_COL32(0, 0, 0, 50));
  d->AddRectFilled(a, b, IM_COL32(222, 210, 172, 184));
}

void Brand(ImDrawList* d, ImVec2 at, float u) {
  if (kNewUi && kFieldGlass) {  // the game's logo with REBORN in its brush lettering, khaki, as the released menus
    const float lw = MenuArtDir().empty() ? 0.0f : ArtAt(d, "logo", ImVec2(at.x + 8 * u, at.y + 17 * u), 50 * u);
    if (lw > 0 && GameFontReady(GameFont::kHeadline)) {
      GameText(d, GameFont::kHeadline, 22 * u, ImVec2(at.x + 8 * u + lw + 10 * u, at.y + 15 * u), kKhaki, "REBORN");
      return;
    }
    const float x = lw > 0 ? at.x + 8 * u + lw + 12 * u : at.x;
    if (lw <= 0) Spaced(d, g_fonts.ui_bold, 28 * u, ImVec2(x, at.y + 2 * u), kCream, "1943", 1 * u);
    const float x2 = lw > 0 ? x : x + SpacedWidth(g_fonts.ui_bold, 28 * u, "1943 ", 1 * u);
    Spaced(d, g_fonts.ui_bold, 28 * u, ImVec2(x2, at.y + 3 * u), kKhaki, "REBORN", 1.5f * u);
    return;
  }
  if (kNewUi) {  // the game's logo with REBORN in yellow beside it; "1943 REBORN" in our lettering before the art
    const float lw = MenuArtDir().empty() ? 0.0f : ArtAt(d, "logo", ImVec2(at.x + 8 * u, at.y + 17 * u), 50 * u);
    const float x = lw > 0 ? at.x + 8 * u + lw + 12 * u : at.x;
    if (lw <= 0) Spaced(d, g_fonts.ui_bold, 28 * u, ImVec2(x, at.y + 2 * u), glass::kOnPlate, "1943", 1 * u);
    const float x2 = lw > 0 ? x : x + SpacedWidth(g_fonts.ui_bold, 28 * u, "1943 ", 1 * u);
    Spaced(d, g_fonts.ui_bold, 28 * u, ImVec2(x2 + 1.5f * u, at.y + 4.5f * u), IM_COL32(0, 0, 0, 90), "REBORN", 1.5f * u);
    Spaced(d, g_fonts.ui_bold, 28 * u, ImVec2(x2, at.y + 3 * u), glass::kYellow, "REBORN", 1.5f * u);
    return;
  }
  // The game's own logo with REBORN beside it once the menu art is there (the new look); our lettering before.
  if (!MenuArtDir().empty()) {
    const float lw = ArtAt(d, "logo", ImVec2(at.x + 8 * u, at.y + 17 * u), 56 * u);
    if (lw > 0) {
      GameText(d, GameFont::kHeadlineMedium, 22 * u, ImVec2(at.x + 8 * u + lw + 10 * u, at.y + 24 * u), kGold, "REBORN");
      return;
    }
  }
  const float size = 30 * u, track = 4 * u;
  const float w = Spaced(d, g_fonts.stencil, size, at, kKhaki, "1943 ", track);
  Spaced(d, g_fonts.stencil, size, ImVec2(at.x + w + track, at.y), kKhakiDim, "REBORN", track);
}

void StepBar(ImDrawList* d, ImVec2 right_top, float u, int step, int of) {
  const float bw = 180 * u, bh = 8 * u;
  const ImVec2 b1(right_top.x, right_top.y + 6 * u + bh), b0(right_top.x - bw, right_top.y + 6 * u);
  d->AddRectFilled(b0, b1, IM_COL32(241, 234, 211, 51));
  d->AddRectFilled(b0, ImVec2(b0.x + bw * float(std::clamp(step, 0, of)) / float(std::max(of, 1)), b1.y),
                   kNewUi ? glass::kYellow : kGreenBright);
  const std::string t = TRF("{} of {}", step, of);
  const float size = 16 * u;
  d->AddText(g_fonts.ui, size, ImVec2(b0.x - 12 * u - TextWidth(g_fonts.ui, size, t), right_top.y), kBackText, t.c_str());
}

void Stamp(ImDrawList* d, ImVec2 centre, float u, float degrees, float scale, bool backed) {
  const float k = u * scale * (kNewUi ? (kFieldGlass ? 0.62f : 0.5f) : 1.0f);  // the new UI: a small stamp in the corner, not a large one
  const std::string top = TR("EARLY PLAYTEST"), bottom = TR("ALPHA \xC2\xB7 SUBJECT TO CHANGE");
  float ts = 30 * k, tt = 3 * k, bs = 13 * k, bt = 3 * k;
  float tw = SpacedWidth(g_fonts.stencil, ts, top, tt), bw = SpacedWidth(g_fonts.typed, bs, bottom, bt);
  // A translation never makes the stamp wider than the English one's (it sits in a corner): each line shrinks to it.
  const float limit = std::max(SpacedWidth(g_fonts.stencil, ts, "EARLY PLAYTEST", tt),
                               SpacedWidth(g_fonts.typed, bs, "ALPHA \xC2\xB7 SUBJECT TO CHANGE", bt)) * 1.05f;
  // In steps, and with the width measured again: small text is drawn larger than its size says (TypedScale).
  const auto shrink = [limit](ImFont* f, float& size, float& track, float& width, const std::string& t) {
    for (int i = 0; width > limit && i < 40; ++i) size *= 0.95f, track *= 0.95f, width = SpacedWidth(f, size, t, track);
  };
  shrink(g_fonts.stencil, ts, tt, tw, top);
  shrink(g_fonts.typed, bs, bt, bw, bottom);
  // What the small line is drawn larger by has its place under the first one, where Spaced would let it grow upwards.
  const float more = bs * (TypedScale(g_fonts.typed, bs) - 1.0f);
  const float w = std::max(tw, bw) + 28 * k, h = ts * 1.05f + bs * 1.4f + more + 10 * k;
  Turn t(d, centre, degrees);
  const ImVec2 a(centre.x - w * 0.5f, centre.y - h * 0.5f), b(centre.x + w * 0.5f, centre.y + h * 0.5f);
  if (backed) d->AddRectFilled(a, b, IM_COL32(236, 229, 209, 140));
  d->AddRect(a, b, kStampEdge, 0, 0, 4 * k);
  Spaced(d, g_fonts.stencil, ts, ImVec2(centre.x - tw * 0.5f, a.y + 5 * k), kStamp, top, tt);
  Spaced(d, g_fonts.typed, bs, ImVec2(centre.x - bw * 0.5f, a.y + 5 * k + ts * 1.02f + more * 0.6f), kStamp, bottom, bt);
}

// ---- glyphs

Style StyleFor(const std::string& v, bool keyboard_last) {
  if (v == "keyboard") return Style::kKeyboard;
  // A chosen controller style is for the controller: the keyboard's keys show while the keyboard or mouse is used,
  // and the chosen controller's buttons again as soon as it is (TekRantGaming, 12 Nov 2026: "if they change back to
  // keyboard and mouse midway through their playthrough ... the glyphs update automatically").
  if (keyboard_last) return Style::kKeyboard;
  if (v == "xbox360") return Style::kXbox360;
  if (v == "xbox_series") return Style::kXboxSeries;
  if (v == "ps3" || v == "ps2") return Style::kPlayStation3;
  if (v == "ps5") return Style::kPlayStation5;
  if (v == "steam_deck") return Style::kSteamDeck;
  // Automatic: the controller in use (game_menu.cpp PadFamily).
  const std::string family = PadFamily();
  return family == "ps5" ? Style::kPlayStation5 : family == "steam_deck" ? Style::kSteamDeck : Style::kXboxSeries;
}

const char* StyleName(Style s) {
  switch (s) {
    case Style::kXbox360: return "Xbox 360";
    case Style::kXboxSeries: return "Xbox Series";
    case Style::kPlayStation3: return "PlayStation 3";
    case Style::kPlayStation5: return "PlayStation 5";
    case Style::kSteamDeck: return "Steam Deck";
    case Style::kKeyboard: return TR("Keyboard and mouse");
  }
  return "";
}

namespace {
struct GlyphImage {
  ImFontAtlasRectId id = ImFontAtlasRectId_Invalid;
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;  // kept: the atlas is rebuilt now and then
  bool missing = false;
};
std::map<std::string, GlyphImage> g_glyphs;

// The picture `set`/`name`.png from <exe>\glyphs, in the atlas; null if there is none.
// `drawn` pixels high: a larger picture is made that size first, once for each size asked for. The card takes only
// four of its pixels for one of the screen, and thin letters would break up.
const GlyphImage* Picture(const std::string& set, const std::string& name, ImFontAtlasRect& r, float drawn = 0) {
  GlyphImage& g = g_glyphs[set + "/" + name];
  if (g.missing) return nullptr;
  if (g.rgba.empty()) {
    std::ifstream f(g_glyph_dir / set / (name + ".png"), std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    int w = 0, h = 0;
    if (!bytes.empty()) g.rgba = rex::ui::DecodeImageRGBA(bytes.data(), bytes.size(), w, h);
    if (g.rgba.empty() || w <= 0 || h <= 0) {
      g.missing = true;
      return nullptr;
    }
    g.w = w, g.h = h;
  }
  GlyphImage* small = &g;
  if (const int high = int(std::ceil(drawn)); high >= 8 && high < g.h) {
    small = &g_glyphs[set + "/" + name + "@" + std::to_string(high)];
    if (small->rgba.empty()) {
      small->h = high, small->w = std::max(1, int(std::lround(float(g.w) * float(high) / float(g.h))));
      small->rgba = bf::reborn::smaller_picture(g.rgba, g.w, g.h, small->w, small->h);
    }
  }
  const std::vector<uint8_t>& src = small->rgba;
  const int w = small->w;
  if (!AtlasRect(small->id, small->w, small->h,
                 [&src, w, h = small->h](uint8_t* p, int stride) {
                   for (int y = 0; y < h; ++y) std::memcpy(p + y * stride, &src[size_t(y) * w * 4], size_t(w) * 4);
                 },
                 r)) {
    g.missing = true;
    return nullptr;
  }
  return &g;
}

}  // namespace

namespace {
struct FileImage {
  ImFontAtlasRectId id = ImFontAtlasRectId_Invalid;
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  double checked = -10;
};
std::map<std::string, FileImage> g_images;

// A picture file decoded once (looked for again every 2 s while it is not there: the art is made on a worker).
FileImage* LoadImageFile(const std::filesystem::path& file, int max_width) {
  FileImage& g = g_images[file.string()];
  if (g.rgba.empty()) {
    if (ImGui::GetTime() - g.checked < 2.0) return nullptr;
    g.checked = ImGui::GetTime();
    std::ifstream f(file, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    int w = 0, h = 0;
    if (!bytes.empty()) g.rgba = DecodePicture(bytes.data(), bytes.size(), w, h);  // PNG or JPEG (picture_decode.cpp)
    if (g.rgba.empty() || w <= 0 || h <= 0) {
      g.rgba.clear();
      return nullptr;
    }
    // Kept no wider than `max_width` in the atlas (a box average by a whole factor), as King Kong decodes its tiles'
    // pictures at most 960 wide: a 1920 wide banner would take the atlas eight times the room.
    if (max_width > 0 && w > max_width) {
      const int k = (w + max_width - 1) / max_width, nw = std::max(1, w / k), nh = std::max(1, h / k);
      std::vector<uint8_t> small(size_t(nw) * nh * 4);
      for (int y = 0; y < nh; ++y)
        for (int x = 0; x < nw; ++x)
          for (int c = 0; c < 4; ++c) {
            unsigned sum = 0;
            for (int j = 0; j < k; ++j)
              for (int i = 0; i < k; ++i) sum += g.rgba[(size_t(y * k + j) * w + size_t(x * k + i)) * 4 + c];
            small[(size_t(y) * nw + x) * 4 + c] = uint8_t(sum / unsigned(k * k));
          }
      g.rgba = std::move(small), w = nw, h = nh;
    }
    g.w = w, g.h = h;
  }
  return &g;
}
}  // namespace

ImVec2 ImageFileSize(const std::filesystem::path& file) {
  const FileImage* g = LoadImageFile(file, 0);
  return g ? ImVec2(float(g->w), float(g->h)) : ImVec2(0, 0);
}

bool ImageFileUv(const std::filesystem::path& file, ImVec2& uv0, ImVec2& uv1, int& w, int& h) {
  FileImage* gp = LoadImageFile(file, 0);
  if (!gp) return false;
  FileImage& g = *gp;
  ImFontAtlasRect r;
  const std::vector<uint8_t>& src = g.rgba;
  const int gw = g.w;
  if (!AtlasRect(g.id, g.w, g.h,
                 [&src, gw, gh = g.h](uint8_t* p, int stride) {
                   for (int y = 0; y < gh; ++y) std::memcpy(p + y * stride, &src[size_t(y) * gw * 4], size_t(gw) * 4);
                 },
                 r))
    return false;
  uv0 = r.uv0, uv1 = r.uv1, w = g.w, h = g.h;
  return true;
}

bool DrawImageFile(ImDrawList* d, const std::filesystem::path& file, ImVec2 a, ImVec2 b, bool stretch, bool fit,
                   int max_width, ImU32 tint) {
  KeepColours keep(d);  // a picture keeps its colours in the season's look
  ChristmasPicture(a, b);
  if (NoGameArt()) {
    // The pictures taken from the player's game files (the maps', the startup cards') live in cache\extracted.
    const std::string p = file.generic_string();
    if (p.find("/cache/extracted/") != std::string::npos) return false;
  }
  FileImage* gp = LoadImageFile(file, max_width);
  if (!gp) return false;
  FileImage& g = *gp;
  ImFontAtlasRect r;
  const std::vector<uint8_t>& src = g.rgba;
  const int w = g.w;
  if (!AtlasRect(g.id, g.w, g.h,
                 [&src, w, h = g.h](uint8_t* p, int stride) {
                   for (int y = 0; y < h; ++y) std::memcpy(p + y * stride, &src[size_t(y) * w * 4], size_t(w) * 4);
                 },
                 r))
    return false;
  // Cropped to the box's shape about the middle.
  const float box = (b.x - a.x) / std::max(1.0f, b.y - a.y), pic = float(g.w) / float(g.h);
  ImVec2 uv0 = r.uv0, uv1 = r.uv1;
  if (fit && (pic > box * 1.3f || pic < box * 0.75f)) {
    // King Kong's DrawCover (workshop.cpp): a shape far from the box's is shown whole, over itself cropped and dimmed.
    ImVec2 cu0 = uv0, cu1 = uv1;
    if (pic > box) {
      const float du = (cu1.x - cu0.x) * (1 - box / pic) * 0.5f;
      cu0.x += du, cu1.x -= du;
    } else {
      const float dv = (cu1.y - cu0.y) * (1 - pic / box) * 0.5f;
      cu0.y += dv, cu1.y -= dv;
    }
    d->AddImage(ImGui::GetIO().Fonts->TexRef, a, b, cu0, cu1, IM_COL32(70, 72, 78, 255));
    ImVec2 c0 = a, c1 = b;
    if (pic > box) {
      const float h = (b.x - a.x) / pic, y = std::round((a.y + b.y - h) * 0.5f);
      c0.y = y, c1.y = y + h;
    } else {
      const float wd = (b.y - a.y) * pic, x = std::round((a.x + b.x - wd) * 0.5f);
      c0.x = x, c1.x = x + wd;
    }
    d->AddImage(ImGui::GetIO().Fonts->TexRef, c0, c1, uv0, uv1, tint);
    return true;
  }
  if (stretch) {
  } else if (pic > box) {
    const float keep = box / pic, du = (uv1.x - uv0.x) * (1 - keep) * 0.5f;
    uv0.x += du, uv1.x -= du;
  } else {
    const float keep = pic / box, dv = (uv1.y - uv0.y) * (1 - keep) * 0.5f;
    uv0.y += dv, uv1.y -= dv;
  }
  d->AddImage(ImGui::GetIO().Fonts->TexRef, a, b, uv0, uv1, tint);
  return true;
}

bool DrawMask(ImDrawList* d, const char* key, const unsigned char* mask, int size, ImVec2 a, ImVec2 b, ImU32 tint) {
  KeepColours keep(d);
  static std::map<std::string, ImFontAtlasRectId> ids;
  ImFontAtlasRectId& id = ids.emplace(key, ImFontAtlasRectId_Invalid).first->second;
  ImFontAtlasRect r;
  // White, its alpha the mask's: ImGui's tint gives the colour (King Kong's BrandIcon does the same).
  if (!AtlasRect(id, size, size,
                 [mask, size](uint8_t* p, int stride) {
                   for (int y = 0; y < size; ++y)
                     for (int x = 0; x < size; ++x) {
                       uint8_t* px = p + y * stride + x * 4;
                       px[0] = px[1] = px[2] = 255;
                       px[3] = mask[y * size + x];
                     }
                 },
                 r))
    return false;
  d->AddImage(ImGui::GetIO().Fonts->TexRef, a, b, r.uv0, r.uv1, tint);
  return true;
}

namespace {
const char* PadName(Button b) {
  switch (b) {
    case Button::kA: return "a";
    case Button::kB: return "b";
    case Button::kX: return "x";
    case Button::kY: return "y";
    case Button::kLB: return "lb";
    case Button::kRB: return "rb";
    case Button::kLT: return "lt";
    case Button::kRT: return "rt";
    case Button::kStart: return "start";
    case Button::kBack: return "back";
    case Button::kDpad: return "dpad";
    case Button::kDpadUp: return "dpad_up";
    case Button::kLS:
    case Button::kRS: return "stick_click";
    default: return nullptr;
  }
}

const char* SetName(Style s) {
  switch (s) {
    case Style::kXbox360: return "xbox360";
    case Style::kXboxSeries: return "xbox_series";
    case Style::kPlayStation3: return "ps2";  // the DualShock look, as King Kong's PlayStation 2 set
    case Style::kPlayStation5: return "ps5";
    case Style::kSteamDeck: return "steam_deck";
    case Style::kKeyboard: return "keyboard";
    default: return nullptr;
  }
}

// A light key cap with its name (the mockups' "START", "RB" tags), when there is no picture.
float Cap(ImDrawList* d, const std::string& t, ImVec2 at, float h, bool draw) {
  ImFont* f = g_fonts.ui_bold;
  const float size = h * 0.5f, w = TextWidth(f, size, t) + h * 0.5f;
  if (draw) {
    d->AddRectFilled(ImVec2(at.x, at.y - h * 0.36f), ImVec2(at.x + w, at.y + h * 0.36f), IM_COL32(233, 229, 218, 255),
                     h * 0.16f);
    d->AddText(f, size, ImVec2(at.x + h * 0.25f, at.y - size * 0.62f), kStrip, t.c_str());
  }
  return w;
}
}  // namespace

float Glyph(ImDrawList* d, Style style, Button b, const std::string& key, ImVec2 at, float h, bool draw) {
  KeepColours keep(draw ? d : nullptr);  // the buttons' own colours (the A's green) in the season's look
  // Every style from Xelu's pack, the Xbox 360's too (TekRantGaming, 28 Dec 2026: "replace all our controller and
  // keyboard button gliphs"; port/reborn/data/make_glyphs.py).
  if (style == Style::kKeyboard || b == Button::kKey) {
    const std::string name = key.empty() ? "?" : key;
    ImFontAtlasRect r;
    if (const GlyphImage* g = Picture("keyboard", name, r, h)) {
      const float w = h * float(g->w) / float(g->h);
      if (draw) d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(at.x, at.y - h * 0.5f), ImVec2(at.x + w, at.y + h * 0.5f),
                            r.uv0, r.uv1);
      return w;
    }
    return Cap(d, name, at, h, draw);
  }
  if (const char* set = SetName(style)) {
    if (const char* pad = PadName(b)) {
      ImFontAtlasRect r;
      const GlyphImage* g = b == Button::kRS ? Picture(set, "stick_r_click", r, h) : nullptr;  // the right stick's own
      if (!g) g = Picture(set, pad, r, h);
      if (g) {
        const float w = h * float(g->w) / float(g->h);
        if (draw)
          d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(at.x, at.y - h * 0.5f), ImVec2(at.x + w, at.y + h * 0.5f),
                      r.uv0, r.uv1);
        return w;
      }
    }
  }
  // No picture in the folder: coloured discs with the letter; the rest as caps.
  if (b == Button::kA || b == Button::kB || b == Button::kX || b == Button::kY) {
    static const ImU32 kColors[] = {IM_COL32(87, 168, 59, 255), IM_COL32(217, 55, 47, 255), IM_COL32(47, 127, 209, 255),
                                    IM_COL32(232, 185, 35, 255)};
    static const char* kLetters[] = {"A", "B", "X", "Y"};
    const int i = int(b) - int(Button::kA);
    if (draw) {
      const float r = h * 0.5f;
      const ImVec2 c(at.x + r, at.y);
      d->AddCircleFilled(c, r, kColors[i], 24);
      ImFont* f = g_fonts.ui_bold;
      const float size = h * 0.62f;
      d->AddText(f, size, ImVec2(c.x - TextWidth(f, size, kLetters[i]) * 0.5f, c.y - size * 0.62f),
                 b == Button::kY ? IM_COL32(26, 26, 26, 255) : IM_COL32(255, 255, 255, 255), kLetters[i]);
    }
    return h;
  }
  static const char* kCaps[] = {"", "", "", "", "LB", "RB", "LT", "RT", "START", "BACK", "D-PAD", "UP", "LS", "RS", ""};
  std::string t = kCaps[int(b)];
  if (b == Button::kBack && style == Style::kXboxSeries) t = "VIEW";
  if (b == Button::kDpad) t = "\xE2\x9C\x9A";  // never shown: dpad.png is in every set
  return Cap(d, t, at, h, draw);
}

float GlyphPicture(ImDrawList* d, Style style, const std::string& name, ImVec2 at, float h, bool draw) {
  KeepColours keep(draw ? d : nullptr);
  const char* set = style == Style::kKeyboard ? nullptr : SetName(style);
  ImFontAtlasRect r;
  const GlyphImage* g = Picture(set ? set : "xbox_series", name, r, h);
  if (!g) return 0;
  const float w = h * float(g->w) / float(g->h);
  if (draw)
    d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(at.x, at.y - h * 0.5f), ImVec2(at.x + w, at.y + h * 0.5f), r.uv0, r.uv1);
  return w;
}

Strip PromptStrip(ImDrawList* d, ImVec2 at, float u, Style style, Button button, const std::string& key,
                  const std::string& label, float size, bool green, bool draw) {
  ImFont* f = kNewUi && !kFieldGlass ? g_fonts.ui_bold : g_fonts.ui;
  const std::string shown = kNewUi ? Sentence(label) : label;  // the new UI: "Select", not "SELECT"
  const float track = kNewUi ? 0.3f * u : 1 * u;
  const float s = size * u, gh = s * 1.33f, pad_l = 10 * u, pad_r = 16 * u, gap = 9 * u, h = s * 1.2f + 18 * u;
  const float gw = Glyph(d, style, button, key, ImVec2(0, 0), gh, false);
  const float tw = SpacedWidth(f, s, shown, track);
  Strip out;
  out.a = at, out.b = ImVec2(at.x + pad_l + gw + gap + tw + pad_r, at.y + h);
  out.hovered = ImGui::IsMouseHoveringRect(out.a, out.b);
  out.clicked = out.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  if (!draw) return out;
  if (kNewUi) {  // a small dark glass plate; the green (go on) one yellow with ink
    if (green) {
      if (kFieldGlass) d->AddRectFilled(ImVec2(out.a.x, out.a.y + 3 * u), ImVec2(out.b.x, out.b.y + 3 * u), glass::kYellowShadow, 2 * u);
      d->AddRectFilled(out.a, out.b, out.hovered ? glass::kYellowHover : glass::kYellow, kFieldGlass ? 2 * u : 4 * u);
      if (!kFieldGlass) d->AddRect(out.a, out.b, IM_COL32(30, 27, 22, 64), 4 * u, 0, 1.0f);
    } else {
      Plate(d, out.a, out.b, u, out.hovered);
    }
    Glyph(d, style, button, key, ImVec2(at.x + pad_l, at.y + h * 0.5f), gh);
    Spaced(d, f, s, ImVec2(at.x + pad_l + gw + gap, at.y + (h - s * 1.45f) * 0.5f), green ? glass::kOnYellow : glass::kOnPlate,
           shown, track);
    return out;
  }
  d->AddRectFilled(out.a, out.b, green ? kGreen : out.hovered ? IM_COL32(46, 46, 40, 255) : kStrip);
  Glyph(d, style, button, key, ImVec2(at.x + pad_l, at.y + h * 0.5f), gh);
  Spaced(d, f, s, ImVec2(at.x + pad_l + gw + gap, at.y + (h - s * 1.45f) * 0.5f), green ? IM_COL32(255, 255, 255, 255) : kStripText,
         label, 1 * u);
  return out;
}

// ---- the game's own menu art and fonts

namespace {
fs::path g_menu_art_dir;
}  // namespace

bool NoGameArt() {
#if defined(BF_DEV_TOOLS)
  static const bool on = [] {
    const char* v = std::getenv("BF_DEV_NO_GAME_ART");
    return v && *v == '1';
  }();
  return on;
#else
  return false;
#endif
}

void SetMenuArtDir(const fs::path& dir) { g_menu_art_dir = NoGameArt() ? fs::path() : dir; }
const fs::path& MenuArtDir() { return g_menu_art_dir; }

bool Art(ImDrawList* d, const char* name, ImVec2 a, ImVec2 b, bool stretch, ImU32 tint) {
  if (g_menu_art_dir.empty()) return false;
  return DrawImageFile(d, g_menu_art_dir / (std::string(name) + ".png"), a, b, stretch, false, 1280, tint);
}

ImVec2 ArtSize(const char* name) {
  if (g_menu_art_dir.empty()) return ImVec2(0, 0);
  return ImageFileSize(g_menu_art_dir / (std::string(name) + ".png"));
}

float ArtAt(ImDrawList* d, const char* name, ImVec2 at, float h, ImU32 tint, bool draw) {
  const ImVec2 size = ArtSize(name);
  if (size.x <= 0 || size.y <= 0) return 0;
  const float w = h * size.x / size.y;
  if (draw) Art(d, name, ImVec2(at.x, at.y - h * 0.5f), ImVec2(at.x + w, at.y + h * 0.5f), true, tint);
  return w;
}

void FolderTab(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool front, bool over) {
  if (kNewUi && !kFieldGlass) {  // a glass tab: the open one the panel's own glass with a yellow line, the others paler
    const float r = 5 * u;
    d->AddRectFilled(a, b, front ? glass::kTint : over ? IM_COL32(236, 230, 216, 175) : IM_COL32(236, 230, 216, 130), r,
                     ImDrawFlags_RoundCornersTop);
    if (front) d->AddRectFilled(ImVec2(a.x + 8 * u, a.y + 2 * u), ImVec2(b.x - 8 * u, a.y + 4.5f * u), glass::kYellow, 1.5f * u);
    return;
  }
  const float slant = 7 * u, r = 5 * u;
  const ImU32 fill = front ? kPaper : over ? IM_COL32(214, 202, 164, 255) : IM_COL32(190, 175, 131, 255);
  auto path = [&](float dx, float dy) {
    d->PathLineTo(ImVec2(a.x + dx, b.y + dy));
    d->PathArcTo(ImVec2(a.x + slant + r + dx, a.y + r + dy), r, 3.4f, 4.712389f, 6);
    d->PathArcTo(ImVec2(b.x - slant - r + dx, a.y + r + dy), r, 4.712389f, 6.02f, 6);
    d->PathLineTo(ImVec2(b.x + dx, b.y + dy));
  };
  path(1.5f * u, 0), d->PathFillConvex(IM_COL32(0, 0, 0, 70));  // the tab behind's shadow side
  path(0, 0), d->PathFillConvex(fill);
  path(0, 0), d->PathStroke(IM_COL32(34, 36, 27, front ? 150 : 110), 0, 1.0f);
  if (!front) d->AddRectFilled(ImVec2(a.x, b.y - 2 * u), b, IM_COL32(34, 36, 27, 46));  // tucked behind the sheet
  else d->AddLine(ImVec2(a.x + slant + r, a.y + 1.5f * u), ImVec2(b.x - slant - r, a.y + 1.5f * u), IM_COL32(255, 255, 255, 90), 1.0f);
}
void PaperArt(ImDrawList* d, ImVec2 a, ImVec2 b) {
  if (kNewUi && !kFieldGlass) return Glass(d, a, b, ImGui::GetIO().DisplaySize.y / 720.0f);
  if (!Art(d, "paper", a, b, true)) d->AddRectFilled(a, b, kPaper);
  if (kNewUi) return;
  // The season's snow (and lights on the big ones) on its top; never on a row or a small card.
  const float u = ImGui::GetIO().DisplaySize.y / 720.0f;
  if (ChristmasLook()) a.y = ChristmasPanelTop(a, b, u);  // a picture on its top: the panel starts there
  if (ChristmasLook() && b.x - a.x > 120 * u && b.y - a.y > 80 * u)
    ChristmasTop(d, a, b, u, b.x - a.x > 240 * u && b.y - a.y > 150 * u);
}

}  // namespace bf1943::kit

namespace bf1943 {
bool BfFontReadyNamed(const std::string& name, const std::filesystem::path& game_dir, const std::filesystem::path& user_dir);
float BfTextWidthNamed(const std::string& name, const std::string& text, float cap, float track);
bool BfFontHasNamed(const std::string& name, const std::string& text);
bool BfTextNamed(const std::string& name, ImDrawList* d, ImVec2 top_left, float cap, ImU32 color, const std::string& text,
                 float track);
}  // namespace bf1943

namespace bf1943::kit {

namespace {
const char* GameFontName(GameFont f) {
  switch (f) {
    case GameFont::kHeadline: return "headline_large";
    case GameFont::kHeadlineMedium: return "headline_medium";
    case GameFont::kText: return "normal_large";
    case GameFont::kTextMedium: return "normal_medium";
    case GameFont::kListHeader: return "list_header";
    case GameFont::kListItem: return "list_item";
    case GameFont::kNumbers: return "headnumbers";
  }
  return "normal_large";
}
// Our nearest font while the game's is not ready, and its size for capitals `cap` high (the stencil's and Oswald's
// capitals are about 0.72 of the size; Courier New Bold's 0.6).
ImFont* StandIn(GameFont f, float cap, float& size) {
  switch (f) {
    case GameFont::kHeadline:
    case GameFont::kHeadlineMedium:
    case GameFont::kNumbers: size = cap / 0.72f; return g_fonts.stencil;
    case GameFont::kListHeader:
    case GameFont::kListItem: size = cap / 0.6f; return g_fonts.typed;
    default: size = cap / 0.72f; return g_fonts.ui_bold;
  }
}
fs::path UserDirFromArt() {
  // user\cache\extracted\menu -> user
  return g_menu_art_dir.empty() ? fs::path() : g_menu_art_dir.parent_path().parent_path().parent_path();
}
}  // namespace

bool GameFontReady(GameFont f) {
  if (g_menu_art_dir.empty()) return false;
  return BfFontReadyNamed(GameFontName(f), fs::path(), UserDirFromArt());
}

float GameTextWidth(GameFont f, float cap, const std::string& t, float track) {
  if (kNewUi && !kFieldGlass && (f == GameFont::kHeadline || f == GameFont::kHeadlineMedium))  // 17 Dec: Oswald
    return SpacedWidth(g_fonts.ui_bold, cap / 0.72f, Sentence(t), track * 0.3f);
  // The game's atlases (fonts/us) have no Japanese and miss a few accented capitals (Artbrush has no \u00cb): text
  // with a letter the game's font lacks is ours, whole.
  if (GameFontReady(f) && !lang::NeedsWideFont(t) && BfFontHasNamed(GameFontName(f), t))
    return BfTextWidthNamed(GameFontName(f), t, cap, track);
  float size = 0;
  ImFont* font = StandIn(f, cap, size);
  return SpacedWidth(font, size, t, track);
}

float GameText(ImDrawList* d, GameFont f, float cap, ImVec2 at, ImU32 col, const std::string& t, float track) {
  if (t.empty()) return 0;
  if (kNewUi && !kFieldGlass && (f == GameFont::kHeadline || f == GameFont::kHeadlineMedium)) {  // as GameTextWidth
    const float size = cap / 0.72f;
    return Spaced(d, g_fonts.ui_bold, size, ImVec2(at.x, at.y - (size - cap) * 0.5f), col, Sentence(t), track * 0.3f);
  }
  if (GameFontReady(f) && !lang::NeedsWideFont(t) && BfFontHasNamed(GameFontName(f), t) &&
      BfTextNamed(GameFontName(f), d, at, cap, col, t, track))
    return BfTextWidthNamed(GameFontName(f), t, cap, track);
  float size = 0;
  ImFont* font = StandIn(f, cap, size);
  // Our fonts' capitals start below the line's top by about (size - cap) / 2
  return Spaced(d, font, size, ImVec2(at.x, at.y - (size - cap) * 0.5f), col, t, track);
}

}  // namespace bf1943::kit

// ---- the new UI (launcher_kit.h kNewUi, docs/UI-REVAMP.md)

namespace bf1943::kit {

namespace {
ImFont* g_body = nullptr;

// A picture made once (from a file or drawn here) and kept in the font atlas.
struct Made {
  ImFontAtlasRectId id = ImFontAtlasRectId_Invalid;
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  std::string from;  // the source it was made from ("" our own)
};

// Three box blurs (about a Gaussian) of `radius` texels over an RGBA picture, alpha kept opaque.
void SoftBlur(std::vector<uint8_t>& p, int w, int h, int radius) {
  if (radius <= 0 || w <= 0 || h <= 0) return;
  std::vector<uint8_t> t(p.size());
  const int n = 2 * radius + 1;
  for (int pass = 0; pass < 3; ++pass) {
    for (int y = 0; y < h; ++y)
      for (int c = 0; c < 3; ++c) {
        int sum = 0;
        for (int i = -radius; i <= radius; ++i) sum += p[(size_t(y) * w + std::clamp(i, 0, w - 1)) * 4 + c];
        for (int x = 0; x < w; ++x) {
          t[(size_t(y) * w + x) * 4 + c] = uint8_t(sum / n);
          sum += p[(size_t(y) * w + std::min(x + radius + 1, w - 1)) * 4 + c] -
                 p[(size_t(y) * w + std::max(x - radius, 0)) * 4 + c];
        }
      }
    for (int x = 0; x < w; ++x)
      for (int c = 0; c < 3; ++c) {
        int sum = 0;
        for (int i = -radius; i <= radius; ++i) sum += t[(size_t(std::clamp(i, 0, h - 1)) * w + x) * 4 + c];
        for (int y = 0; y < h; ++y) {
          p[(size_t(y) * w + x) * 4 + c] = uint8_t(sum / n);
          sum += t[(size_t(std::min(y + radius + 1, h - 1)) * w + x) * 4 + c] -
                 t[(size_t(std::max(y - radius, 0)) * w + x) * 4 + c];
        }
      }
  }
  for (size_t i = 3; i < p.size(); i += 4) p[i] = 255;
}

// Our own sky (before the game files are there): a soft blue above to a warm haze below, with a few slow clouds.
std::vector<uint8_t> OwnSky(int w, int h) {
  std::vector<uint8_t> p(size_t(w) * h * 4);
  auto hash = [](int x, int y) {
    uint32_t v = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
    v = (v ^ (v >> 13)) * 1274126177u;
    return float(v & 0xffff) / 65535.0f;
  };
  auto noise = [&](float x, float y) {
    const int xi = int(std::floor(x)), yi = int(std::floor(y));
    const float fx = x - xi, fy = y - yi, sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
    const float a = hash(xi, yi), b = hash(xi + 1, yi), c = hash(xi, yi + 1), e = hash(xi + 1, yi + 1);
    return a + (b - a) * sx + (c - a) * sy + (a - b - c + e) * sx * sy;
  };
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const float t = float(y) / float(h - 1);
      float r = 92 + (196 - 92) * t, g = 124 + (192 - 124) * t, b = 156 + (180 - 156) * t;
      const float fx = float(x) / w * 5, fy = float(y) / h * 3;
      float cloud = noise(fx, fy) * 0.6f + noise(fx * 2.1f, fy * 2.1f) * 0.3f + noise(fx * 4.3f, fy * 4.3f) * 0.1f;
      cloud = std::clamp((cloud - 0.45f) * 2.2f, 0.0f, 1.0f) * (0.35f + 0.45f * t);
      r += (232 - r) * cloud, g += (230 - g) * cloud, b += (226 - b) * cloud;
      uint8_t* px = &p[(size_t(y) * w + x) * 4];
      px[0] = uint8_t(r), px[1] = uint8_t(g), px[2] = uint8_t(b), px[3] = 255;
    }
  return p;
}

// The backdrop at `width` texels wide, blurred by `radius`, its brightness and saturation changed (the softening:
// TekRantGaming, 15 Dec 2026, "worried about it potentially flashbanging people with how bright it is").
Made* SoftPicture(Made& m, int width, int radius, float bright, float sat) {
  const fs::path file = MenuArtDir().empty() ? fs::path() : MenuArtDir() / "backdrop.png";
  const FileImage* src = file.empty() ? nullptr : LoadImageFile(file, 0);
  const std::string from = src ? file.string() : std::string();
  if (m.id != ImFontAtlasRectId_Invalid && m.from == from) return &m;
  if (m.id != ImFontAtlasRectId_Invalid) {  // the game's picture came: made again from it
    ImGui::GetIO().Fonts->RemoveCustomRect(m.id);
    m.id = ImFontAtlasRectId_Invalid;
  }
  int sw = 0, sh = 0;
  std::vector<uint8_t> own;
  const uint8_t* s = nullptr;
  if (src) {
    sw = src->w, sh = src->h, s = src->rgba.data();
  } else {
    sw = 480, sh = 270, own = OwnSky(sw, sh), s = own.data();
  }
  const int w = std::min(width, sw), h = std::max(1, int(float(sh) * float(w) / float(sw)));
  m.rgba.assign(size_t(w) * h * 4, 255);
  for (int y = 0; y < h; ++y)  // an area average down to w x h
    for (int x = 0; x < w; ++x) {
      const int x0 = x * sw / w, x1 = std::max(x0 + 1, (x + 1) * sw / w), y0 = y * sh / h, y1 = std::max(y0 + 1, (y + 1) * sh / h);
      unsigned sum[3] = {0, 0, 0}, n = 0;
      for (int j = y0; j < y1; ++j)
        for (int i = x0; i < x1; ++i, ++n)
          for (int c = 0; c < 3; ++c) sum[c] += s[(size_t(j) * sw + i) * 4 + c];
      for (int c = 0; c < 3; ++c) m.rgba[(size_t(y) * w + x) * 4 + c] = uint8_t(sum[c] / std::max(1u, n));
    }
  SoftBlur(m.rgba, w, h, radius);
  for (size_t i = 0; i < m.rgba.size(); i += 4) {
    const float r = m.rgba[i], g = m.rgba[i + 1], b = m.rgba[i + 2], l = 0.299f * r + 0.587f * g + 0.114f * b;
    m.rgba[i] = uint8_t(std::clamp((l + (r - l) * sat) * bright, 0.0f, 255.0f));
    m.rgba[i + 1] = uint8_t(std::clamp((l + (g - l) * sat) * bright, 0.0f, 255.0f));
    m.rgba[i + 2] = uint8_t(std::clamp((l + (b - l) * sat) * bright, 0.0f, 255.0f));
  }
  if (kFieldGlass)  // the released menus' warm grade (CSS sepia(.22) after the brightness and saturation)
    for (size_t i = 0; i < m.rgba.size(); i += 4) {
      const float r = m.rgba[i], g = m.rgba[i + 1], b = m.rgba[i + 2], k = 0.26f;
      const float sr = 0.393f * r + 0.769f * g + 0.189f * b, sg = 0.349f * r + 0.686f * g + 0.168f * b, sb = 0.272f * r + 0.534f * g + 0.131f * b;
      m.rgba[i] = uint8_t(std::clamp(r + (sr - r) * k, 0.0f, 255.0f));
      m.rgba[i + 1] = uint8_t(std::clamp(g + (sg - g) * k, 0.0f, 255.0f));
      m.rgba[i + 2] = uint8_t(std::clamp(b + (sb - b) * k, 0.0f, 255.0f));
    }
  m.w = w, m.h = h, m.from = from;
  ImFontAtlasRect r;
  const std::vector<uint8_t>& px = m.rgba;
  if (!AtlasRect(m.id, w, h,
                 [&px, w, h](uint8_t* p, int stride) {
                   for (int y = 0; y < h; ++y) std::memcpy(p + y * stride, &px[size_t(y) * w * 4], size_t(w) * 4);
                 },
                 r))
    return nullptr;
  return &m;
}

// The screen's place in a picture drawn to cover it (cropped about the middle): uv of the screen's corners.
void CoverUv(const ImFontAtlasRect& r, int w, int h, ImVec2 size, ImVec2& uv0, ImVec2& uv1) {
  uv0 = r.uv0, uv1 = r.uv1;
  const float box = size.x / std::max(1.0f, size.y), pic = float(w) / float(std::max(1, h));
  if (pic > box) {
    const float du = (uv1.x - uv0.x) * (1 - box / pic) * 0.5f;
    uv0.x += du, uv1.x -= du;
  } else {
    const float dv = (uv1.y - uv0.y) * (1 - pic / box) * 0.5f;
    uv0.y += dv, uv1.y -= dv;
  }
}

Made g_soft, g_frost;

// The paper fibre: 256 x 256, short pale strokes, mostly along one way, over a faint mottle; drawn darkening.
bool FibreRect(ImFontAtlasRect& out) {
  static ImFontAtlasRectId id = ImFontAtlasRectId_Invalid;
  constexpr int kSize = 256;
  return AtlasRect(id, kSize, kSize,
                   [](uint8_t* p, int stride) {
                     std::vector<float> a(kSize * kSize, 0.0f);
                     uint32_t seed = 19431215u;
                     auto rnd = [&seed] {
                       seed = seed * 1664525u + 1013904223u;
                       return float(seed >> 8) / 16777216.0f;
                     };
                     for (float& v : a) v = rnd() * 0.10f;  // the mottle
                     for (int k = 0; k < 700; ++k) {         // the fibres
                       float x = rnd() * kSize, y = rnd() * kSize;
                       const float ang = (rnd() - 0.5f) * 0.9f + (rnd() < 0.15f ? 1.57f : 0.0f);
                       const float len = 4 + rnd() * 18, dx = std::cos(ang), dy = std::sin(ang);
                       const float strength = 0.15f + rnd() * 0.35f;
                       for (float t = 0; t < len; t += 0.7f) {
                         const int ix = (int(x + dx * t) % kSize + kSize) % kSize, iy = (int(y + dy * t) % kSize + kSize) % kSize;
                         a[size_t(iy) * kSize + ix] = std::min(1.0f, a[size_t(iy) * kSize + ix] + strength * 0.5f);
                       }
                     }
                     for (int y = 0; y < kSize; ++y)
                       for (int x = 0; x < kSize; ++x) {
                         uint8_t* px = p + y * stride + x * 4;
                         px[0] = 110, px[1] = 92, px[2] = 64;
                         px[3] = uint8_t(a[size_t(y) * kSize + x] * 255);
                       }
                   },
                   out);
}

float StdRadius(float u) { return (kFieldGlass ? 4.0f : 6.67f) * u; }  // 6 (Field glass) or 10 px at 1080 lines
}  // namespace

ImFont* BodyFont() { return g_body ? g_body : g_fonts.ui; }

std::string Sentence(const std::string& t) {
  // Only a label mostly in capitals changes (one mostly in small letters is already as it should be; "0.4.8.12-ui" in
  // "UP TO DATE · 0.4.8.12-ui" does not count against it): the letters past the first made small (ASCII: a
  // translation's accented capitals stay, Japanese has none), then the names given back theirs.
  // German keeps its capitals: its nouns are capitalised, which a sentence made small would lose.
  if (lang::Current() == lang::Lang::kGerman) return t;
  int caps = 0, lows = 0;
  for (char c : t) caps += c >= 'A' && c <= 'Z', lows += c >= 'a' && c <= 'z';
  if (lows >= caps) return t;
  bool word = false;  // "K / D" and its translations: letters, no word to make small
  for (size_t i = 1; i < t.size() && !word; ++i) word = std::isalpha(static_cast<unsigned char>(t[i])) && std::isalpha(static_cast<unsigned char>(t[i - 1]));
  if (!word) return t;
  std::string out = t;
  bool first = true;
  for (size_t i = 0; i < out.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(out[i]);
    if (std::isalpha(c)) {
      if (!first) out[i] = char(std::tolower(c));
      first = false;
    } else if (std::isdigit(c)) {
      first = false;  // "1 / 32 PLAYERS" -> "1 / 32 players": the number starts the sentence
    } else if (c == 0xC2 && i + 1 < out.size() && static_cast<unsigned char>(out[i + 1]) == 0xB7) {  // ours: what follows a dot in the middle begins anew
      first = true, ++i;
    } else if (c == 0xC3 && i + 1 < out.size()) {  // a Latin-1 accented letter (UTF-8 C3 xx): \u00c0-\u00de capitals
      const unsigned char n = static_cast<unsigned char>(out[i + 1]);
      if (!first && n >= 0x80 && n <= 0x9E && n != 0x97) out[i + 1] = char(n + 0x20);
      if (n >= 0x80 && n <= 0xBF && n != 0x97 && n != 0xB7) first = false;
      ++i;
    }
  }
  // The names given back their capitals, wherever they are (the first word's first letter is already one).
  std::string cmp = out;
  for (char& c : cmp) c = char(std::tolower(static_cast<unsigned char>(c)));
  for (const char* keep : {"TRG", "LAN", "IP", "EU", "US", "UK", "Hz", "CTF", "FOV", "HUD", "HDR", "DLSS", "FSR", "FXAA", "TAA", "FPS", "VSync", "UI", "ID", "OK", "PC",
                           "UPnP", "GitHub", "Discord", "Steam", "Reborn Operations", "Reborn", "Quick Play", "Big Picture",
                           "Night Ops", "Daybreak", "Capture the Flag", "Rush", "M-COM Station", "Wake Island", "Iwo Jima", "Coral Sea", "Guadalcanal", "Battlefield",
                           "Arran", "Brodick", "Brodick Castle", "Goat Fell", "Glen Rosa", "Machrie Moor", "Lamlash", "Corrie", "Lochranza",  // ours
                           "Christmas", "Xbox", "PlayStation", "Windows", "Classic", "K/D"}) {
    std::string low = keep;
    for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
    for (size_t at = 0; (at = cmp.find(low, at)) != std::string::npos; at += low.size()) {
      const bool edge_l = at == 0 || !std::isalpha(static_cast<unsigned char>(out[at - 1]));
      const bool edge_r = at + low.size() >= out.size() || !std::isalpha(static_cast<unsigned char>(out[at + low.size()]));
      if (edge_l && edge_r) out.replace(at, low.size(), keep);
    }
  }
  return out;
}
void SetBodyFont(ImFont* f) { g_body = f; }

namespace {
// The backdrop's grade: Field glass the released menus' (lighter, less colour, warmed), else the 17 Dec dimmed one.
constexpr float kSkyBright = kFieldGlass ? 0.62f : 0.42f, kSkySat = kFieldGlass ? 0.62f : 1.05f;
int g_frost_frame = -1;  // the frame SoftBackdrop drew the menu backdrop in: glass frosts it (not over a match)
}  // namespace

void SoftBackdrop(ImDrawList* d, ImVec2 size, float u) {
  g_frost_frame = ImGui::GetFrameCount();
  if (Made* m = SoftPicture(g_soft, 960, 1, kSkyBright, kSkySat)) {
    ImFontAtlasRect r;
    if (ImGui::GetIO().Fonts->GetCustomRect(m->id, &r)) {
      ImVec2 uv0, uv1;
      CoverUv(r, m->w, m->h, size, uv0, uv1);
      d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(0, 0), size, uv0, uv1);
    }
  } else {
    d->AddRectFilledMultiColor(ImVec2(0, 0), size, IM_COL32(74, 99, 125, 255), IM_COL32(74, 99, 125, 255),
                               IM_COL32(157, 154, 144, 255), IM_COL32(157, 154, 144, 255));
  }
  if (kFieldGlass) {
    // The released menus' grade: a warm sepia wash, the olive shade top and bottom, the map grid (64 px at 1080 lines).
    const ImU32 none = IM_COL32(20, 22, 16, 0), top = IM_COL32(20, 22, 16, 128), foot = IM_COL32(20, 22, 16, 150);
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(size.x, size.y * 0.24f), top, top, none, none);
    d->AddRectFilledMultiColor(ImVec2(0, size.y * 0.66f), size, none, none, foot, foot);
    const float step = 42.67f * u;
    const ImU32 line = IM_COL32(217, 207, 174, 15);
    for (float x = 0; x < size.x; x += step) d->AddLine(ImVec2(x, 0), ImVec2(x, size.y), line, 1.0f);
    for (float y = 0; y < size.y; y += step) d->AddLine(ImVec2(0, y), ImVec2(size.x, y), line, 1.0f);
    ChristmasSnow(d, size, u, 150);  // the light Christmas dress: snow falling over the sky (none out of season)
    return;
  }
  // The vignette: the edges shaded, the middle (where the eye is) left as it is.
  const ImU32 none = IM_COL32(16, 13, 10, 0), side = IM_COL32(16, 13, 10, 150), foot = IM_COL32(16, 13, 10, 150);
  d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(size.x * 0.28f, size.y), side, none, none, side);
  d->AddRectFilledMultiColor(ImVec2(size.x * 0.72f, 0), size, none, side, side, none);
  d->AddRectFilledMultiColor(ImVec2(0, size.y * 0.62f), size, none, none, foot, foot);
  d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(size.x, size.y * 0.18f), IM_COL32(16, 13, 10, 90), IM_COL32(16, 13, 10, 90),
                             none, none);
}

void Fibre(ImDrawList* d, ImVec2 a, ImVec2 b, float u, float alpha, float radius) {
  ImFontAtlasRect r;
  if (!FibreRect(r)) return;
  // One texel about a pixel at 1080 lines, tiled (the atlas cannot repeat it: a quad a tile), the panel's corners
  // left to the tint (the fibre is too faint there to show they are square).
  (void)radius;
  const float span = 256 * u * 720.0f / 1080.0f;
  const ImU32 tint = IM_COL32(255, 255, 255, int(255 * alpha));
  d->PushClipRect(a, b, true);
  for (float y = a.y; y < b.y; y += span)
    for (float x = a.x; x < b.x; x += span) {
      const float fu = std::min(1.0f, (b.x - x) / span), fv = std::min(1.0f, (b.y - y) / span);
      const ImVec2 uv1(r.uv0.x + (r.uv1.x - r.uv0.x) * fu, r.uv0.y + (r.uv1.y - r.uv0.y) * fv);
      d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(x, y), ImVec2(x + span * fu, y + span * fv), r.uv0, uv1, tint);
    }
  d->PopClipRect();
}

namespace {
void Shadow(ImDrawList* d, ImVec2 a, ImVec2 b, float u, float radius, int alpha) {
  // box-shadow: 0 18px 44px, as layers growing out and down
  for (int i = 5; i >= 1; --i) {
    const float g = float(i) * 3.2f * u;
    d->AddRectFilled(ImVec2(a.x - g * 0.5f, a.y - g * 0.15f + 6 * u), ImVec2(b.x + g * 0.5f, b.y + g + 6 * u),
                     IM_COL32(10, 18, 26, alpha), radius + g);
  }
}
}  // namespace

void Glass(ImDrawList* d, ImVec2 a, ImVec2 b, float u, ImU32 tint, float radius) {
  if (radius <= 0) radius = StdRadius(u);
  Shadow(d, a, b, u, radius, 12);
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  // Ours: over the menu's scene nothing of the old sky is under the panel; it is darker instead.
  if (bf::reborn::menu_scene::behind_frame == ImGui::GetFrameCount()) d->AddRectFilled(a, b, IM_COL32(17, 19, 13, 150), radius);
  else if (Made* m = SoftPicture(g_frost, 160, 4, kSkyBright, kSkySat)) {
    ImFontAtlasRect r;
    if (ImGui::GetIO().Fonts->GetCustomRect(m->id, &r)) {
      ImVec2 s0, s1;
      CoverUv(r, m->w, m->h, size, s0, s1);
      const ImVec2 uv0(s0.x + (s1.x - s0.x) * a.x / size.x, s0.y + (s1.y - s0.y) * a.y / size.y);
      const ImVec2 uv1(s0.x + (s1.x - s0.x) * b.x / size.x, s0.y + (s1.y - s0.y) * b.y / size.y);
      d->AddImageRounded(ImGui::GetIO().Fonts->TexRef, a, b, uv0, uv1, IM_COL32(255, 255, 255, 255), radius);
    }
  }
  d->AddRectFilled(a, b, tint, radius);
  Fibre(d, a, b, u, kFieldGlass ? 0.06f : 0.15f, radius);
  d->AddRect(a, b, glass::kEdge, radius, 0, 1.0f);
  d->AddLine(ImVec2(a.x + radius, a.y + 1.0f), ImVec2(b.x - radius, a.y + 1.0f), glass::kHighlight, 1.0f);
  if (ChristmasLight() && b.x - a.x > 120 * u && b.y - a.y > 80 * u) ChristmasTop(d, a, b, u, false);  // snow on its top
}

void FilmGlass(ImDrawList* d, ImVec2 a, ImVec2 b, float u, ImU32 tint, float radius) {
  if (radius <= 0) radius = StdRadius(u);
  // Field glass: on the menu backdrop it is the same olive glass, the sky frosted under it; over a match (the pause,
  // nothing to frost) the olive tint a little thicker.
  if (kFieldGlass && (g_frost_frame == ImGui::GetFrameCount() || bf::reborn::menu_scene::behind_frame == ImGui::GetFrameCount())) return Glass(d, a, b, u, tint == film::kTint ? glass::kTint : tint, radius);
  if (kFieldGlass) {
    Shadow(d, a, b, u, radius, 18);
    d->AddRectFilled(a, b, tint == film::kTint ? IM_COL32(27, 29, 21, 205) : tint, radius);
    d->AddRect(a, b, film::kEdge, radius, 0, 1.0f);
    d->AddLine(ImVec2(a.x + radius, a.y + 1.0f), ImVec2(b.x - radius, a.y + 1.0f), glass::kHighlight, 1.0f);
    return;
  }
  Shadow(d, a, b, u, radius, 18);
  d->AddRectFilled(a, b, tint, radius);
  d->AddRect(a, b, film::kEdge, radius, 0, 1.0f);
}

void Card(ImDrawList* d, ImVec2 a, ImVec2 b, float u, float radius) {
  if (radius <= 0) radius = 2 * u;
  Shadow(d, a, b, u, radius, 22);
  if (MenuArtDir().empty() || !Art(d, "paper", a, b, true)) d->AddRectFilled(a, b, paper::kFill, radius);
  d->AddRect(a, b, IM_COL32(34, 36, 27, 40), radius, 0, 1.0f);
  if (ChristmasLight() && b.x - a.x > 120 * u && b.y - a.y > 80 * u) ChristmasTop(d, a, b, u, false);  // snow on its top
}

void Sheet(ImDrawList* d, ImVec2 a, ImVec2 b, float u) { kFieldGlass ? Card(d, a, b, u) : Glass(d, a, b, u); }

void Plate(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool hovered) {
  const float radius = (kFieldGlass ? 2.5f : 4) * u;
  d->AddRectFilled(ImVec2(a.x, a.y + 2 * u), ImVec2(b.x, b.y + 3 * u), IM_COL32(10, 20, 30, 40), radius);
  d->AddRectFilled(a, b, hovered ? (kFieldGlass ? IM_COL32(52, 56, 42, 215) : IM_COL32(40, 42, 44, 200)) : glass::kPlate, radius);
  d->AddRect(a, b, glass::kPlateEdge, radius, 0, 1.0f);
}

void SelectedRow(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool dark) {
  if (kFieldGlass) {  // the released menus' selection: the field's green, the red tab, its darker under edge
    (void)dark;
    d->AddRectFilled(ImVec2(a.x, a.y + 2.5f * u), ImVec2(b.x, b.y + 2.5f * u), glass::kYellowShadow, 2 * u);
    d->AddRectFilled(a, b, glass::kSelect, 2 * u);
    d->AddRectFilled(a, ImVec2(a.x + 4.5f * u, b.y), kStamp, 2 * u, ImDrawFlags_RoundCornersLeft);
    return;
  }
  const float radius = 4 * u;
  d->AddRectFilled(a, b, dark ? film::kSelect : glass::kSelect, radius);
  d->AddRect(a, b, dark ? IM_COL32(242, 194, 48, 128) : IM_COL32(200, 150, 20, 150), radius, 0, 1.4f * u);
  d->AddRectFilled(a, ImVec2(a.x + 3.3f * u, b.y), glass::kYellow, radius, ImDrawFlags_RoundCornersLeft);
}

bool PrimaryButton(ImDrawList* d, ImVec2 a, ImVec2 b, float u, Style style, Button button, const std::string& key,
                   const std::string& label, float size) {
  const bool hover = ImGui::IsMouseHoveringRect(a, b);
  const float radius = (kFieldGlass ? 2 : 4) * u, h = b.y - a.y;
  if (kFieldGlass) {
    d->AddRectFilled(ImVec2(a.x, a.y + 4 * u), ImVec2(b.x, b.y + 4 * u), glass::kYellowShadow, radius);
    d->AddRectFilled(a, b, hover ? glass::kYellowHover : glass::kYellow, radius);
  } else {
    d->AddRectFilled(ImVec2(a.x, a.y + 3 * u), ImVec2(b.x, b.y + 4 * u), IM_COL32(120, 90, 0, 60), radius);
    d->AddRectFilled(a, b, hover ? glass::kYellowHover : glass::kYellow, radius);
    d->AddRect(a, b, IM_COL32(30, 27, 22, 64), radius, 0, 1.0f);
  }
  const float gh = std::min(h * 0.5f, 22 * u);
  const float gw = Glyph(nullptr, style, button, key, ImVec2(0, 0), gh, false);
  if (kFieldGlass && GameFontReady(GameFont::kHeadline)) {  // the label in the brush lettering, as the released buttons
    float cap = std::min(size * u * 0.78f, h * 0.36f);
    const float room = b.x - a.x - gw - 3 * 12 * u;
    if (const float tw = GameTextWidth(GameFont::kHeadline, cap, label); tw > room && tw > 0) cap *= room / tw;
    const float tw = GameTextWidth(GameFont::kHeadline, cap, label);
    const float x0 = a.x + (b.x - a.x - gw - 12 * u - tw) * 0.5f;
    Glyph(d, style, button, key, ImVec2(x0, (a.y + b.y) * 0.5f), gh);
    GameText(d, GameFont::kHeadline, cap, ImVec2(x0 + gw + 12 * u, (a.y + b.y) * 0.5f - cap * 0.5f), glass::kOnYellow, label);
    return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }
  float s = size * u;
  const float room = b.x - a.x - gw - 3 * 12 * u;
  if (const float tw = SpacedWidth(g_fonts.ui_bold, s, label, 0.5f * u); tw > room && tw > 0) s *= room / tw;
  const float tw = SpacedWidth(g_fonts.ui_bold, s, label, 0.5f * u);
  const float x0 = a.x + (b.x - a.x - gw - 10 * u - tw) * 0.5f;
  Glyph(d, style, button, key, ImVec2(x0, (a.y + b.y) * 0.5f), gh);
  Spaced(d, g_fonts.ui_bold, s, ImVec2(x0 + gw + 10 * u, (a.y + b.y) * 0.5f - s * 0.62f), glass::kOnYellow, label, 0.5f * u);
  return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
}

void Track(ImDrawList* d, ImVec2 a, ImVec2 b, float fraction, bool dark) {
  const float radius = (b.y - a.y) * 0.5f;
  d->AddRectFilled(a, b, IM_COL32(245, 241, 230, 31), radius);  // light and dark glass alike now
  const float x = a.x + (b.x - a.x) * std::clamp(fraction, 0.0f, 1.0f);
  if (x > a.x + 1)
    d->AddRectFilled(a, ImVec2(x, b.y), kFieldGlass ? kGreenBright : dark ? glass::kYellow : IM_COL32(217, 164, 0, 255), radius);
}

}  // namespace bf1943::kit

namespace bf1943::kit {
void Rail(ImDrawList* d, ImVec2 a, ImVec2 b, float u, ImU32 col) {
  if (kNewUi) return FilmGlass(d, a, b, u);
  d->AddRectFilled(a, b, col);
}
}  // namespace bf1943::kit
