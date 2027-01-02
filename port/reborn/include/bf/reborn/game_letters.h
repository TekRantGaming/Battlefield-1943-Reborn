// A text of ours in the game's own font. The game codes its texts by a table for each language: a byte from 0x80 up stands for the
// letter at that place of the table. Where the table has a number below 32 there, that is a page, and the next byte is one of its 128
// places. A text in UTF-8 comes out wrong: É is an empty box, and Japanese is nonsense. So it is coded the same way first.
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bf::reborn
{
// The number by which the game finds a text (sub_829B26B0): of its key's letters.
constexpr uint32_t text_number(std::string_view key)
{
    uint32_t number = 0xFFFFFFFF;
    for (const char c : key)
        number = number * 33 + uint8_t(c);
    return number;
}

// `letters` is the table of a language, `text` is UTF-8. A letter that the table does not have becomes the plain one below its accent,
// or is left out.
inline std::string game_letters(std::string_view text, std::span<const uint16_t> letters)
{
    static constexpr std::string_view kPlain = // of 0xC0 to 0xFF
        "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    std::string out;
    for (size_t at = 0; at < text.size();)
    {
        const auto first = uint8_t(text[at]);
        const size_t length = first < 0x80 ? 1 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
        uint32_t letter = length == 1 ? first : first & (0x7Fu >> length);
        for (size_t i = 1; i < length; ++i)
            letter = letter << 6 | (at + i < text.size() ? uint8_t(text[at + i]) & 0x3Fu : 0u);
        at += length;
        if (letter < 0x80)
        {
            out += char(letter);
            continue;
        }
        const auto place_of = [&](uint32_t what, size_t from, size_t to) {
            to = std::min(to, letters.size());
            while (from < to && letters[from] != what)
                ++from;
            return from < to ? from : size_t(0);
        };
        if (const size_t one = place_of(letter, 0x80, 0x100))
            out += char(one);
        else if (const size_t two = place_of(letter, 0x100, letters.size()))
        {
            if (const size_t page = place_of(uint32_t(two >> 7), 0x80, 0x100); page && two >> 7 < 32)
                out += char(page), out += char(0x80 | (two & 127));
        }
        else if (letter >= 0xC0 && letter < 0x100)
            out += kPlain[letter - 0xC0];
    }
    return out;
}

// The same with the table of the language that the game runs in: it lies in the game's memory, in the game's own byte order.
inline std::string game_letters(const uint8_t *base, std::string_view text)
{
    if (std::ranges::all_of(text, [](char c) { return uint8_t(c) < 0x80; }))
        return std::string(text);
    const auto half = [&](uint32_t a) { return uint16_t(base[a] << 8 | base[a + 1]); };
    const auto word = [&](uint32_t a) { return uint32_t(half(a)) << 16 | half(a + 2); };
    const uint32_t table = word(0x82D146F0); // how many letters, then the letters
    std::vector<uint16_t> letters;
    if (table >= 0x00100000 && table < 0xFFF00000 && !(table & 3))
        for (uint32_t i = 0, n = std::min(word(table), 4096u); i < n; ++i)
            letters.push_back(half(table + 4 + 2 * i));
    return game_letters(text, letters);
}
} // namespace bf::reborn
