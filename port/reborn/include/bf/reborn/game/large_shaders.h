// The ground of an island compares its height with numbers written into its shaders: where the beach is wet, where the sea
// turns dark. They are the heights of the island's own level. On the large map every sea lies at one height, so the numbers of
// an island that was lifted are lifted too.
//
// A shader in the level's file is a container (0x102A1100): a head of nine words, the table of its numbers (first register,
// how many, where), then the numbers and the program. A number may serve two ends, so each is moved only when every instruction
// that reads it takes it as a height: as what is added to or taken from another value.
#pragma once
#include "large_level.h"

#include <bit>
#include <cmath>
#include <initializer_list>

namespace bf::reborn::large
{

struct Shaders
{
    int moved = 0, places = 0, borrowed = 0, unlike = 0;

    void lift(Bytes &b, const Island &island)
    {
        const float by = float(island.up) * 1000.0f / 65535.0f;
        const bool iwo = std::string_view(island.folder) == "iwo_jima_s";
        for (size_t h = 0; h + 36 <= b.size(); ++h)
            if (b[h] == 0x10 && b[h + 1] == 0x2A && b[h + 2] == 0x11 && b[h + 3] == 0) one(b, h, by, iwo);
    }

private:
    struct Use
    {
        size_t at;
        int slot, component, number;
        bool height;
        uint32_t live;
    };

    static uint32_t get(const Bytes &b, size_t p) { return p + 4 <= b.size() ? uint32_t(b[p]) << 24 | uint32_t(b[p + 1]) << 16 | uint32_t(b[p + 2]) << 8 | b[p + 3] : 0; }
    static void put(Bytes &b, size_t p, uint32_t v)
    {
        for (int i = 0; i < 4; ++i) b[p + i] = uint8_t(v >> (24 - 8 * i));
    }

    // Every place where the program at `code` reads one of the numbers in registers first to first + rows - 1.
    static std::vector<Use> uses(const Bytes &b, size_t code, int first, int rows)
    {
        std::vector<Use> out;
        bool stop = false;
        for (int k = 0; k < 60 && !stop; ++k)
        {
            const uint32_t d0 = get(b, code + k * 12), d1 = get(b, code + k * 12 + 4), d2 = get(b, code + k * 12 + 8);
            const uint32_t flow[2][2] = {{d0, d1 & 0xFFFF}, {d1 >> 16 | (d2 & 0xFFFF) << 16, d2 >> 16}};
            for (const auto &f : flow)
            {
                const uint32_t op = f[1] >> 12;
                stop |= op == 2 || op == 4 || op == 6 || op == 14;
                if (!((op >= 1 && op <= 6) || op == 13 || op == 14)) continue;
                for (uint32_t i = 0; i < (f[0] >> 12 & 7); ++i)
                {
                    if (f[0] >> 16 >> (2 * i) & 1) continue; // reads a texture
                    const size_t at = code + ((f[0] & 0xFFF) + i) * 12;
                    instruction(b, at, first, rows, out);
                }
            }
        }
        return out;
    }

    static void instruction(const Bytes &b, size_t at, int first, int rows, std::vector<Use> &out)
    {
        const uint32_t x = get(b, at), y = get(b, at + 4), z = get(b, at + 8);
        const uint32_t op = z >> 24 & 31, mask = x >> 16 & 15, scalar = x >> 26, scalar_mask = x >> 20 & 15;
        const int sources = op >= 8 && op <= 10 || op == 19 ? 1 : op >= 11 && op <= 14 || op == 17 ? 3 : 2;
        uint32_t live = mask;
        if (mask && (op == 15 || op == 18 || op == 19)) live = 15;
        if (mask && op == 16) live = 7;
        for (int s = 0; s < sources; ++s)
        {
            const int reg = z >> (16 - 8 * s) & 255, swizzle = y >> (16 - 8 * s) & 255;
            if (z >> (31 - s) & 1 || reg < first || reg >= first + rows) continue;
            // As a height: the second value of a sum, or what a product is added to.
            const bool height = op == 0 && s == 1 || op == 11 && s == 2;
            uint32_t read = live;
            if (op == 17 && s < 2) read = 3; // a sum of two products reads two of each
            for (int c = 0; c < 4; ++c)
                if (read >> c & 1) out.push_back({at, s, c, (reg - first) * 4 + ((swizzle >> (2 * c)) + c & 3), height, live});
        }
        const bool with_number = scalar >= 42 && scalar <= 47; // these always take one from the table
        if (scalar == 50 || (!scalar_mask && !(scalar >= 27 && scalar <= 41) && !with_number)) return;
        const int reg = z & 255, swizzle = y & 255, n = (reg - first) * 4;
        if (reg < first || reg >= first + rows || (!with_number && z >> 29 & 1)) return;
        out.push_back({at, 2, 3, n + ((swizzle >> 6) + 3 & 3), with_number && scalar >= 44, 0});
        if (!with_number) out.push_back({at, 2, 0, n + (swizzle & 3), false, 0});
    }

    void one(Bytes &b, size_t h, float by, bool iwo)
    {
        const uint32_t head = get(b, h + 4), body = get(b, h + 8), table = get(b, h + 20), program = get(b, h + 24);
        if (head > 0x4000 || body > 0x20000 || h + head + body > b.size() || !table || table + 32 > head || !program || program + 4 > head) return;
        const uint32_t entry = get(b, h + table + 20), from = get(b, h + table + 24);
        if (!entry) return;
        const int first = int(entry >> 16) - 256, rows = int(entry & 0xFFFF) / 4;
        const size_t numbers = h + head + from, code = h + head + get(b, h + program);
        if (first < 0 || rows <= 0 || numbers + rows * 16 > b.size()) return;
        const auto value = [&](int i) { return std::bit_cast<float>(get(b, numbers + i * 4)); };
        const auto is = [&](int i, float v) { return std::abs(value(i) - v) < 1e-3f; };
        const auto has = [&](float v) { for (int i = 0; i < rows * 4; ++i) if (is(i, v)) return true; return false; };
        std::vector<float> heights;
        const auto together = [&](std::initializer_list<float> l) { for (float v : l) if (!has(v)) return; heights.insert(heights.end(), l); };
        if (iwo) together({-5, -6}), together({-1.2f, -3.3f}), together({4.6f}), together({-4.6f});
        else together({-171}), together({-155}), together({-173.5f}), together({-171.5f}), together({163}), together({-163});
        if (heights.empty()) return;
        std::vector<Use> all = uses(b, code, first, rows);
        std::vector<char> read(rows * 4), other(rows * 4);
        for (const Use &u : all) read[u.number] = 1, other[u.number] |= !u.height;
        const auto lifted = [&](float v) { return v < 0 ? v - by : v + by; };
        // Iwo Jima's -1 is a height only beside the -6; elsewhere the same number is a plain -1.
        if (iwo && has(-5) && has(-6))
        {
            for (const Use &u : all)
            {
                if (!u.live || !u.height || !is(u.number, -6)) continue;
                std::array<int, 4> of{-1, -1, -1, -1};
                bool ours = true, one_ = false;
                for (const Use &v : all)
                    if (v.at == u.at && v.slot == u.slot && v.live) of[v.component] = v.number, ours &= is(v.number, -1) || is(v.number, -5) || is(v.number, -6), one_ |= is(v.number, -1);
                if (!ours || !one_) continue;
                const int shift = 16 - 8 * u.slot, row = u.number / 4;
                uint32_t swizzle = get(b, u.at + 4) >> shift & 255;
                // A place nobody reads in the same row, else a row that nobody reads.
                int place = -1, empty = -1;
                for (int c = 0; c < 4; ++c) if (!read[row * 4 + c]) place = row * 4 + c;
                for (int r = 0; r < rows; ++r) if (!read[r * 4] && !read[r * 4 + 1] && !read[r * 4 + 2] && !read[r * 4 + 3]) empty = r;
                const auto point = [&](int c, int to) { swizzle = swizzle & ~(3u << (2 * c)) | uint32_t((to - c) & 3) << (2 * c); };
                if (place >= 0)
                {
                    put(b, numbers + place * 4, std::bit_cast<uint32_t>(lifted(-1))), read[place] = 1, ++places;
                    for (int c = 0; c < 4; ++c) if (of[c] >= 0 && is(of[c], -1)) point(c, place & 3);
                }
                else if (empty >= 0)
                {
                    const float v[3] = {-1, -5, -6};
                    for (int i = 0; i < 3; ++i) put(b, numbers + (empty * 4 + i) * 4, std::bit_cast<uint32_t>(lifted(v[i]))), read[empty * 4 + i] = 1;
                    for (int c = 0; c < 4; ++c)
                        if (of[c] >= 0) point(c, is(of[c], -1) ? 0 : is(of[c], -5) ? 1 : 2);
                    const uint32_t z = get(b, u.at + 8);
                    put(b, u.at + 8, z & ~(255u << shift) | uint32_t(first + empty) << shift), ++places;
                }
                else
                {
                    // No room: the sea floor begins at the beach instead of 4 m below it. Only the look under water differs.
                    for (int c = 0; c < 4; ++c)
                        if (of[c] >= 0 && is(of[c], -1))
                            for (int k = 0; k < 4; ++k) if (of[k] >= 0 && is(of[k], -5)) point(c, of[k] & 3);
                    ++borrowed;
                }
                const uint32_t y = get(b, u.at + 4);
                put(b, u.at + 4, y & ~(255u << shift) | swizzle << shift);
                break; // one such sum in a shader
            }
        }
        std::vector<char> done(rows * 4);
        for (const Use &u : all)
            for (const float v : heights)
            {
                if (done[u.number] || !is(u.number, v)) continue;
                done[u.number] = 1;
                if (other[u.number]) { ++unlike; continue; }
                put(b, numbers + u.number * 4, std::bit_cast<uint32_t>(lifted(v))), ++moved;
                break;
            }
    }
};

} // namespace bf::reborn::large

#if defined(BF_DEV_TOOLS)
#include "arran_land.h" // BF_DEV_LAND=arran: a developer's look at that land in the place of the Gilbert Islands (Layout::gilbert)
#endif
