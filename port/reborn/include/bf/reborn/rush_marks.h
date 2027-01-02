// The mark of an M-COM Station in Rush: a letter in a blue square for the side that guards it, in a red diamond for the side
// that wants it, in the colours and with the edge of the game's own flags. Four small pictures of it lie in the game's icon sheet
// (menu/minimap/icons0, 512 x 256), in room that neither its icons nor the lettered flags use (flag_letters.h), so the game's own
// maps draw them. The marks in the world and under the ticket bars are the same shapes, drawn sharp (game/rush_ui.inc).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bf::reborn::rush
{

inline constexpr int kMarkW = 30, kMarkH = 21; // as much of the sheet as a flag of the maps takes (20 x 14 on the screen)
struct MarkPlace { int x, y; };
constexpr MarkPlace mark_place(int station, bool own) { return {340 + kMarkW * station, 213 + (own ? 0 : kMarkH)}; }

// How far a point is outside of the shape (negative: inside), the shape's middle at 0, 0 and `r` from there to its edge or corner.
inline float mark_edge(float x, float y, float r, bool own)
{
    x = std::fabs(x), y = std::fabs(y);
    if (!own)
        return (x + y - r) * 0.70710678F;
    const float corner = r * 0.22F, dx = x - (r - corner), dy = y - (r - corner);
    return std::hypot(std::max(dx, 0.0F), std::max(dy, 0.0F)) + std::min(std::max(dx, dy), 0.0F) - corner;
}

struct MarkColour { uint8_t r, g, b; };
inline constexpr MarkColour kMarkTop[2] = {{161, 61, 46}, {46, 100, 160}}, kMarkBottom[2] = {{128, 39, 29}, {29, 77, 126}}; // the other side's, one's own
inline constexpr MarkColour kMarkRim = {18, 13, 20};

// The four pictures, into the sheet as rows of R, G, B, A, `aw` wide, `s` times the original's size. `letter(station, which, x, y)`
// is the letter's mask (which 0) or that of its edge (1), 0 to 1, at a point of a letter's box of 16 x 14.
template <class Letter>
void draw_marks(uint8_t *rgba, int aw, int s, const Letter &letter)
{
    for (int station = 0; station < 2; ++station)
        for (int own = 0; own < 2; ++own)
        {
            const MarkPlace at = mark_place(station, own != 0);
            for (int y = 0; y < kMarkH * s; ++y)
                for (int x = 0; x < kMarkW * s; ++x)
                {
                    const float px = (float(x) + 0.5F) / float(s), py = (float(y) + 0.5F) / float(s);
                    const float out = mark_edge(px - 15.0F, py - 10.5F, own ? 7.9F : 9.6F, own != 0);
                    const auto cover = [&](float edge) { return std::clamp((edge - out) * float(s) + 0.5F, 0.0F, 1.0F); };
                    const float rim = cover(1.0F), fill = cover(0.0F), down = std::clamp((py - 2.0F) / 17.0F, 0.0F, 1.0F);
                    const int lx = x - 7 * s, ly = y - (7 * s) / 2;
                    const bool in = lx >= 0 && ly >= 0 && lx < 16 * s && ly < 14 * s;
                    const float ink = in ? letter(station, 0, lx, ly) : 0.0F, dark = in ? letter(station, 1, lx, ly) * 0.55F : 0.0F;
                    const auto mix = [&](uint8_t top, uint8_t bottom, uint8_t edge) {
                        float v = float(top) + (float(bottom) - float(top)) * down;
                        v += (std::min(255.0F, v * 1.35F + 14.0F) - v) * fill * (1.0F - cover(-1.1F)) * std::clamp(1.0F - down * 2.2F, 0.0F, 1.0F); // light on the upper edge
                        v = float(edge) + (v - float(edge)) * fill;
                        v += (float(edge) - v) * dark;
                        v += (248.0F - v) * ink;
                        return uint8_t(std::clamp(v + 0.5F, 0.0F, 255.0F));
                    };
                    uint8_t *p = rgba + (size_t(at.y * s + y) * size_t(aw) + size_t(at.x * s + x)) * 4;
                    p[0] = mix(kMarkTop[own].r, kMarkBottom[own].r, kMarkRim.r);
                    p[1] = mix(kMarkTop[own].g, kMarkBottom[own].g, kMarkRim.g);
                    p[2] = mix(kMarkTop[own].b, kMarkBottom[own].b, kMarkRim.b);
                    p[3] = uint8_t(rim * 255.0F + 0.5F);
                }
        }
}

} // namespace bf::reborn::rush
