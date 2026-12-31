// A limit to how deep the menus' scripts may call one another.
//
// THE FAULT
//
// In the pause menu, up and down go to the next line, and if that one cannot be chosen the script calls itself for the one
// after it. While the menu is opening there are moments in which no line can be chosen. Then it calls itself without end,
// until the thread's 256 KB of stack are used up (after 413 calls) and the game ends. The consoles' game has the same fault.
//
// WHAT IS DONE HERE
//
// Flash itself stops scripts at 256 levels; the game's own player of Flash files does not. Here a function called at a
// level too deep is handled as the game handles a call of something that is no function: its arguments are taken away and
// its answer is "undefined". So every level above it comes back in its order, and the key press does nothing.
//
// The menus need few levels (the deepest seen is written to the log). 128 of them take about 80 KB of the stack.
#include <algorithm>
#include <cstdlib>

#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_82982348); // (player, object, function, number of arguments, ...): calls a script's function

namespace
{

// BF_SCRIPT_LEVELS=number: another limit, 0 for none.
int most_levels()
{
    static const int most = []
    {
        const char *text = std::getenv("BF_SCRIPT_LEVELS");
        return text ? std::clamp(std::atoi(text), 0, 100000) : 128;
    }();
    return most;
}

thread_local int t_level = 0, t_deepest = 16;

} // namespace

REX_HOOK_RAW(sub_82982348)
{
    const int most = most_levels();
    if (most && t_level >= most)
    {
        static int told = 0;
        if (told < 20)
        {
            ++told;
            REXLOG_WARN("BF menu script: {} levels of calls, the next one is not made", t_level);
        }
        ctx.r5.u64 = 0;
    }
    else if (t_level > t_deepest)
    {
        t_deepest = t_level;
        REXLOG_DEBUG("BF menu script: {} levels of calls, the most so far", t_level);
    }
    ++t_level;
    __imp__sub_82982348(ctx, base);
    --t_level;
}
