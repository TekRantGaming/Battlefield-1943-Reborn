// The Christmas event's HUD in the game's own manner (TekRantGaming, 13 Dec 2026: "fit the event's UI into the game's
// pre-existing UI wherever possible", the game's real wrench icon on Wake Island for one). Shared by the three modes'
// HUDs (xmas_boss_client.cpp, xmas_coral_client.cpp, xmas_presents_client.cpp).
//
// What is the game's own here, read from the player's game files at run time and never shipped (shader_prep.cpp
// CutHudPieces cuts them into user\cache\extracted\menu; bf_font.cpp reads the fonts):
//   - the fonts: Eurostile Bold Condensed (the HUD's messages: "IMPERIAL NAVY CAPTURED") and Artbrush (its big word:
//     "VILLAGE"), and the HUD's way with them: dark letters with a thin light edge;
//   - the ticket bars (their white frames, blue and red fills, the small flags), the repair tool's wrench, the
//     conquest flags (white, blue, red), the objective diamond, the tagged vehicle's corners, the player's arrow and
//     the name tag's health bar.
// Until the pieces are in the cache (a game that has not made them yet, or BF_DEV_NO_GAME_ART), each draws a stand in
// of ours in the same place and colours.
#pragma once

#include <cstdint>
#include <string>

#include <imgui.h>

namespace bf1943::xmas_hud {

// ---- the game's HUD colours (sampled from its HUD atlas)
constexpr ImU32 kInk = IM_COL32(14, 14, 12, 255);       // the messages' letters
constexpr ImU32 kHalo = IM_COL32(228, 228, 224, 255);   // their light edge
constexpr ImU32 kWhite = IM_COL32(244, 244, 240, 255);  // letters on a fill, the frames
constexpr ImU32 kShade = IM_COL32(10, 10, 8, 255);      // the edge of light or coloured letters
constexpr ImU32 kBlue = IM_COL32(47, 101, 163, 255);    // the US ticket fill (its top)
constexpr ImU32 kRed = IM_COL32(164, 61, 47, 255);      // the Japanese one
constexpr ImU32 kGold = IM_COL32(252, 200, 96, 255);    // the objective diamond
constexpr ImU32 kGrey = IM_COL32(206, 206, 204, 255);   // the neutral flag
constexpr ImU32 kGreen = IM_COL32(86, 132, 66, 255);    // the spawn circle (the tree's first stage)
constexpr ImU32 kViolet = IM_COL32(112, 76, 156, 255);  // (ours: the tree's storm; the game has none)

ImU32 WithAlpha(ImU32 c, int alpha);
// An event colour of ours (the banners' and lines' old palette) as the game's nearest: reds the ticket red, blues the
// ticket blue, golds and yellows the diamond's gold, everything else (creams, greens, violets) the messages' ink.
ImU32 Tone(ImU32 ours);

// ---- the HUD's stage: the game lays its HUD out on a 1280 x 720 stage scaled to the screen's height and centred
// (the ticket bars stay in the middle on a wider screen).
struct Stage {
  float x0 = 0, y0 = 0, k = 1;  // its top left on the screen, its pixels a stage pixel
  ImVec2 At(float x, float y) const { return ImVec2(x0 + x * k, y0 + y * k); }
};
Stage HudStage(const ImVec2& display);

// ---- text in the HUD's fonts. `cap` is the capitals' height in screen pixels, `at` their top left. Dark letters get
// the game's light edge; light and coloured letters a dark one. Japanese (and anything the game's fonts lack) is drawn
// in ours. Each returns the text's width.
enum class Face {
  kText,       // Eurostile Bold Condensed (the game's normal_large): lines, labels, the feed
  kTextSmall,  // its smaller cut (normal_medium)
  kHeadline,   // Artbrush (headline_large): banners' titles, big words
  kNumbers,    // Artbrush's figures (headnumbers): points
};
float Width(Face f, float cap, const std::string& t, float track = 0);
float Text(ImDrawList* d, Face f, float cap, ImVec2 at, ImU32 col, const std::string& t, float track = 0);
// Centred on `cx`; with `max_w` above 0, made smaller until it fits.
float Centred(ImDrawList* d, Face f, float cap, float cx, float y, ImU32 col, const std::string& t, float track = 0,
              float max_w = 0);
// Its right end at `right`.
float Right(ImDrawList* d, Face f, float cap, float right, float y, ImU32 col, const std::string& t, float track = 0);

// ---- the game's pieces
// True once the HUD's pieces are in the cache (else the stand ins draw).
bool Ready();
// A piece by its cache name (hud_wrench, world_flag_blue, world_diamond...) `h` high at its own shape, centred on `c`,
// tinted; rotated by `angle` (radians) when not 0. Returns its width (0: not there, nothing drawn).
float Icon(ImDrawList* d, const char* name, ImVec2 c, float h, ImU32 tint = IM_COL32(255, 255, 255, 255), float angle = 0);
// The repair tool's wrench (the wrench in its ring), `h` high, centred on `c`; ours drawn until the game's is there.
void Wrench(ImDrawList* d, ImVec2 c, float h, ImU32 tint = IM_COL32(255, 255, 255, 255));
// A conquest flag for a side: 1 the player's (blue), 2 the other (red), 0 nobody's (white).
const char* FlagIcon(int side, bool small = false);

// ---- bars
// One of the game's ticket bars as the game draws it: `top_left` on the stage's scale `k` (180 x 17 stage pixels),
// filled `fill` of its well from the flag's end, blue (the player's side, as the game's HUD colours it) or red, with
// the US or the Japanese small flag at the side `flag_right` says (the home bar's on its right, the away bar's on its
// left).
void TicketBar(ImDrawList* d, ImVec2 top_left, float k, float fill, bool blue, bool flag_right, bool us_flag);
// The ticket bar's frame stretched to a..b without its flag (the game's look for a bar of ours: the tree's, Santa's,
// the carriers'), its well filled from the left with the game's fill in `tint` (the US or Japanese fill itself when
// `tint` is kBlue or kRed).
void Bar(ImDrawList* d, ImVec2 a, ImVec2 b, float fill, ImU32 tint);
// The name tag's health bar over a soldier, as the game's (its frame and its white fill tinted), `w` wide, centred on
// `c`.
void TagBar(ImDrawList* d, ImVec2 c, float w, float fill, ImU32 tint);

// ---- plates
// The game's black brush stroke (its menus' heading plate) over a..b, or laid on the quad q (corners clockwise from
// the top left). With `opaque`, a solid core under it: it hides what is under it (the game's own end of round banner).
void Plate(ImDrawList* d, ImVec2 a, ImVec2 b, bool opaque = false, int alpha = 255);
void PlateQuad(ImDrawList* d, const ImVec2 q[4], bool opaque = false);

// ---- banners and lines
// The game's capture message manner: a title in Artbrush, big, and its line in Eurostile under it, centred on `cx`
// from `y` (no box: the game draws none), fitted to `max_w`, faded by `alpha` (0..255). Returns its height.
float Banner(ImDrawList* d, float cx, float y, float u, const std::string& title, const std::string& line, ImU32 colour,
             int alpha, float max_w);

// ---- markers in the world
// A place on screen: the game's icon `icon` (a flag, the diamond...), `h` high, its label and distance under it in
// the HUD's text. Off screen with `edge`: the game's arrow at the screen's edge, turned to it, the label beside it.
void MarkerOn(ImDrawList* d, ImVec2 at, float u, const char* icon, ImU32 tint, const std::string& text, float h = 0);
void MarkerEdge(ImDrawList* d, ImVec2 c, ImVec2 dir, float u, ImU32 tint, const std::string& text);

}  // namespace bf1943::xmas_hud
