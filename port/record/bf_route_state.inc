// Put at the end of the route build's copy of Reborn's bots.cpp by route.py, since the lists of players,
// vehicles and flags are private to that file. Task T-0011. It reads the game and changes nothing.
#include "bf_route_state.h"

REX_EXTERN(__imp__sub_822A7BB0); // an entity's transform, without the swap's switch

namespace {

uint32_t RouteBits(float value)
{
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    return bits;
}

// The 12 numbers of an entity's transform. The fourth of each row is padding of the vector.
void RouteTransform(PPCContext &outer, uint8_t *base, uint32_t entity, bf_route::Hash &hash)
{
    if (!entity || !Readable(entity, 64)) {
        hash.word(0);
        return;
    }
    PPCContext call = outer;
    call.r3.u64 = entity;
    __imp__sub_822A7BB0(call, base);
    const uint32_t m = call.r3.u32;
    if (!Readable(m, 64)) {
        hash.word(1);
        return;
    }
    hash.word(2);
    for (uint32_t row = 0; row < 4; ++row)
        for (uint32_t column = 0; column < 3; ++column)
            hash.word(Load32(base, m + 16 * row + 4 * column));
}

} // namespace

// False until the level's soldier spawn points are known: the route has not started then.
bool bf_route_game_state(PPCContext &ctx, uint8_t *base, bf_route::State &out)
{
    if (!g.level_seen)
        return false;
    const uint32_t manager = Manager(base);
    if (!manager)
        return false;

    for (uint32_t player : ListedPlayers(base, manager)) {
        if (!IsBot(player))
            ++out.humans;
        for (unsigned char c : PlayerName(base, player))
            out.players.word(c);
        out.players.word(Load32(base, player + 48));
        const uint32_t soldier = Load32(base, player + 288), controls = Load32(base, player + 312);
        out.players.word(controls == soldier);
        if (soldier)
            ++out.soldiers;
        RouteTransform(ctx, base, soldier, out.players);
        if (controls != soldier) {
            out.players.word(Load32(base, player + 292));
            RouteTransform(ctx, base, controls, out.players);
        }
    }

    for (const Bot &bot : g.bots) {
        ++out.bot_count;
        out.bots.word(bot.tick);
        for (float value : {bot.yaw, bot.pitch, bot.forward, bot.strafe, bot.want_yaw, bot.want_pitch})
            out.bots.word(RouteBits(value));
        out.bots.word(uint32_t(bot.goal));
        out.bots.word(uint32_t(bot.fire) | uint32_t(bot.ads) << 1 | uint32_t(bot.sprint) << 2);
    }

    uint64_t all = 0;
    for (uint32_t vehicle : g.vehicles) {
        bf_route::Hash one;
        RouteTransform(ctx, base, vehicle, one);
        all += one.value;
        ++out.vehicle_count;
    }
    out.vehicles.wide(all);
    out.vehicles.word(out.vehicle_count);

    for (const Flag &flag : g.flags) {
        ++out.flag_count;
        if (!flag.entity || !Readable(flag.entity, 0xA4)) {
            out.flags.word(0);
            continue;
        }
        for (uint32_t offset : {0x80u, 0x9Cu, 0xA0u})
            out.flags.word(Load32(base, flag.entity + offset));
        out.flags.word(Load32(base, flag.entity + 0x8C) - Load32(base, flag.entity + 0x88));
    }
    return true;
}
