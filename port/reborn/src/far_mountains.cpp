// The mountains of the Isle of Arran from afar.
//
// The game cuts the ground into squares, small ones near the eye and large ones far off, and draws each with 16 by 16 fields. The
// largest is 256 m wide, so its corners are 16 m apart, and with the game's own distance nothing smaller is left beyond 400 m. No hill
// of the game's islands is high enough for anybody to see it. On Arran the ridges stood on the sky as bare pyramids with straight edges.
//
// 0x82797968 says whether a square is cut into four: (walk, square, its box). +0 of a square is its size, 3 for 256 m. The box is its
// lowest and its highest corner, 16 bytes each. +4 of the walk is the view, which begins with the place of the eye. Here a square
// of 256 m is cut once more when it reaches up through more than a tenth of its distance, and 50 m at the least. Counted on the land
// of Arran: 15 to 40 squares more in a picture that has 60 to 85, which is 8,000 to 20,000 triangles. Flat land and the other maps stay.
//
// BF_FAR_MOUNTAINS=0 leaves the ground as the game cuts it, to compare. BF_FAR_MOUNTAINS=flip goes to and fro every ten seconds of
// the clock, to measure: two runs on a PC in use differ by more than this costs.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include <bf/reborn/arran.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

namespace bf1943
{
std::string LastLevelFolder();                 // level_variants.cpp: the level opened last
bool LevelStandsIn(const std::string &folder); // it could not be made, and what is loaded is another one
} // namespace bf1943

REX_EXTERN(__imp__sub_82797968); // (walk, square, box): 1 when the square is cut into four

namespace
{
bool on_arran()
{
    static const char way = [] {
        const char *value = std::getenv("BF_FAR_MOUNTAINS");
        return value ? *value : '1';
    }();
    if (way == '0' || (way == 'f' && std::time(nullptr) / 10 % 2 == 0))
        return false;
    const std::string folder = bf1943::LastLevelFolder();
    return bf::reborn::arran::is_folder(folder) && !bf1943::LevelStandsIn(folder);
}

constexpr uint8_t kLargest = 3;    // a square of 256 m
constexpr float kLeastHigh = 50.0f;
constexpr float kShare = 0.1f;     // of the distance
} // namespace

REX_HOOK_RAW(sub_82797968)
{
    const uint32_t walk = ctx.r3.u32, square = ctx.r4.u32, box = ctx.r5.u32;
    __imp__sub_82797968(ctx, base);
    if ((ctx.r3.u32 & 0xFF) != 0 || base[square] != kLargest)
        return;
    const auto word = [&](uint32_t at) {
        uint32_t bits;
        std::memcpy(&bits, base + at, 4);
        return __builtin_bswap32(bits);
    };
    const auto number = [&](uint32_t at) { return std::bit_cast<float>(word(at)); };
    const float high = number(box + 20) - number(box + 4);
    if (!(high > kLeastHigh))
        return;
    const uint32_t eye = word(walk + 4);
    float far = 0;
    for (uint32_t i = 0; i < 12; i += 4)
    {
        const float way = std::max({0.0f, number(box + i) - number(eye + i), number(eye + i) - number(box + 16 + i)});
        far += way * way;
    }
    if (high * high > kShare * kShare * far && on_arran())
        ctx.r3.u64 = 1;
}
