// Colour vision (Settings > Accessibility > Colour vision; TekRantGaming, 17 Dec 2026: "colorblind settings").
//
// For Protanopia, Deuteranopia and Tritanopia the game swaps its HUD's team colours for a palette made for that colour
// vision, and can run a correction filter over the whole picture at the player's strength (NativeXRenderer D1211).
//
// The colours the game draws its teams in were measured in a match (run probe1, 17 Dec 2026: the map icons' tint at
// sub_8241FA58's r4 and the text colour word at the text renderer's +192): friendly #416DAA (icons and names), enemy
// #AA4941 (names; the map's enemy icons the same red), the squad our squad colour (squad_colors.cpp). Checked against
// the three colour visions, those fail in ways players notice (tools/colour_vision_check.py): to a protanope the enemy
// red is a dark olive (#615B40) with 2.6:1 contrast on a night scene; to a deuteranope the squad's green and the enemy's
// red are one hue (yellow), told apart only by lightness; to a tritanope friendly and squad are both cyan.
//
// THIS FILE IS DATA FOR tools/colour_vision_check.py TOO: it reads the palettes ("// palette <vision>" then
// "{kRole, 0xRRGGBB},"), the pairs that must differ ("// pair <role> <role>") and the filters ("// filter <vision>"
// then three "{a, b, c}," rows). Change a colour here, run the check: every pair must stay apart for normal vision and
// the palette's own (CIEDE2000 >= 20, and >= 15 in hue alone) and every colour must keep 3:1 contrast on a night scene,
// with the filter off and at full strength.

#pragma once

#include <cstdint>
#include <vector>

namespace bf1943::cv {

enum Vision { kOff = 0, kProtanopia = 1, kDeuteranopia = 2, kTritanopia = 3, kVisionCount };
enum Role { kFriendly = 0, kEnemy = 1, kSquad = 2, kNeutral = 3, kRoleCount };

struct RoleColour {
  Role role;
  uint32_t rgb;  // 0xRRGGBB
};

// pair Friendly Enemy
// pair Squad Enemy
// pair Neutral Enemy
// pair Neutral Friendly
// pair Squad Friendly
// pair Neutral Squad

// The game's own (measured; not checked: these are what the modes replace).
inline constexpr RoleColour kGameColours[kRoleCount] = {
    {kFriendly, 0x416DAA},
    {kEnemy, 0xAA4941},
    {kSquad, 0x4CFF5B},
    {kNeutral, 0xEBEBE4},
};

inline constexpr RoleColour kPalettes[kVisionCount][kRoleCount] = {
    {},
    // palette protanopia
    {
        {kFriendly, 0x3979FF},
        {kEnemy, 0xEBC84E},
        {kSquad, 0xD94383},
        {kNeutral, 0xEBEBE4},
    },
    // palette deuteranopia
    {
        {kFriendly, 0x75ABC3},
        {kEnemy, 0xC69950},
        {kSquad, 0x3352FF},
        {kNeutral, 0xEBEBE4},
    },
    // palette tritanopia
    {
        {kFriendly, 0x6E58DF},
        {kEnemy, 0xE06131},
        {kSquad, 0x5BE88C},
        {kNeutral, 0xEBEBE4},
    },
};

// The correction filters at full strength, for linear light (rows): Daltonisation (Fidaner, Lin and Ozguven 2005, as
// in daltonize.org): what the viewer's type cannot see (the colour less its simulation, Machado, Oliveira and Fernandes
// 2009 at severity 1.0) moved into channels they can see. Protanopia and Deuteranopia shift it into green and blue,
// Tritanopia into red and green. One matrix each: I + C (I - S). Rows sum to 1, so white and greys stay as they are.
// At a strength s the game sends I + s (M - I).
inline constexpr float kFilters[kVisionCount][3][3] = {
    {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
    // filter protanopia
    {
        {1.0f, 0.0f, 0.0f},
        {0.4789f, 0.4769f, 0.0442f},
        {0.5973f, -0.6887f, 1.0914f},
    },
    // filter deuteranopia
    {
        {1.0f, 0.0f, 0.0f},
        {0.1628f, 0.725f, 0.1122f},
        {0.4547f, -0.6454f, 1.1907f},
    },
    // filter tritanopia
    {
        {0.7412f, -0.4072f, 0.666f},
        {0.0751f, 0.5852f, 0.3397f},
        {0.0f, 0.0f, 1.0f},
    },
};

// The vision chosen now (bf_colour_vision; off on a server), and a role's colour in it (0xRRGGBB): the palette's, or
// with the setting off the game's own.
Vision Chosen();
uint32_t Colour(Role role);
bool Recolouring();  // a mode is on
// For our own drawing (ImGui's IM_COL32 packs red in the low byte): the palette's colour for a role with a mode on,
// else `own` (each place keeps its own shade of the team's colours then).
inline uint32_t Im(Role role, uint32_t own) {
  if (!Recolouring()) return own;
  const uint32_t c = Colour(role);
  return (own & 0xFF000000u) | (c & 0xFF) << 16 | (c & 0xFF00) | ((c >> 16) & 0xFF);
}

// colour_vision.cpp, from the game's hooks:
void Tick();                                                             // auto_join.cpp's pad hook: the filter
void MapIcon(uint8_t* base, uint32_t vec);                               // flash_mouse.cpp: a map icon's tint
bool TextColour(uint8_t* base, uint32_t renderer, uint32_t& restore);    // clan_tag_colours.cpp: a text run's colour
int RecolourFlags(std::vector<uint8_t>& rgba, uint32_t width, int scale);  // hud_glyphs.cpp: the atlas's flags

// squad_colors.cpp's scan of guest memory (once a level, and at once when the colours change): the level's HUD data
// holds the friendly and enemy colours as floats (the in-world markers over team mates and vehicles are drawn in
// them; run t1_all: still the game's blue with only the map icon hook), and the Flash HUD as 0xAARRGGBB words. Every
// copy of a friendly or enemy colour the game or a palette put there goes to the colour wanted now.
struct TeamSwap {
  float from[8][3];
  uint32_t from_rgb[8];
  int role[8];  // kFriendly or kEnemy
  int n = 0;
  float to[2][3];
  uint32_t to_rgb[2];
};
TeamSwap TeamSwapNow();
// At guest address `at`: 1 a float colour swapped, 2 a Flash word swapped, 0 nothing there.
int SwapTeamAt(uint8_t* base, uint32_t at, const TeamSwap& swap);

}  // namespace bf1943::cv
