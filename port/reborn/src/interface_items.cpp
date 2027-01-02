// A new item for the interface's own drawings (0x826AA248): the map of the deploy screen, the minimap, the compass and a
// picture over them (0x8245B848), and the bars beside the map (0x8241C298).
//
// Each frame the game lists what the interface shows besides the Flash movie. An item starts as a copy of a sample that
// the game makes on its stack. The sample gets everything but its last two bytes:
//
// - +192: the least alpha that is drawn. Whoever makes an item sets it afterwards.
// - +193: the item does not fade with the interface (0x826A33D8 leaves out the interface's own colour then, the four
//   numbers at +0x41250 of the interface). Only the bars set it, the maps, the compass and the picture never do.
//
// So what stands at that place of the stack decides whether the maps fade. In Reborn 0.4.8.14 that is 0: the byte belongs
// to a register that an earlier function saved there, and Reborn's functions begin with registers of their own that are
// 0. Our build left such saves out for a while, and older values stayed there. The map stood at full strength from its
// first picture on, over the black screen, while everything else came up in 2 s (25 Dec 2026, docs/r2d/play.md, "The map
// that did not fade"). The saves are back since then, so this is a second safety.
//
// Here both bytes are 0 in a new item. BF_INTERFACE_ITEMS=game leaves them as the game does, to compare.
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

namespace bf::reborn
{
uint32_t ring_item = 0; // where the item of the small map's ring lies, for ring_letters.cpp
}

REX_EXTERN(__imp__sub_826AA248); // (list, kind): the game's, gives the item back

REX_HOOK_RAW(sub_826AA248)
{
    static const bool games_own = [] {
        const char *value = std::getenv("BF_INTERFACE_ITEMS");
        return value && std::strcmp(value, "game") == 0;
    }();
    const bool ring = uint32_t(ctx.lr) == 0x8245C438; // the last that 0x8245B848 makes
    __imp__sub_826AA248(ctx, base);
    if (ring)
        bf::reborn::ring_item = ctx.r3.u32;
    if (!games_own)
        std::memset(base + ctx.r3.u32 + 192, 0, 2);
}
