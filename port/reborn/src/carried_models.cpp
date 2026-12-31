// The rowing boat and the aircraft carrier of Large Conquest: models that a vehicle carries.
//
// WHY
//
// The game has both only as scenery. A vehicle draws its model in pieces, each with its own place, and theirs are made for
// one piece: the game stops when a vehicle is to draw one. The level's scenery is drawn all in one and cannot be moved. So
// these vehicles have a model of ten centimetres that the game made for its air raid, and the real one is a gas bottle that
// shows a boat (game/large_vehicles.h): bottles have a model of their own, which goes where they go.
//
// HERE
//
// Each frame, a model gets the place of its vehicle. They know each other by name: the vehicle "Objects/Vehicles/Large/X"
// carries a model "Objects/Vehicles/Large/X_Model", the one nearest to it that has no vehicle. When a vehicle goes, its
// model stays where it was until the next one of its kind takes it. Only what a player sees moves, not the server's bottle.
//
// A player's game makes a gas bottle in sub_82243130 and ends it in sub_82237CE8, a vehicle in sub_8221BBE8 and
// sub_8220DBC0 (each r3: the thing; the makers r5: its data, with the name's address at +12). A bottle's part with a place
// begins 16 bytes in, and sub_82224E58 is its own call to be put somewhere. sub_822A7BB0 answers a thing's place: four rows
// of four, right, up, forward and where.
//
// WHO SEES THEM
//
// A server tells each player of all vehicles, but of a bottle only while it is near them. It keeps a list of what has such a
// rule, and which: sub_82328158 (r3: who keeps it, r4: the thing) puts a vehicle in with the rule at +220 and a bottle,
// which goes by its part at +68, with the one at +224, both through sub_823AF338 (r4: the part, r5: the rule). The models
// here get the vehicles' rule. The server makes a bottle in sub_82323630 (r3: the thing, r5: its data).
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <bf/reborn/carried_models.h>
#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_82243130);
REX_EXTERN(__imp__sub_82237CE8);
REX_EXTERN(__imp__sub_8221BBE8);
REX_EXTERN(__imp__sub_8220DBC0);
REX_EXTERN(__imp__sub_82323630);
REX_EXTERN(__imp__sub_82328158);
REX_EXTERN(__imp__sub_823AF338);
REX_EXTERN(sub_82224E58);
REX_EXTERN(sub_822A7BB0);

namespace
{

constexpr char kOurs[] = "Objects/Vehicles/Large/", kModel[] = "_Model";

struct Thing
{
    u32 entity;
    std::string kind;
    u32 with = 0; // a vehicle's model, a model's vehicle
};
std::mutex guard;
std::vector<Thing> vehicles, models;
std::vector<u32> served; // the server's own bottles that are models
thread_local u32 part_of_model = 0, rule_of_vehicles = 0;

u32 word(u8 *base, u32 at)
{
    u32 v;
    std::memcpy(&v, bf::runtime::guest_pointer(base, at), 4);
    return __builtin_bswap32(v);
}

float number(u8 *base, u32 at)
{
    const u32 v = word(base, at);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

// What is behind "Objects/Vehicles/Large/" in the name of this data, or nothing.
std::string ours(u8 *base, u32 data)
{
    const u32 name = data ? word(base, data + 12) : 0;
    if (!name) return {};
    const char *text = reinterpret_cast<const char *>(bf::runtime::guest_pointer(base, name));
    if (std::strncmp(text, kOurs, sizeof(kOurs) - 1) != 0) return {};
    text += sizeof(kOurs) - 1;
    return std::string(text, strnlen(text, 40));
}

void add(std::vector<Thing> &to, u32 entity, std::string kind)
{
    std::lock_guard lock(guard);
    std::erase_if(to, [&](const Thing &t) { return t.entity == entity; });
    to.push_back({entity, std::move(kind)});
}

void gone(std::vector<Thing> &from, std::vector<Thing> &others, u32 entity)
{
    std::lock_guard lock(guard);
    if (std::erase_if(from, [&](const Thing &t) { return t.entity == entity; }) != 0)
        for (Thing &t : others)
            if (t.with == entity) t.with = 0;
}

// Its place, or 0 while it has none.
u32 place_of(PPCContext &ctx, u8 *base, u32 entity)
{
    if (!word(base, entity + 48)) return 0;
    PPCContext call = ctx;
    call.r3.u64 = entity;
    sub_822A7BB0(call, base);
    const u32 at = call.r3.u32;
    return at && std::isfinite(number(base, at + 48)) ? at : 0;
}

} // namespace

REX_HOOK_RAW(sub_82243130)
{
    const u32 entity = ctx.r3.u32;
    std::string kind = ours(base, ctx.r5.u32);
    __imp__sub_82243130(ctx, base);
    if (kind.ends_with(kModel)) add(models, entity + 16, kind.substr(0, kind.size() - (sizeof(kModel) - 1)));
}

REX_HOOK_RAW(sub_82237CE8)
{
    gone(models, vehicles, ctx.r3.u32 + 16);
    __imp__sub_82237CE8(ctx, base);
}

REX_HOOK_RAW(sub_8221BBE8)
{
    const u32 entity = ctx.r3.u32;
    std::string kind = ours(base, ctx.r5.u32);
    __imp__sub_8221BBE8(ctx, base);
    if (!kind.empty()) add(vehicles, entity, std::move(kind));
}

REX_HOOK_RAW(sub_8220DBC0)
{
    gone(vehicles, models, ctx.r3.u32);
    __imp__sub_8220DBC0(ctx, base);
}

REX_HOOK_RAW(sub_82323630)
{
    const u32 entity = ctx.r3.u32;
    const bool model = ours(base, ctx.r5.u32).ends_with(kModel);
    {
        std::lock_guard lock(guard);
        std::erase(served, entity); // an earlier one's place in memory
        if (model) served.push_back(entity);
    }
    __imp__sub_82323630(ctx, base);
}

REX_HOOK_RAW(sub_82328158)
{
    const u32 keeper = ctx.r3.u32, entity = ctx.r4.u32;
    {
        std::lock_guard lock(guard);
        if (std::find(served.begin(), served.end(), entity) != served.end()) part_of_model = entity + 68, rule_of_vehicles = word(base, keeper + 220);
    }
    __imp__sub_82328158(ctx, base);
    part_of_model = 0;
}

REX_HOOK_RAW(sub_823AF338)
{
    if (part_of_model && ctx.r4.u32 == part_of_model) ctx.r5.u64 = rule_of_vehicles;
    __imp__sub_823AF338(ctx, base);
}

namespace bf::reborn::carried_models
{

void update(PPCContext &ctx, u8 *base)
{
    struct Move
    {
        u32 model, place;
        bool turned;
    };
    std::vector<Move> moves;
    {
        std::lock_guard lock(guard);
        for (Thing &v : vehicles)
        {
            const u32 at = models.empty() ? 0 : place_of(ctx, base, v.entity);
            if (!at) continue;
            if (!v.with)
            {
                Thing *best = nullptr;
                float least = 0;
                for (Thing &m : models)
                {
                    const u32 its = m.with || m.kind != v.kind ? 0 : place_of(ctx, base, m.entity);
                    if (!its || (number(base, its + 48) == 0 && number(base, its + 56) == 0)) continue; // not put down yet
                    const float away = std::hypot(number(base, its + 48) - number(base, at + 48), number(base, its + 56) - number(base, at + 56));
                    if (!best || away < least) best = &m, least = away;
                }
                if (!best) continue;
                best->with = v.entity, v.with = best->entity;
                REXLOG_INFO("BF large: a {} at {:.1f} {:.1f} {:.1f} has its model, from {:.1f} m away", v.kind, number(base, at + 48), number(base, at + 52),
                        number(base, at + 56), least);
            }
            moves.push_back({v.with, at, v.kind == "Rowing_Boat"});
        }
    }
    for (const Move &m : moves)
    {
        PPCContext call = ctx;
        const u32 at = (ctx.r1.u32 - 512) & ~15u;
        std::memcpy(bf::runtime::guest_pointer(base, at), bf::runtime::guest_pointer(base, m.place), 64);
        if (m.turned)
        {   // the rowing boat's model lies along x: its x is the vehicle's forward, its z against the vehicle's right
            std::memcpy(bf::runtime::guest_pointer(base, at), bf::runtime::guest_pointer(base, m.place + 32), 16);
            for (u32 k = 0; k < 3; ++k)
            {
                const u32 v = __builtin_bswap32(word(base, m.place + k * 4) ^ 0x80000000u);
                std::memcpy(bf::runtime::guest_pointer(base, at + 32 + k * 4), &v, 4);
            }
        }
        call.r1.u64 = at - 256;
        call.r3.u64 = m.model;
        call.r4.u64 = at;
        sub_82224E58(call, base);
    }
}

} // namespace bf::reborn::carried_models
