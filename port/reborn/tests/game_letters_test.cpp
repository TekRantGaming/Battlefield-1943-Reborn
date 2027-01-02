// The game's own coding of its texts (bf/reborn/game_letters.h), read back as the game reads it.
#include <bf/reborn/game_letters.h>

#include <cstdio>

namespace
{
int checks = 0, bad = 0;
void check(bool good, const char *what)
{
    ++checks;
    if (!good)
        ++bad, std::printf("FAILED: %s\n", what);
}
// As the game reads a text: a letter for each byte, or for a page and a byte (career_book.cpp's WordsFrom does the same).
std::u16string read(std::string_view coded, std::span<const uint16_t> letters)
{
    std::u16string out;
    for (size_t at = 0; at < coded.size(); ++at)
    {
        uint32_t c = uint8_t(coded[at]);
        const bool high = c >= 0x80;
        if (high)
            c = letters[c];
        if (high && c < 0x20 && at + 1 < coded.size())
            c = letters[c * 128 + (uint8_t(coded[++at]) & 127)];
        out += char16_t(c);
    }
    return out;
}
} // namespace

int main()
{
    // A table like the game's: single letters and pages in the first half, then the pages' letters.
    std::vector<uint16_t> letters(4 * 128, 0);
    letters[0x80] = 0x2122, letters[0x81] = 2, letters[0x90] = 0xC9, letters[0x91] = 3, letters[0xA0] = 0x3057, letters[0xFF] = 0xDC;
    letters[2 * 128] = 0x9577, letters[2 * 128 + 127] = 0x62BC, letters[3 * 128 + 5] = 0x89E3;
    const auto same = [&](const char *text, const char16_t *want, const char *what) {
        const std::string coded = bf::reborn::game_letters(text, letters);
        check(read(coded, letters) == want && coded.find('\0') == std::string::npos, what);
    };
    same("HOLD TO ARM", u"HOLD TO ARM", "plain English stays as it is");
    same("M-COM ARM\xC3\x89" "E +10", u"M-COM ARM\u00C9E +10", "a letter with an accent is one byte");
    same("\xC3\x9C", u"\u00DC", "the last place of the first half");
    same("\xE9\x95\xB7\xE6\x8A\xBC\xE3\x81\x97", u"\u9577\u62BC\u3057", "Japanese: two of a page, its first and its last place, one single");
    same("\xE8\xA7\xA3", u"\u89E3", "a second page");
    same("GESCH\xC3\x84RFT", u"GESCHARFT", "a letter that the table does not have becomes the plain one");
    same("A\xE9\xBE\x8D" "B", u"AB", "a sign that the table does not have is left out");
    check(bf::reborn::game_letters("\xC3\x89", std::span<const uint16_t>()) == "E", "no table at all");
    for (uint32_t letter = 0xC0; letter < 0x100; ++letter)
    {
        const char text[3] = {char(0xC0 | letter >> 6), char(0x80 | (letter & 63)), 0};
        const std::string coded = bf::reborn::game_letters(text, std::span<const uint16_t>());
        check(coded.size() == 1 && uint8_t(coded[0]) > 32 && uint8_t(coded[0]) < 127, "each letter of the west has a plain one");
    }
    std::printf("game letters: %d checks, %d failed\n", checks, bad);
    return bad != 0;
}
