// Large Conquest: when Iwo Jima's airfield belongs to a side from the start, one can deploy there. The game's own level leaves
// it to nobody. Our tests make levels in which a side has it, to try each side's bomber.
//
// The level says who owns a flag first, but that is not enough to deploy there. A server makes a flag that is raised on its
// pole with the flag at the foot: it counts as held only once somebody raised it. So the airfield's starts at the top, as
// after a capture. From there on it is a flag like all others, and Japan can take it.
//
// The server makes a flag in sub_823507D8 (ctf_places.cpp has the hook). In the data: the place's name at +284 and the first
// owner at +296. In the flag: how high it is at +160 and +164, 0 to 100, and whether it is held at +172.
#include <cstring>

#include <bf/reborn/held_flag.h>
#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>

namespace
{

constexpr char kAirfield[] = "Iwo Airfield"; // the name that only Large Conquest gives it

u32 word(u8 *base, u32 at)
{
    u32 v;
    std::memcpy(&v, bf::runtime::guest_pointer(base, at), 4);
    return __builtin_bswap32(v);
}

} // namespace

void bf::reborn::held_flag::made(u8 *base, u32 flag, u32 data)
{
    const u32 name = data ? word(base, data + 284) : 0;
    if (!name || !word(base, data + 296)) return;
    if (std::strncmp(reinterpret_cast<const char *>(bf::runtime::guest_pointer(base, name)), kAirfield, sizeof(kAirfield)) != 0) return;
    const u32 top = __builtin_bswap32(0x42C80000u); // 100
    std::memcpy(bf::runtime::guest_pointer(base, flag + 160), &top, 4);
    std::memcpy(bf::runtime::guest_pointer(base, flag + 164), &top, 4);
    *bf::runtime::guest_pointer(base, flag + 172) = 1;
    REXLOG_INFO("BF large: {} is held from the start", kAirfield);
}
