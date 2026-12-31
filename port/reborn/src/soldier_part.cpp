// The part of a soldier that the interface asks for a number in every frame (0x821EE238), when that part is gone.
//
// THE FAULT
//
// A soldier carries two of these parts, at +552 and +556 of it, and a bit says which one counts. The function takes that
// one and calls the sixth of its functions, without a look whether there is one. Between the end of a round and the next
// level the game takes soldiers apart, and the player's own can still be found while the part is already 0. The call then
// goes to address 0, and the program ends.
//
// Seen once: 28 Dec 2026, a playtester on an online server with the fifteenth test build, two seconds after the end of
// the first round on Wake Island, as the scoreboard came up. "Call to invalid or unregistered function at guest address
// 0x00000000 (caller's return address 0x82415E2C)": the interface's update (0x824707B8) asks by way of 0x82415DD8.
//
// HERE
//
// Without the part the answer is 0. That is what 0x82415DD8 itself says when the player has no soldier, so each of its
// three callers knows it. BF_SOLDIER_PART=game leaves the game's own way, to compare. In a build for tests
// BF_DEV_SOLDIER_PART=gone says at every call that there is none.
#include <atomic>
#include <cstdlib>
#include <cstring>

#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_821EE238); // (the soldier's place +288): the number of the part that counts

namespace
{

constexpr i32 kWhich = -16, kFirst = 264, kSecond = 268; // from the address that the function is given

bool is(const char *name, const char *word)
{
    const char *const value = std::getenv(name);
    return value && std::strcmp(value, word) == 0;
}

} // namespace

REX_HOOK_RAW(sub_821EE238)
{
    static const bool games_own = is("BF_SOLDIER_PART", "game");
#ifdef BF_DEV_TOOLS
    static const bool always_gone = is("BF_DEV_SOLDIER_PART", "gone");
#else
    constexpr bool always_gone = false;
#endif
    if (!games_own)
    {
        const u32 soldier = ctx.r3.u32;
        const bool first = (*bf::runtime::guest_pointer(base, soldier + kWhich) & 0x80) != 0;
        u32 part; // only whether it is 0 counts, so the order of its bytes does not
        std::memcpy(&part, bf::runtime::guest_pointer(base, soldier + (first ? kFirst : kSecond)), sizeof(part));
        if (part == 0 || always_gone)
        {
            static std::atomic<u32> times{0};
            if (const u32 n = ++times; n == 1 || n == 100 || n == 10000)
                REXLOG_WARN("BF soldier: the part that the interface asks for is gone (the {}): 0 given, {} times so far",
                        first ? "first" : "second", n);
            ctx.r3.u64 = 0;
            return;
        }
    }
    __imp__sub_821EE238(ctx, base);
}
