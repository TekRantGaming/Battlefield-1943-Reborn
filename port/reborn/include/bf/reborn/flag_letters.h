// Where the lettered copies of the capture points' flags lie in the game's icon sheet (menu/minimap/icons0, 512 x 256), for the
// lettered flags of Large Conquest: three colours of each letter from A to K (docs/r2d/large-map.md).
//
// A flag's place is 32 x 32, but its picture fills only x 3 to 27 and y 7 to 22 of it, so places overlap by their empty borders.
// No frame of the game's own icons (menu/minimap/icons_data) touches a picture here. The two markers of 64 x 64 at 0, 0 and 64, 0
// stay the game's: the second one stands on enemy planes in a fighter's cockpit view, and in 0.4.9 it showed four of our flags
// (report 184), as their room had been taken for a helicopter's. Capture the Flag's two national flags (24 x 16 with their
// border) are in two gaps that no flag's place reaches.
#pragma once

namespace bf::reborn::flag_letters
{

struct Place { int x, y; };

inline constexpr int kLetters = 11;
inline constexpr int kFlagX0 = 3, kFlagY0 = 7, kFlagX1 = 28, kFlagY1 = 23; // the picture in its place

// Three a letter (white, blue, red), the letters in order.
inline constexpr Place kPlaces[kLetters * 3] = {
    {480, 0},   {480, 25},  {480, 50},  {480, 75},  {480, 100}, {480, 125}, {480, 150}, {480, 175}, {480, 200}, {452, 223}, {451, 0},   {451, 25},
    {451, 50},  {451, 75},  {451, 100}, {451, 125}, {451, 150}, {451, 175}, {423, 199}, {423, 224}, {422, 0},   {422, 25},  {422, 50},  {422, 75},
    {422, 100}, {422, 125}, {422, 150}, {393, 0},   {393, 25},  {393, 50},  {393, 75},  {393, 100}, {393, 125},
};
inline constexpr Place kNationalPlaces[2] = {{296, 239}, {398, 158}}; // 22 x 14, the United States and Japan

constexpr int place_of(int x, int y) // which one, or -1
{
    for (int i = 0; i < kLetters * 3; ++i)
        if (kPlaces[i].x == x && kPlaces[i].y == y) return i;
    return -1;
}

// The row under the ticket bars (1,280 x 720 points) with more flags than the original's five: as wide as the two bars, with the
// same distance from each flag to the next (TekRantGaming, 31 December 2026; before that in groups, one for each island).
struct Row { float x, step, size; };
inline constexpr float kRowLeft = 456, kRowRight = 824;
constexpr Row row(int slot, int count) // where flag `slot` of `count` begins, and how large its place is
{
    const float room = (kRowRight - kRowLeft) / float(count), step = room < 34 ? room : 34;
    const float size = step * 32.0f / 25.0f < 32 ? step * 32.0f / 25.0f : 32; // the picture is 25 of the place's 32 wide
    const float left = (kRowLeft + kRowRight - step * float(count)) / 2;
    return {left + step * float(slot) - (size - step) / 2, step, size};
}

} // namespace bf::reborn::flag_letters
