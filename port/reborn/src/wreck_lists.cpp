// A wreck that gets its time to live late: the server moves it to the list where it will look for it.
//
// WHY
//
// The server keeps two lists of the loose things in a match (bottles, drums, the wrecks of vehicles) to tell each player
// which of them they see: one of those with a time to live and one of those without. A thing's place in its list is a
// number that the thing holds, and which list it is in is never written down: the server works it out from the time to live
// whenever it needs it. The wreck of a vehicle has none in its data and gets one when the vehicle is gone. When it was
// listed before that, it lies in the one list and is looked for in the other from then on. The end of its time takes away
// what lies at that number there, or writes beside an empty list, and the server stops. (29 December 2026: a bomber that
// went down in the sea of Large Conquest, twice in seven flights. The game's own fault, not the map's.)
//
// HERE
//
// sub_823204C0 (r3: the thing, f1: the seconds) gives it the time, at +260. The thing's part for the lists begins at +164, and
// its number is at +16 of that, -1 while it is in none. sub_823359F0 puts a part in (r3: who keeps the lists, r4: the part)
// and sub_82322660 takes it out. A thing without a time to live, which its data has at +152, is taken out before it gets one
// and put in again after.
#include <mutex>
#include <unordered_map>

#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_823204C0);
REX_EXTERN(__imp__sub_823359F0);
REX_EXTERN(__imp__sub_82322660);

namespace
{

std::mutex guard;
std::unordered_map<u32, u32> keepers; // a part, and who has it in their lists

u32 word(u8 *base, u32 at) { return __builtin_bswap32(*reinterpret_cast<const u32 *>(bf::runtime::guest_pointer(base, at))); }

} // namespace

REX_HOOK_RAW(sub_823359F0)
{
    {
        std::lock_guard lock(guard);
        keepers[ctx.r4.u32] = ctx.r3.u32;
    }
    __imp__sub_823359F0(ctx, base);
}

REX_HOOK_RAW(sub_82322660)
{
    {
        std::lock_guard lock(guard);
        keepers.erase(ctx.r4.u32);
    }
    __imp__sub_82322660(ctx, base);
}

REX_HOOK_RAW(sub_823204C0)
{
    const u32 thing = ctx.r3.u32, part = thing + 164, data = word(base, thing + 20);
    u32 keeper = 0;
    // a zero of either sign has no bits but the sign's
    if (ctx.f1.f64 != 0 && (word(base, thing + 260) << 1) == 0 && data && (word(base, data + 152) << 1) == 0 && word(base, part + 16) != ~0u)
    {
        std::lock_guard lock(guard);
        if (const auto it = keepers.find(part); it != keepers.end()) keeper = it->second;
    }
    if (!keeper)
    {
        __imp__sub_823204C0(ctx, base);
        return;
    }
    PPCContext out = ctx;
    out.r3.u64 = keeper, out.r4.u64 = part;
    sub_82322660(out, base);
    __imp__sub_823204C0(ctx, base);
    PPCContext in = ctx;
    in.r3.u64 = keeper, in.r4.u64 = part;
    sub_823359F0(in, base);
    static std::once_flag said;
    std::call_once(said, [&] { REXLOG_INFO("BF wrecks: one got its time to live ({:.0f} s) after it was listed, and is in the right list now", ctx.f1.f64); });
}
