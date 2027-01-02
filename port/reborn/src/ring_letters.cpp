// The letters on the small map's ring, on the Isle of Arran.
//
// On every map of the game N on that ring is the way to larger z, while the deploy map has smaller z at its top: N points to
// what the deploy map shows as south. On the game's islands nobody can say which of the two is right. Arran is a real place:
// Goat Fell lies north of Brodick, and its deploy map shows it there. So on its three levels the ring is turned by half.
//
// 0x8245B848 lists what the interface shows of the map in each frame. With the small round map (1 at +1152) the ring comes
// last. Its picture turns with the player's look, by a matrix at +80 of its item: four rows of four numbers, and the last
// row is added. A half turn about the middle of the picture makes u to 1 - u and v to 1 - v. The item is changed after the
// game has listed it and before it is drawn. What the small map itself shows stays as it is.
//
// BF_RING_LETTERS=game leaves the ring as the game has it, to compare.
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include <bf/reborn/arran.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

namespace bf1943
{
std::string LastLevelFolder();                  // level_variants.cpp: the level opened last
bool LevelStandsIn(const std::string &folder);  // it could not be made, and what is loaded is another one
} // namespace bf1943

namespace bf::reborn
{
extern uint32_t ring_item; // interface_items.cpp: where the ring's item lies, 0 when there was none
}

REX_EXTERN(__imp__sub_8245B848); // (the map's part of the interface)

namespace
{
bool on_arran()
{
    static const bool games_own = [] {
        const char *value = std::getenv("BF_RING_LETTERS");
        return value && std::strcmp(value, "game") == 0;
    }();
    if (games_own)
        return false;
    const std::string folder = bf1943::LastLevelFolder();
    return bf::reborn::arran::is_folder(folder) && !bf1943::LevelStandsIn(folder);
}
} // namespace

REX_HOOK_RAW(sub_8245B848)
{
    bf::reborn::ring_item = 0;
    __imp__sub_8245B848(ctx, base);
    const uint32_t item = bf::reborn::ring_item;
    if (!item || !on_arran())
        return;
    const auto number = [&](uint32_t row, uint32_t column, float *put = nullptr) {
        uint32_t bits;
        uint8_t *at = base + item + 80 + row * 16 + column * 4;
        if (put)
        {
            bits = __builtin_bswap32(std::bit_cast<uint32_t>(*put));
            std::memcpy(at, &bits, 4);
            return *put;
        }
        std::memcpy(&bits, at, 4);
        return std::bit_cast<float>(__builtin_bswap32(bits));
    };
    // (Only a picture that is turned and not made larger or smaller is the ring.)
    if (std::fabs(std::hypot(number(0, 0), number(0, 1)) - 1.0f) > 0.01f)
        return;
    for (uint32_t row = 0; row < 4; ++row)
        for (uint32_t column = 0; column < 2; ++column)
        {
            float turned = (row == 3 ? 1.0f : 0.0f) - number(row, column);
            number(row, column, &turned);
        }
}
