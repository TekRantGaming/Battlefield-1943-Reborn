// The launcher's look, Version 1 "Field Report" (TekRantGaming's pick, 8 Nov 2026; the mockups on the canvas
// NuRomvsn2iGAKwH3kQ13eH): an olive backdrop with a map grid, field report paper with tape, stencil headings, typed
// captions, black tape strips for the button prompts and the red EARLY PLAYTEST stamp. And the button glyphs: King
// Kong's per button pictures (Kenney's CC0 Input Prompts, bf/glyphs), drawn from ImGui's font atlas, so a prompt
// costs nothing per frame; the Xbox 360's are drawn as the game draws its own (coloured discs).
//
// Sizes are the mockups' pixels at 720 lines: every function takes `u`, the display's height / 720.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include <imgui.h>

namespace bf1943::kit {

// ---- colours (the mockups' CSS)
constexpr ImU32 kPaper = IM_COL32(236, 229, 209, 255);      // #ece5d1
constexpr ImU32 kPaperDim = IM_COL32(220, 211, 184, 255);   // #dcd3b8, a box on the paper
constexpr ImU32 kPaperCard = IM_COL32(228, 220, 196, 255);  // #e4dcc4, a card or a row
constexpr ImU32 kPaperLight = IM_COL32(246, 241, 226, 255); // #f6f1e2, a text field
constexpr ImU32 kRule = IM_COL32(201, 191, 159, 255);       // #c9bf9f
constexpr ImU32 kBorder = IM_COL32(185, 174, 140, 255);     // #b9ae8c
constexpr ImU32 kInk = IM_COL32(34, 36, 27, 255);           // #22241b
constexpr ImU32 kInkSoft = IM_COL32(43, 42, 36, 255);       // #2b2a24
constexpr ImU32 kInkFaint = IM_COL32(90, 84, 64, 255);      // #5a5440
constexpr ImU32 kInkSection = IM_COL32(107, 100, 80, 255);  // #6b6450
constexpr ImU32 kGreen = IM_COL32(93, 138, 50, 255);        // #5d8a32, the selection
constexpr ImU32 kGreenShadow = IM_COL32(52, 82, 26, 255);   // #34521a
constexpr ImU32 kGreenBright = IM_COL32(143, 179, 79, 255); // #8fb34f, progress
constexpr ImU32 kGreenDark = IM_COL32(61, 107, 34, 255);    // #3d6b22, (MODERN)
constexpr ImU32 kBrown = IM_COL32(122, 75, 28, 255);        // #7a4b1c, (CLASSIC)
constexpr ImU32 kStrip = IM_COL32(20, 20, 18, 255);         // #141412, a prompt's tape
constexpr ImU32 kStripText = IM_COL32(242, 239, 230, 255);  // #f2efe6
constexpr ImU32 kCream = IM_COL32(241, 234, 211, 255);      // #f1ead3, headings on the backdrop
constexpr ImU32 kKhaki = IM_COL32(217, 207, 174, 255);      // #d9cfae
constexpr ImU32 kKhakiDim = IM_COL32(169, 154, 104, 255);   // #a99a68
constexpr ImU32 kKhakiText = IM_COL32(207, 198, 168, 255);  // #cfc6a8
constexpr ImU32 kBackText = IM_COL32(233, 226, 200, 255);   // #e9e2c8
constexpr ImU32 kGold = IM_COL32(201, 183, 122, 255);       // #c9b77a
constexpr ImU32 kStamp = IM_COL32(206, 62, 48, 242);        // the stamp's ink
constexpr ImU32 kStampEdge = IM_COL32(196, 52, 40, 217);
constexpr ImU32 kRed = IM_COL32(176, 52, 40, 255);          // an error on the paper

// ---- the season's look: Christmas, Version A "Silent Night" (TekRantGaming, 13 Dec 2026: "go ahead and build a ...
// We will be using this throughout our Christmas update, and we will switch back at the conclusion ... So don't
// completely bin the original UI"; the mockups in Recomp\ui-xmas). Switched by a game update, never by date or
// server: true for the Christmas update's builds, false again in the update after it. With it off every menu is the
// Field Report look exactly as before (nothing below draws, nothing is recoloured).
constexpr bool kChristmasMenus = false;  // ours: the season is over (TekRantGaming, 29 Dec 2026)
// kChristmasMenus, or (dev builds) BF_DEV_MENU_SEASON=off for the original look.
bool Christmas();
// The season's drawings and colours: Christmas() and not the new UI (kNewUi; the season's music and its event card stay).
bool ChristmasLook();
// The new UI's light Christmas dress (TekRantGaming, 18 Dec 2026: "save the current UI ... we will be going back to it
// after Christmas. But we now need just a light Christmas theme"): Field glass exactly as it is (its colours, its
// layout), with snow falling over the backdrop, snow lying along the big panels' top edges, and one string of lights
// with holly on the home's Quick Play card. false after Christmas gives Field glass back as saved (the git tag
// ui-field-glass-2026-12-18); BF_DEV_MENU_SEASON=off shows it too (dev builds).
constexpr bool kChristmasLight = false;
bool ChristmasLight();
// The light dress's string of lights and holly under a panel's top edge (nothing out of the light dress).
void ChristmasGarland(ImDrawList* d, ImVec2 a, ImVec2 b, float u);
// The night over the snow (our own drawing, no game art): sky, stars, the moon, snowy hills and pines, falling snow.
void ChristmasBackdrop(ImDrawList* d, ImVec2 size, float u);
// The falling snow alone (over the match behind the pause).
void ChristmasSnow(ImDrawList* d, ImVec2 size, float u, int flakes);
// Snow along a panel's top edge; with `lights` a string of coloured lights hung under it and holly at its corner. A
// panel from the top of the screen (a.y at 0) gets the lights alone.
void ChristmasTop(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool lights);
// The server type page's Christmas Event card picture (15 Dec 2026), drawn into a..b (our own drawing, no game art, so
// no picture file): a frozen lagoon at night, a snowy island with lit palms, a decorated tree and presents, the snow
// falling. Drawn whether or not the season's look is on (the card can show for a community event server later);
// `chosen` brighter, as the other cards' pictures.
void ChristmasCardArt(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool chosen);
// The colours of everything drawn into `d` since `start` (its vertex count then) turned to the season's: the field's
// green (the selection, the progress) to cranberry, the olive darks (the rails, the shades, the ink) to midnight
// blue. Pictures (the game's art, the map, the button glyphs) and our own season drawings keep theirs.
void ChristmasColours(ImDrawList* d, int start);
// A picture drawn this frame over a..b (DrawImageFile), and the top of the panel a paper at a..b belongs to: a
// picture's top when one sits on the paper's top edge (the Quick Play card's map over its paper), else a.y.
void ChristmasPicture(ImVec2 a, ImVec2 b);
float ChristmasPanelTop(ImVec2 a, ImVec2 b, float u);
// Vertices added to `d` while one of these lives keep their colours in ChristmasColours.
class KeepColours {
 public:
  explicit KeepColours(ImDrawList* d);
  ~KeepColours();

 private:
  ImDrawList* d_;
  int start_;
};

// ---- the new UI (0.4.8.12; TekRantGaming, 15 Dec 2026: "replace the UI with our new one ... all of it"; the approved
// mockups and the rules: docs/UI-REVAMP.md). Two surfaces: light frosted glass with a paper fibre ("onionskin") over a
// softened backdrop for the front end, dark "film" glass for the server browser and everything over a live match. On,
// the Field Report helpers below (Backdrop, Paper, PaperArt, Tape, FolderTab, PromptStrip, Heading, Brand, Stamp) draw
// the new look, so every page changes with them; the season's look (kChristmasMenus) draws nothing of its own.
// PLACEHOLDER, WORK IN PROGRESS: the new UI is a first pass to try the direction in the game, not the final design;
// any of its screens, colours, fonts or wording may change or be replaced before a release (docs/UI-REVAMP.md).
constexpr bool kNewUi = true;
// 18 Dec 2026, Version B "Field glass" (TekRantGaming: "the ... against the black background doesn't really work that
// well. So maybe we could go back to something like glass or something transparent", then "Build version B" and
// "it's the entire UI I want done in version B, the whole thing"; ui-themes/out/v12b_home_field.png and
// v12b_browser_field.png, ui-themes/menus_v12.py): the released menus' own marks on the new UI's layout. Olive glass
// you see the sky through (the backdrop frosted under it), the sky graded as the released menus' with their map grid,
// paper cards with ink, the game's brush lettering for headings, the green selection with the red tab, the inked
// stamp. The Field Report pages keep their own paper and ink (NewUi() in launcher_season.cpp no longer darkens them).
// False: the 17 Dec dark film glass.
constexpr bool kFieldGlass = true;
// The front end's glass (kFieldGlass: olive, see-through; else the 17 Dec dark film glass) and the ink on it. The
// names stay: kYellow is the primary action and the selection's colour (the field's green under kFieldGlass), kOnYellow
// the ink on it.
namespace glass {
constexpr ImU32 kTint = kFieldGlass ? IM_COL32(31, 33, 22, 160) : IM_COL32(26, 22, 18, 199);  // a panel
constexpr ImU32 kTintList = kFieldGlass ? IM_COL32(31, 33, 22, 172) : IM_COL32(26, 22, 18, 207);  // long lists
constexpr ImU32 kEdge = kFieldGlass ? IM_COL32(217, 207, 174, 46) : IM_COL32(245, 241, 230, 18);    // the 1 px edge
constexpr ImU32 kHighlight = kFieldGlass ? IM_COL32(241, 234, 211, 40) : IM_COL32(245, 241, 230, 24);  // the top's highlight
constexpr ImU32 kInk = kFieldGlass ? IM_COL32(241, 234, 211, 255) : IM_COL32(245, 241, 230, 255);   // cream
constexpr ImU32 kInk2 = kFieldGlass ? IM_COL32(226, 218, 190, 200) : IM_COL32(245, 241, 230, 166);  // notes
constexpr ImU32 kInk3 = kFieldGlass ? IM_COL32(217, 207, 174, 150) : IM_COL32(245, 241, 230, 120);  // the faintest
constexpr ImU32 kRule = kFieldGlass ? IM_COL32(217, 207, 174, 46) : IM_COL32(245, 241, 230, 31);    // separators
constexpr ImU32 kWell = kFieldGlass ? IM_COL32(241, 234, 211, 22) : IM_COL32(245, 241, 230, 16);    // a box on the glass
constexpr ImU32 kSelect = kFieldGlass ? IM_COL32(93, 138, 50, 235) : IM_COL32(242, 194, 48, 34);    // the selected row
constexpr ImU32 kOnYellow = kFieldGlass ? IM_COL32(241, 234, 211, 255) : IM_COL32(30, 27, 22, 255);  // ink on kYellow
constexpr ImU32 kOnYellow2 = kFieldGlass ? IM_COL32(241, 234, 211, 200) : IM_COL32(30, 27, 22, 190);
constexpr ImU32 kYellow = kFieldGlass ? IM_COL32(93, 138, 50, 255) : IM_COL32(242, 194, 48, 255);    // the primary action
constexpr ImU32 kYellowHover = kFieldGlass ? IM_COL32(108, 158, 60, 255) : IM_COL32(248, 208, 82, 255);
// A focus ring, a small mark, a lit outline on the glass (the field's green is too dark for a thin line on olive).
constexpr ImU32 kAccent = kFieldGlass ? IM_COL32(150, 190, 82, 255) : IM_COL32(242, 194, 48, 255);
constexpr ImU32 kYellowShadow = kFieldGlass ? IM_COL32(52, 82, 26, 255) : IM_COL32(120, 90, 0, 60);  // its under edge
constexpr ImU32 kRed = kFieldGlass ? IM_COL32(232, 128, 111, 255) : IM_COL32(230, 72, 86, 255);      // warnings, Quit
constexpr ImU32 kGreen = kFieldGlass ? IM_COL32(169, 204, 108, 255) : IM_COL32(88, 186, 116, 255);   // up to date, done
constexpr ImU32 kLink = IM_COL32(156, 207, 230, 255);
constexpr ImU32 kPlate = kFieldGlass ? IM_COL32(27, 29, 21, 175) : IM_COL32(24, 26, 28, 165);        // a prompt's plate
constexpr ImU32 kPlateEdge = kFieldGlass ? IM_COL32(217, 207, 174, 56) : IM_COL32(255, 255, 255, 46);
constexpr ImU32 kOnPlate = kFieldGlass ? IM_COL32(241, 234, 211, 240) : IM_COL32(245, 241, 230, 235);
}  // namespace glass
namespace film {
constexpr ImU32 kTint = kFieldGlass ? IM_COL32(27, 29, 21, 168) : IM_COL32(26, 22, 18, 204);  // a panel
constexpr ImU32 kRow = kFieldGlass ? IM_COL32(44, 47, 35, 214) : IM_COL32(42, 36, 30, 230);    // a row, a card
constexpr ImU32 kRowHover = kFieldGlass ? IM_COL32(58, 62, 46, 222) : IM_COL32(54, 47, 40, 235);
constexpr ImU32 kEdge = kFieldGlass ? IM_COL32(217, 207, 174, 46) : IM_COL32(245, 241, 230, 20);
constexpr ImU32 kText = glass::kInk;
constexpr ImU32 kText2 = kFieldGlass ? IM_COL32(226, 218, 190, 190) : IM_COL32(245, 241, 230, 153);
constexpr ImU32 kText3 = kFieldGlass ? IM_COL32(217, 207, 174, 140) : IM_COL32(245, 241, 230, 100);
constexpr ImU32 kRule = kFieldGlass ? IM_COL32(217, 207, 174, 50) : IM_COL32(245, 241, 230, 38);
constexpr ImU32 kSelect = glass::kSelect;  // the selected row's fill
constexpr ImU32 kRed = kFieldGlass ? IM_COL32(192, 57, 43, 255) : IM_COL32(200, 32, 47, 255);  // the official servers' mark
constexpr ImU32 kRedText = glass::kRed;
constexpr ImU32 kGreen = glass::kGreen;
constexpr ImU32 kEvent = kFieldGlass ? IM_COL32(47, 94, 122, 255) : IM_COL32(46, 125, 79, 255);  // the event pill
constexpr ImU32 kLink = IM_COL32(156, 207, 230, 255);
constexpr ImU32 kCyan = IM_COL32(62, 143, 176, 255);  // #3E8FB0: Reborn Operations
}  // namespace film
// Ink on a paper card (Card below; kFieldGlass's cards: the home's, the browser's server, the dialogs').
namespace paper {
constexpr ImU32 kFill = IM_COL32(236, 229, 209, 255);
constexpr ImU32 kInk = IM_COL32(34, 36, 27, 255);
constexpr ImU32 kInk2 = IM_COL32(90, 84, 64, 255);
constexpr ImU32 kInk3 = IM_COL32(107, 100, 80, 215);
constexpr ImU32 kRule = IM_COL32(34, 36, 27, 46);
constexpr ImU32 kWell = IM_COL32(34, 36, 27, 18);
constexpr ImU32 kRed = IM_COL32(176, 52, 40, 255);
constexpr ImU32 kLink = IM_COL32(47, 94, 122, 255);
constexpr ImU32 kGreen = IM_COL32(61, 107, 34, 255);
}  // namespace paper
// The inks of a sheet (Sheet below): a paper card's under kFieldGlass, the glass's otherwise.
struct Inks {
  ImU32 ink, ink2, ink3, rule, well, red, link, green, hover;
};
constexpr Inks kSheetInks = kFieldGlass ? Inks{paper::kInk, paper::kInk2, paper::kInk3, paper::kRule, paper::kWell, paper::kRed,
                                               paper::kLink, paper::kGreen, IM_COL32(93, 138, 50, 220)}
                                        : Inks{glass::kInk, glass::kInk2, glass::kInk3, glass::kRule, glass::kWell, glass::kRed,
                                               glass::kLink, glass::kGreen, IM_COL32(200, 150, 20, 170)};
// ---- fonts: the mockups' Big Shoulders Stencil Display, Special Elite and Oswald (all SIL OFL). Each is taken from
// <exe>\fonts when it is there; otherwise the nearest one on the PC: Windows' Stencil, Courier New Bold, and our
// Oswald.
struct Fonts {
  ImFont* stencil = nullptr;  // headings
  ImFont* typed = nullptr;    // captions, typed notes
  ImFont* ui = nullptr;       // Oswald Medium: rows and text
  ImFont* ui_bold = nullptr;  // Oswald Bold: buttons
  float stencil_squeeze = 1;  // a wide stand in (Windows' Stencil) drawn narrower, as the condensed original
};
const Fonts& GetFonts();
void LoadFonts(ImFontAtlas* atlas, const std::filesystem::path& exe_dir, ImFont* ui, ImFont* ui_bold);
// A Japanese font merged into `into`, which must be the font just added to the atlas (lang.h): ours, Noto Sans JP
// (fonts\NotoSansJP-Bold.otf or -Medium.otf), else the PC's own. Nothing when none is found.
void MergeJapanese(ImFontAtlas* atlas, const std::filesystem::path& exe_dir, ImFont* into, float size, bool bold,
                   float scale = 0.86f, float drop = 0.06f);
// Every font in the atlas rasterized at the display's own pixel density (Windows display scaling), once a frame
// before any of our text is drawn. Without it, text drawn straight into a draw list (all of our menus) was made at
// the window's logical size and stretched by the scaling: at 250% a caption was a 10 pixel glyph drawn 25 high.
void MatchTextToDisplay(ImGuiIO& io);

// ---- drawing helpers
float TextWidth(ImFont* f, float size, const std::string& t);
// ImDrawList::AddText placed exactly at `at` on the display's own pixel (not at a whole pixel of the scaled size).
void PixelText(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const char* t);
// ImDrawList::AddText for the menu pages, at the kit's readable size (TypedScale), as TextWidth measures it.
void AddText(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const char* t, const char* end = nullptr,
             float wrap = 0);
// Text with letter spacing `track` (CSS letter-spacing), optionally squeezed for the stencil stand in.
float Spaced(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const std::string& t, float track);
float SpacedWidth(ImFont* f, float size, const std::string& t, float track);
// While held: the typed captions drawn as given, not put in sentence case (a caption already in sentence case and
// wrapped over lines, whose later lines start mid sentence).
struct KeepCase {
  KeepCase();
  ~KeepCase();
};
// A stencil heading (squeezed if the font is the stand in), fitted to max_w by shrinking. Returns its width.
float Heading(ImDrawList* d, float size, ImVec2 at, ImU32 col, const std::string& t, float track, float max_w = 0);
// Wrapped text; returns its height.
float Wrapped(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const std::string& t, float wrap);
float WrappedHeight(ImFont* f, float size, const std::string& t, float wrap);

// Everything drawn while one of these lives is turned by `degrees` round `centre` (the mockups' slightly turned
// papers and stamps).
class Turn {
 public:
  Turn(ImDrawList* d, ImVec2 centre, float degrees);
  ~Turn();

 private:
  ImDrawList* d_;
  int start_;
  ImVec2 centre_;
  float degrees_;
};

// The olive backdrop with its map grid. With `over_game` above 0 the game's own picture shows through (the
// mockups' "Backdrop: art from your game files"): it is darkened by that much instead of covered.
void Backdrop(ImDrawList* d, ImVec2 size, float u, float over_game);
// The paper: its shadow, a slightly torn outline, the grain. Draw it inside a Turn to tilt it.
void Paper(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool torn = true);
void Tape(ImDrawList* d, ImVec2 centre, float w, float h, float degrees);
// "BATTLEFIELD 1943 REBORN" at the top left of every launcher page.
void Brand(ImDrawList* d, ImVec2 at, float u);
// "N of M" with its bar, its right edge at `right_top`.
void StepBar(ImDrawList* d, ImVec2 right_top, float u, int step, int of);
// The EARLY PLAYTEST / ALPHA · SUBJECT TO CHANGE stamp, centred at `centre`. `scale` 1 is the launcher's.
void Stamp(ImDrawList* d, ImVec2 centre, float u, float degrees, float scale = 1, bool backed = false);
bool WatermarkOn();  // bf_playtest_watermark
bool StatsNoticeOn();  // bf_playtest_stats_notice

// ---- button glyphs
enum class Button { kA, kB, kX, kY, kLB, kRB, kLT, kRT, kStart, kBack, kDpad, kDpadUp, kLS, kRS, kKey };
enum class Style { kXbox360, kXboxSeries, kPlayStation3, kPlayStation5, kSteamDeck, kKeyboard };
// The style from the Button prompts setting ("auto" follows the device last used: a controller's Xbox 360 look, or
// the keyboard's keys).
Style StyleFor(const std::string& setting, bool keyboard_last);
const char* StyleName(Style s);
// One button, `h` tall, its left middle at `at`; `key` is the keyboard's key for it (a key name as the glyph files
// have them: Enter, Esc, E, F8...). Returns the width; draws nothing with draw false.
float Glyph(ImDrawList* d, Style style, Button b, const std::string& key, ImVec2 at, float h, bool draw = true);
// A controller picture of the style's set by its file name (stick_lr, stick_r_ud, ...), `h` tall, its left middle at
// `at`; the Xbox 360 style (which has no pictures of its own) the Xbox Series'. Returns the width, 0 when not there.
float GlyphPicture(ImDrawList* d, Style style, const std::string& name, ImVec2 at, float h, bool draw = true);
void SetGlyphDir(const std::filesystem::path& dir);  // <exe>\glyphs
// A PNG file (made from the player's game files: the map pictures) drawn to fill a..b, cropped to its shape, or with
// stretch its whole picture squeezed to a..b (the game's square startup cards, drawn 16:9 as the console showed them).
// False while the file is not there (nothing drawn).
// `fit`: King Kong's DrawCover (a shape far from the box's shown whole over itself cropped and dimmed, else cropped);
// `max_width`: kept no wider than that in the font atlas (0: as it is).
bool DrawImageFile(ImDrawList* d, const std::filesystem::path& file, ImVec2 a, ImVec2 b, bool stretch = false,
                   bool fit = false, int max_width = 0, ImU32 tint = IM_COL32(255, 255, 255, 255));
// The picture file's size in pixels (0 x 0 while it is not there or not decoded yet).
ImVec2 ImageFileSize(const std::filesystem::path& file);
// The picture file's place in the font atlas (the texture coordinates of its whole picture) and its size in pixels,
// for a caller that draws parts of it with ImGui::GetIO().Fonts->TexRef (the pause menu's map and its icons). False
// while the file is not there.
bool ImageFileUv(const std::filesystem::path& file, ImVec2& uv0, ImVec2& uv1, int& w, int& h);

// ---- the game's own menu art and fonts (TekRantGaming, 12 Nov 2026: the player's game files hold the menus' logo, atlases,
// insignia, portraits, brush strokes and fonts; shader_prep.cpp ExtractMenuArt cuts them into user\cache\extracted\menu
// after the game is installed, bf_font.cpp reads the fonts). Never shipped; until they are there, the launcher
// draws with its own fonts and colours.
// BF_DEV_NO_GAME_ART=1 (dev builds, README screenshots, 15 Nov 2026): the menus as before the game is installed: no
// art, pictures or fonts from the player's game files (SetMenuArtDir keeps none, DrawImageFile refuses
// cache\extracted), our own and the system's stand ins instead. Always false in a release build.
bool NoGameArt();
void SetMenuArtDir(const std::filesystem::path& dir);  // user\cache\extracted\menu (the user folder is three up)
const std::filesystem::path& MenuArtDir();
// A piece of the menu art by its name (logo, backdrop, brush_bar, portrait_us_rifleman, rank_07, glyph_a, flag_us,
// compass...), drawn to fill a..b (cropped to the box's shape, or with stretch squeezed into it), tinted. False
// (nothing drawn) until the art is there.
bool Art(ImDrawList* d, const char* name, ImVec2 a, ImVec2 b, bool stretch = false, ImU32 tint = IM_COL32(255, 255, 255, 255));
// A piece of art `h` tall at its own shape, its left middle at `at`; returns the width (0 when not there).
float ArtAt(ImDrawList* d, const char* name, ImVec2 at, float h, ImU32 tint = IM_COL32(255, 255, 255, 255), bool draw = true);
ImVec2 ArtSize(const char* name);
// The card paper (the game's own, from its logo cards) over a..b: the plain paper colour until it is there.
void PaperArt(ImDrawList* d, ImVec2 a, ImVec2 b);
// A manila folder's tab (0.4.2): slanted sides, rounded shoulders, standing on the line b.y. `front` is the open
// folder's (the paper's colour, no line under it); the others are a darker manila behind it, lighter under the
// pointer. The label's ink goes on either.
void FolderTab(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool front, bool over);
// The game's fonts: headline_large (Artbrush, headings), headline_medium (rows), normal_large and normal_medium
// (Eurostile Bold Condensed: buttons, labels), list_header (Century Schoolbook Bold Italic: table headers), list_item,
// headnumbers. Text with its capitals `cap` pixels high from `at` (the capitals' top left), `track` pixels added after
// each glyph; until the font is ready, our nearest font (the stencil, Oswald, the typed one). Returns the width.
enum class GameFont { kHeadline, kHeadlineMedium, kText, kTextMedium, kListHeader, kListItem, kNumbers };
float GameText(ImDrawList* d, GameFont f, float cap, ImVec2 at, ImU32 col, const std::string& t, float track = 0);
float GameTextWidth(GameFont f, float cap, const std::string& t, float track = 0);
bool GameFontReady(GameFont f);
// An alpha mask (`size` x `size`, one byte a pixel; King Kong's brand marks, steam_icon.inc, discord_icon.inc) drawn
// into a .. b in `tint`, kept in the font atlas under `key`. False when the atlas has no room for it.
bool DrawMask(ImDrawList* d, const char* key, const unsigned char* mask, int size, ImVec2 a, ImVec2 b, ImU32 tint);

// A prompt on its black tape strip: the glyph, then the label (as the mockups, "A  CHOOSE GAME FILES"). Returns its
// rectangle's width; `hovered` and the return of Clicked tell the mouse.
struct Strip {
  ImVec2 a, b;
  bool hovered = false, clicked = false;
};
Strip PromptStrip(ImDrawList* d, ImVec2 at, float u, Style style, Button button, const std::string& key,
                  const std::string& label, float size = 18, bool green = false, bool draw = true);

// ---- the new UI's pieces (kNewUi above, docs/UI-REVAMP.md)
// The menu backdrop, softened (the game's own menu picture once it is there, blurred a little, darker and less
// saturated, its edges shaded: nothing near pure white); before the game files, our own sky. With `over_game` above 0
// nothing is drawn but a darkening of the live match by that much.
// A dark side panel (a rail of rows, a card over a picture): the flat dark fill `col` of the Field Report look, or the
// new UI's dark film glass.
void Rail(ImDrawList* d, ImVec2 a, ImVec2 b, float u, ImU32 col);
void SoftBackdrop(ImDrawList* d, ImVec2 size, float u);
// A light glass panel: its shadow, the backdrop under it frosted, the cream tint, the paper fibre, the edge.
// `radius` 0: the standard 10 px (1080 lines). `tint` kTint or kTintList.
void Glass(ImDrawList* d, ImVec2 a, ImVec2 b, float u, ImU32 tint = glass::kTint, float radius = 0);
// A dark glass panel (the browser, the pause): shadow, the warm near-black tint, the edge. `tint` film::kTint or kRow.
void FilmGlass(ImDrawList* d, ImVec2 a, ImVec2 b, float u, ImU32 tint = film::kTint, float radius = 0);
// A paper card (kFieldGlass): its shadow, the game's card paper (or the plain paper colour), a faint grain; ink on it
// in paper::. `radius` 0: 3 px at 720 lines.
void Card(ImDrawList* d, ImVec2 a, ImVec2 b, float u, float radius = 0);
// A sheet: a paper Card under kFieldGlass, Glass otherwise; its ink kSheetInks.
void Sheet(ImDrawList* d, ImVec2 a, ImVec2 b, float u);
// A small dark glass plate (a prompt on the backdrop, the players online, the version).
void Plate(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool hovered = false);
// The selected row: a lighter fill, a yellow edge on its left and a ring (light glass; `dark` for film glass).
void SelectedRow(ImDrawList* d, ImVec2 a, ImVec2 b, float u, bool dark = false);
// The primary button: yellow, its glyph and its label in ink. True when clicked.
bool PrimaryButton(ImDrawList* d, ImVec2 a, ImVec2 b, float u, Style style, Button button, const std::string& key,
                   const std::string& label, float size = 22);
// A thin progress track with a yellow fill (light glass; `dark` for film glass).
void Track(ImDrawList* d, ImVec2 a, ImVec2 b, float fraction, bool dark = false);
// The paper fibre alone over a..b (an image, a card), at `alpha`.
void Fibre(ImDrawList* d, ImVec2 a, ImVec2 b, float u, float alpha, float radius = 0);
// The new UI's fonts: Oswald Bold for headings and buttons, Oswald Medium for rows, the body font for paragraphs,
// Special Elite for the typed details.
ImFont* BodyFont();
// A label kept in capitals (our translations' keys) in sentence case for the new UI: "SERVER BROWSER" -> "Server
// browser"; names keep their capitals (Discord, LAN, Wake Island). A label with any small letter is returned as it is.
std::string Sentence(const std::string& t);
void SetBodyFont(ImFont* f);


}  // namespace bf1943::kit
