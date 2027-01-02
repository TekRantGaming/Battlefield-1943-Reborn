// The M-COM Stations in the game (bf/reborn/rush_station.h, docs/r2d/rush.md): their states on the server, the ground under
// them, and the lamp for a player who comes while one is armed.
//
// THE STATES
//
// The crate is a prop of the level with one part that the game calls destructible, and so are its glasses, the charge and the
// wreck. A part has a health, and at certain healths another state begins: with another mesh or none, another collision, other
// effects, and an explosion if the state has one. The game sends the state to every player. The server's half of this deals each
// part a hit that takes it to the state that the rules want, through the function that every hit goes through, and then gives it
// the full health of that state. The healths are so large that no other hit changes them at all (rush_station.h).
//
// THE SANDBAGS
//
// The plans set walls of sandbags round most stations. The game counts whatever stands between a blast and a thing as its cover,
// and by that it was chance which of them fell. So those beside a station get a hit of their own in the tick of its blast.
//
// THE GROUND
//
// Every hole in the ground is made by one function of the server, for itself and for all players. The one of a crate's own
// blast is made as wide and as deep as the wreck can stand in. Any other one ends before a crate or a wreck, so neither ever
// hangs in the air, not even after an air raid. Where the game wants none after our blast, on hard ground, we make it.
//
// THE LAMP
//
// A player's game that gets an object with its state starts no effect of that state: what happened before is not to happen
// again. The lamp of an armed station is such an effect, and it burns on, so for that one state it is started.
//
// THE PLANTS
//
// A player's game sows its grass and ferns cell by cell, each kind by a map of how thick it grows there, which the card draws from
// the ground's own maps. Round a station it is trampled down, before its face most of all: so nothing hides its letters, and nothing
// grows through the wreck. No grass grows in the houses that the mode sets down either. The job that sows gets a copy of that map
// with a clearing in it.
//
// THE OBJECTS
//
// A part, on the server and in a player's game: +20 its data, +44 the parts of its object, +48 which of them it is (one byte),
// +72 its state (one byte). On the server: +92 the healths of its states, +100 its health. In a player's game: +100 a byte, its
// highest bit says that the state came with the object. The data: +156 how many states there are, +160 where, each with its
// health at +28. The parts of an object: +14 how many (one byte), and for part i of n a matrix at 80 n + 64 i + 80 that says how
// it stands in the level, its place at +48 there (the game's own 0x822A9AB8).
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

#include <bf/reborn/game/large_places.h>
#include <bf/reborn/kernel.h>
#include <bf/reborn/log.h>
#include <bf/reborn/rush.h>
#include <bf/reborn/rush_station.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_822EC7F0); // (part): one begins on the server, once for each as a level is made
REX_EXTERN(__imp__sub_821E1190); // (part, state): one goes to another state in a player's game
REX_EXTERN(__imp__sub_8234DAC0); // (terrain, place, how wide, how deep): a hole in the ground
REX_EXTERN(__imp__sub_8279D098); // (field, cell, kind, bounds, part, channel, seed, .., maps, ..): sows one kind of plant in one cell
REX_EXTERN(sub_822EB198);        // (part, hit, giver): a hit on a part
REX_EXTERN(sub_821C6328);        // (text, letters): a text of the game is made
REX_EXTERN(sub_82388918);        // (giver, player, ...): who gives a hit
REX_EXTERN(sub_822E4978);        // (giver): and its end

namespace bf::reborn::rush::station
{
namespace
{

constexpr u32 kDeath = 0x82010E48; // "Death", what the game writes into a giver that is no weapon

bool guest(u32 address) { return address >= 0x10000 && address < 0xF0000000; }

u32 word(u8 *base, u32 address)
{
    u32 value;
    std::memcpy(&value, bf::runtime::guest_pointer(base, address), 4);
    return __builtin_bswap32(value);
}

float number(u8 *base, u32 address) { return std::bit_cast<float>(word(base, address)); }

void put(u8 *base, u32 address, double value)
{
    const u32 bits = __builtin_bswap32(std::bit_cast<u32>(static_cast<float>(value)));
    std::memcpy(bf::runtime::guest_pointer(base, address), &bits, 4);
}

u32 octet(u8 *base, u32 address) { return *bf::runtime::guest_pointer(base, address); }

int state_of(u8 *base, u32 part) { return static_cast<i8>(octet(base, part + 72)); }

// Where a part's states are, and how many. 0: none that can be read.
u32 states_of(u8 *base, u32 part, u32 &many)
{
    const u32 data = guest(part) ? word(base, part + 20) : 0;
    many = guest(data) ? word(base, data + 156) : 0;
    const u32 states = many ? word(base, data + 160) : 0;
    return guest(states) ? states : 0;
}

// A station's part is known by the healths of its states: no object of the game has such numbers. -1: not one of ours.
int object_of(u8 *base, u32 part)
{
    u32 many = 0;
    const u32 states = states_of(base, part, many);
    for (int object = 0; states && many == kStates && object < kObjects; ++object)
    {
        bool is = true;
        for (int i = 0; is && i < kStates; ++i)
        {
            const u32 state = word(base, states + 4 * u32(i));
            is = guest(state) && number(base, state + 28) == float(health(object, i));
        }
        if (is)
            return object;
    }
    return -1;
}

// A wall of sandbags is known by the name of its shape, that of its last state.
bool sandbags(u8 *base, u32 part)
{
    constexpr std::string_view kName = "BarrierSandbag";
    u32 many = 0;
    const u32 states = states_of(base, part, many), state = states && many < 8 ? word(base, states + 4 * (many - 1)) : 0;
    const u32 name = guest(state) ? word(base, state + 12) : 0;
    return guest(name) && std::memcmp(bf::runtime::guest_pointer(base, name), kName.data(), kName.size()) == 0;
}

struct Part
{
    u32 part = 0;
    int base = 0, k = 0;
    int object = 0;      // kObjects: sandbags beside it
    bool failed = false; // it did not change, and that was said
};

std::mutex g_mutex;        // guards the next one: a level may be made on another thread than the server's
std::vector<Part> g_made;  // the level's parts of ours and its sandbags, until the next tick of a round
std::vector<Part> g_parts; // the server's thread's alone, like all that follows: those of the stations
std::vector<Part> g_bags;
int g_missing = 0;         // ticks of this level's round without all of them
u32 g_terrain = 0;         // the level's ground, once the game has made a hole in it
struct Blast               // of a station just now, one for each letter: the next hole at its place is its own
{
    float x = 0, y = 0, z = 0;
    std::chrono::steady_clock::time_point at; // zero: none, or it has its hole
} g_blast[2];

// How a part stands in the level: the address of a matrix, its place in the last row. 0: not to be read.
u32 matrix_of(u8 *base, u32 part)
{
    const u32 parts = word(base, part + 44);
    return guest(parts) ? parts + 80 * octet(base, parts + 14) + 64 * octet(base, part + 48) + 80 : 0;
}

// The places of the parts, once they stand: whose is which. Some of a level's objects are made when its round already runs.
void find(u8 *base, const Plan &plan)
{
    std::vector<Part> made;
    {
        const std::lock_guard lock(g_mutex);
        made.swap(g_made);
    }
    const size_t all = plan.bases.size() * 2 * kObjects;
    bool any = false;
    for (Part part : made)
    {
        const u32 matrix = matrix_of(base, part.part);
        if (!matrix)
            continue;
        const float x = number(base, matrix + 48), z = number(base, matrix + 56);
        const bool bag = part.object == kObjects;
        bool known = bag;
        for (size_t b = 0; b < plan.bases.size(); ++b)
            for (size_t k = 0; k < 2; ++k)
                if (const Spot &spot = plan.bases[b].station[k]; std::hypot(spot.x - x, spot.z - z) < (bag ? kBagsFall : 1))
                {
                    std::vector<Part> &to = bag ? g_bags : g_parts;
                    std::erase_if(to, [&](const Part &had) { return bag ? had.part == part.part : had.base == int(b) && had.k == int(k) && had.object == part.object; });
                    part.base = int(b), part.k = int(k), known = true;
                    to.push_back(part);
                }
        any |= !bag;
        if (!known)
            REXLOG_ERROR("BF rush: a station stands at {:.1f} {:.1f}, where the plan has none", x, z);
    }
    if (any && g_parts.size() == all)
        REXLOG_INFO("BF rush: all {} stations of the level are found, and {} walls of sandbags beside them", all / kObjects, g_bags.size());
    if (g_parts.size() != all && ++g_missing == 50)
        REXLOG_ERROR("BF rush: {} of the {} parts of the level's stations are found, the others will not change when they are armed", g_parts.size(), all);
}

// A hit of so much harm on the part. By `player`, or by nobody.
void hit(PPCContext &ctx, u8 *base, u32 part, double harm, const Station &station, u32 player)
{
    // On the game's own stack, as its callers have it: what a call may use of our frame, the hit, its giver, and a text for it.
    constexpr u32 kFrame = 0x180, kHit = 0x60, kGiver = 0xE0, kText = 0x120;
    PPCContext frame = ctx;
    frame.r1.u64 = (ctx.r1.u32 - kFrame) & ~u32{15};
    const u32 at = frame.r1.u32;
    std::memset(bf::runtime::guest_pointer(base, at), 0, kText + 0x20);
    put(base, at + kHit, station.at[0]), put(base, at + kHit + 4, station.at[1] + 0.5), put(base, at + kHit + 8, station.at[2]);
    put(base, at + kHit + 12, 1), put(base, at + kHit + 20, -1); // from above
    put(base, at + kHit + 56, harm);
    *bf::runtime::guest_pointer(base, at + kHit + 73) = 1;

    PPCContext call = frame;
    call.r3.u64 = at + kText, call.r4.u64 = kDeath;
    sub_821C6328(call, base);
    call = frame;
    call.r3.u64 = at + kGiver, call.r4.u64 = player, call.r5.u64 = 0, call.r6.u64 = 0, call.r7.u64 = 0;
    call.r8.u64 = 0xFFFFFFFF, call.r9.u64 = at + kText, call.r10.u64 = 0;
    sub_82388918(call, base); // it takes the text away
    call = frame;
    call.r3.u64 = part, call.r4.u64 = at + kHit, call.r5.u64 = at + kGiver;
    sub_822EB198(call, base);
    call = frame;
    call.r3.u64 = at + kGiver;
    sub_822E4978(call, base);
}

#if defined(BF_DEV_TOOLS)
// BF_DEV_STATION (tests), a digit for A and one for B: each such station is armed (1) or gone (0) from the round's first tick on,
// whatever the rules say. So every player gets that state with the level, as somebody who comes late does. -1: not asked for.
int forced(int k)
{
    static const char *const text = std::getenv("BF_DEV_STATION");
    return text && int(std::strlen(text)) > k && text[k] >= '0' && text[k] <= '2' ? text[k] - '0' : -1;
}

// BF_DEV_STATION_HIT (tests): so much harm goes to every station of the level fifty times in each tick, as if a crowd of tanks
// pushed against it. No state may change by that, and the log says how it went.
void press(PPCContext &ctx, u8 *base, const Round &round)
{
    static const char *const text = std::getenv("BF_DEV_STATION_HIT");
    if (!text || !*text)
        return;
    static long hits = 0, changed = 0;
    for (const Part &part : g_parts)
    {
        if (size_t(part.base) >= round.bases.size())
            continue;
        const int is = state_of(base, part.part);
        const float had = number(base, part.part + 100);
        for (int i = 0; i < 50; ++i)
            hit(ctx, base, part.part, std::atof(text), round.bases[size_t(part.base)][size_t(part.k)], 0);
        hits += 50, changed += is != state_of(base, part.part) || had != number(base, part.part + 100);
    }
    if (static int ticks = 0; ++ticks % 100 == 0)
        REXLOG_INFO("BF rush: {} hits of {} on the stations, {} of them changed", hits, text, changed);
}
#endif

// A hole at a place, as wide and as deep as it may be there. False: none at all.
bool hole(const Plan &plan, double x, double z, double &wide, double &deep)
{
    for (Blast &blast : g_blast)
        if (std::chrono::steady_clock::now() - blast.at < std::chrono::seconds(2) && std::hypot(blast.x - x, blast.z - z) < 1.5)
        {
            blast = {};
            wide = kCraterWide, deep = kCraterDeep;
            return true;
        }
    // The crate and the wreck reach 1.1 m from their middle at the most.
    double most = wide;
    for (const Base &b : plan.bases)
        for (const Spot &spot : b.station)
            if (const double far = std::hypot(spot.x - x, spot.z - z); far < wide / 2 + 1.1)
                most = std::min(most, 2 * (far - 1.2));
    if (most >= wide)
        return true;
    deep *= most / wide, wide = most;
    return wide >= 1;
}

// A blast of ours that has had no hole for half a second gets none from the game: its ground is too hard for one. So we make it.
void own_holes(PPCContext &ctx, u8 *base)
{
    for (Blast &blast : g_blast)
    {
        const auto age = std::chrono::steady_clock::now() - blast.at;
        if (blast.at == decltype(blast.at){} || age < std::chrono::milliseconds(500))
            continue;
        if (const u32 room = age < std::chrono::seconds(2) && g_terrain ? (ctx.r1.u32 - 0x100) & ~u32{15} : 0)
        {
            PPCContext call = ctx;
            call.r1.u64 = room, call.r3.u64 = g_terrain, call.r4.u64 = room + 0x60;
            put(base, room + 0x60, blast.x), put(base, room + 0x64, blast.y), put(base, room + 0x68, blast.z), put(base, room + 0x6C, 0);
            call.f1.f64 = float(kCraterWide), call.f2.f64 = float(kCraterDeep);
            __imp__sub_8234DAC0(call, base);
            REXLOG_INFO("BF rush: the game made no hole at {:.1f} {:.1f}, so it got ours", blast.x, blast.z);
        }
        blast = {};
    }
}

// The floor of a house that the mode set down, by the table of floors that the sea maps use too.
struct Indoors { double x, z, sine, cosine, half_x, half_z; };

// Those that reach into a piece of ground.
void indoors(const Plan &plan, double x0, double z0, double x1, double z1, std::vector<Indoors> &out)
{
    out.clear();
    for (const Base &b : plan.bases)
        for (const Put &q : b.puts)
        {
            if (q.at.x < x0 - 24 || q.at.x > x1 + 24 || q.at.z < z0 - 24 || q.at.z > z1 + 24)
                continue;
            const std::string_view kind = std::string_view(q.what).substr(q.what.rfind('/') + 1);
            for (const large::Floor &f : large::kFloors)
                if (kind == f.kind)
                {
                    const double h = q.at.heading * 3.14159265358979 / 180, s = std::sin(h), c = std::cos(h);
                    out.push_back({q.at.x + c * f.mid_x + s * f.mid_z, q.at.z - s * f.mid_x + c * f.mid_z, s, c, f.half_x, f.half_z});
                }
        }
}

// How much of the undergrowth is left at a place: none beside a station and 1.4 m before its face, all of it from a metre further on,
// and none in a house of ours.
double grows(const Plan &plan, const std::vector<Indoors> &houses, double x, double z)
{
    double least = 1;
    for (const Indoors &q : houses)
    {
        const double dx = x - q.x, dz = z - q.z, across = std::abs(dx * q.cosine - dz * q.sine), ahead = std::abs(dx * q.sine + dz * q.cosine);
        least = std::min(least, std::clamp((std::hypot(std::max(across - q.half_x, 0.0), std::max(ahead - q.half_z, 0.0)) - 0.35) / 0.5, 0.0, 1.0));
    }
    for (const Base &b : plan.bases)
        for (const Spot &spot : b.station)
        {
            const double dx = x - spot.x, dz = z - spot.z;
            if (std::abs(dx) > 4 || std::abs(dz) > 4)
                continue;
            const double h = spot.heading * 3.14159265358979 / 180, across = dx * std::cos(h) - dz * std::sin(h), ahead = dx * std::sin(h) + dz * std::cos(h);
            const double far = std::hypot(std::max(std::abs(across) - 1.1, 0.0), std::max({-0.6 - ahead, ahead - 1.7, 0.0}));
            least = std::min(least, std::clamp((far - 0.35) / 0.9, 0.0, 1.0));
        }
    return least;
}

// Where a point of a map lies in it, as the card keeps its pictures (4 bytes a point, in tiles of 32 x 32).
u32 tiled(u32 x, u32 y, u32 width)
{
    const u32 micro = (((y << 2) & 0x18) + (x & 7)) << 2, macro = (((width + 31) >> 5) * (y >> 5) + (x >> 5)) << 9;
    const u32 total = macro + (((micro & ~15u) + ((y << 3) & 8)) << 1) + ((y & 8) << 5) + (micro & 15);
    const u32 high = (((total & ~0x1FFu) + ((y << 4) & 0x100)) << 1) + (total & 0x1C0), bank = (((((y << 1) & ~15u) + x) << 3) & 0xC0);
    return ((high << 2) + bank + (total & 0x3F)) & ~3u;
}

// The maps for one kind of plant in one cell, with the clearings: the address of three words like those at `maps`, or 0 when neither
// a station nor a house of ours is near. Several of the game's threads sow side by side, each has a copy of its own.
u32 cleared(u8 *base, const Plan &plan, u32 field, u32 bounds, u32 channel, u32 maps)
{
    constexpr u32 kMost = 64, kHead = 64;
    const u32 size = word(base, field + 40), map = guest(maps) && channel < 12 ? word(base, maps + 4 * (channel >> 2)) : 0;
    const float x0 = number(base, bounds), z0 = number(base, bounds + 8), x1 = number(base, bounds + 16), z1 = number(base, bounds + 24);
    if (!guest(map) || size == 0 || size > kMost)
        return 0;
    const auto near = [&](const Spot &spot) { return spot.x > x0 - 3.5F && spot.x < x1 + 3.5F && spot.z > z0 - 3.5F && spot.z < z1 + 3.5F; };
    thread_local std::vector<Indoors> houses;
    indoors(plan, x0, z0, x1, z1, houses);
    if (houses.empty() && std::none_of(plan.bases.begin(), plan.bases.end(), [&](const Base &b) { return near(b.station[0]) || near(b.station[1]); }))
        return 0;
    thread_local u32 room = 0;
    if (!room && !(room = REX_KERNEL_MEMORY()->SystemHeapAlloc(kHead + 4 * kMost * kMost, 64)))
        return 0;
    std::memcpy(bf::runtime::guest_pointer(base, room), bf::runtime::guest_pointer(base, maps), 12);
    u8 *const copy = bf::runtime::guest_pointer(base, room + kHead);
    const u32 wide = (size + 31) & ~31u;
    std::memcpy(copy, bf::runtime::guest_pointer(base, map), 4 * wide * wide);
    const u32 there = __builtin_bswap32(room + kHead), lane = (channel & 3) < 3 ? (channel & 3) + 1 : 0;
    std::memcpy(bf::runtime::guest_pointer(base, room + 4 * (channel >> 2)), &there, 4);
    for (u32 row = 0; row < size; ++row)
        for (u32 column = 0; column < size; ++column)
            if (const double left = grows(plan, houses, x0 + (x1 - x0) * column / size, z0 + (z1 - z0) * row / size); left < 1)
            {
                u8 &thick = copy[tiled(column, row, size) + lane];
                thick = u8(thick * left);
            }
    return room;
}

// How each station that was seen armed or gone stands: the thread of the player's game alone.
std::vector<std::array<float, 16>> g_stands;

void note_stand(u8 *base, u32 part)
{
    const u32 matrix = matrix_of(base, part);
    std::array<float, 16> m;
    for (u32 i = 0; matrix && i < m.size(); ++i)
        m[i] = number(base, matrix + 4 * i);
    if (!matrix || !(std::abs(std::hypot(m[0], m[1], m[2]) - 1) < .01F) || !(std::abs(m[12]) + std::abs(m[14]) < 1e4F))
        return;
    m[3] = m[7] = m[11] = m[15] = 0;
    std::erase_if(g_stands, [&](const auto &had) { return std::hypot(had[12] - m[12], had[14] - m[14]) < 1; });
    g_stands.push_back(m);
}

} // namespace

bool stands(const Spot &at, std::array<float, 16> &out)
{
    for (const auto &m : g_stands)
        if (std::hypot(m[12] - at.x, m[14] - at.z) < 1)
        {
            out = m;
            return true;
        }
    return false;
}

void keep(PPCContext &ctx, u8 *base, const Plan &plan, const Round &round, const std::vector<Who> &players)
{
    find(base, plan);
    own_holes(ctx, base);
    for (Part &part : g_parts)
    {
        if (size_t(part.base) >= round.bases.size())
            continue;
        const Station &station = round.bases[size_t(part.base)][size_t(part.k)];
        const int is = state_of(base, part.part);
        int wanted = station.is == Is::kArmed ? kLit : station.is == Is::kBlown ? kGone : kWhole;
#if defined(BF_DEV_TOOLS)
        if (forced(part.k) >= 0)
            wanted = forced(part.k);
#endif
        if (wanted == kLit && is == kGone)
            wanted = kWhole; // a new round on the same level: one state after the other
        if (is != wanted)
        {
            // The blast is by who armed it. They may have left since then or changed sides, and the game may have given their object to
            // somebody else: then it is by the attacker who is nearest, else a defender who dies in it would have killed themselves.
            u32 player = 0;
            double nearest = 1e9;
            for (const Who &who : players)
            {
                if (wanted != kGone || who.team != round.attackers)
                    continue;
                const bool armer = who.id == station.armed_by && who.name == station.armed_name;
                const double far = armer ? -1 : std::hypot(who.at[0] - station.at[0], who.at[2] - station.at[2]) + (who.alive ? 0 : 1e5);
                if (far < nearest)
                    nearest = far, player = who.id;
            }
            if (part.object == kCrate && wanted == kGone)
            {
                const auto now = std::chrono::steady_clock::now();
                g_blast[part.k & 1] = {station.at[0], station.at[1], station.at[2], now};
                for (const Part &bag : g_bags)
                    if (bag.base == part.base && bag.k == part.k && state_of(base, bag.part) > 0)
                        hit(ctx, base, bag.part, kBagsHarm, station, player);
            }
            const double most = health(part.object, kWhole);
            hit(ctx, base, part.part, wanted == kGone ? 2 * most : wanted == kWhole ? -2 * most : number(base, part.part + 100) - health(part.object, kLit) / 2, station, player);
            if (state_of(base, part.part) != wanted && !std::exchange(part.failed, true))
                REXLOG_ERROR("BF rush: part {} of station {} of base {} does not change from state {} to {}", part.object, part.k ? "B" : "A", part.base + 1, is, wanted);
        }
        if (state_of(base, part.part) == wanted)
            put(base, part.part + 100, health(part.object, wanted));
    }
#if defined(BF_DEV_TOOLS)
    press(ctx, base, round);
#endif
}

void level_change()
{
    const std::lock_guard lock(g_mutex);
    g_made.clear(), g_parts.clear(), g_bags.clear(), g_missing = 0, g_terrain = 0, g_blast[0] = g_blast[1] = {};
}

} // namespace bf::reborn::rush::station

REX_HOOK_RAW(sub_822EC7F0)
{
    namespace station = bf::reborn::rush::station;
    const u32 part = ctx.r3.u32;
    __imp__sub_822EC7F0(ctx, base);
    const int object = station::object_of(base, part);
    if (object < 0 && !station::sandbags(base, part))
        return;
    const std::lock_guard lock(station::g_mutex);
    station::g_made.push_back({.part = part, .object = object < 0 ? int(station::kObjects) : object});
}

REX_HOOK_RAW(sub_821E1190)
{
    namespace station = bf::reborn::rush::station;
    if (const u32 part = ctx.r3.u32, state = ctx.r4.u32; state != station::kWhole && station::object_of(base, part) == station::kCrate)
    {
        station::note_stand(base, part);
        if (state == station::kLit)
            *bf::runtime::guest_pointer(base, part + 100) &= 0x7F;
    }
    __imp__sub_821E1190(ctx, base);
}

REX_HOOK_RAW(sub_8234DAC0)
{
    namespace station = bf::reborn::rush::station;
    if (const bf::reborn::rush::Plan *plan = bf::reborn::rush::now_played())
    {
        const u32 place = ctx.r4.u32;
        station::g_terrain = ctx.r3.u32;
        double wide = ctx.f1.f64, deep = ctx.f2.f64;
        const bool any = station::hole(*plan, station::number(base, place), station::number(base, place + 8), wide, deep);
#if defined(BF_DEV_TOOLS)
        if (!any || wide != ctx.f1.f64 || deep != ctx.f2.f64)
            REXLOG_INFO("BF rush: a hole at {:.1f} {:.1f}, {:.1f} m wide and {:.1f} m deep, made {:.1f} and {:.1f}", station::number(base, place),
                        station::number(base, place + 8), ctx.f1.f64, ctx.f2.f64, any ? wide : 0, any ? deep : 0);
#endif
        if (!any)
            return;
        ctx.f1.f64 = static_cast<float>(wide), ctx.f2.f64 = static_cast<float>(deep);
    }
    __imp__sub_8234DAC0(ctx, base);
}

REX_HOOK_RAW(sub_8279D098)
{
    namespace station = bf::reborn::rush::station;
    const bf::reborn::rush::Plan *const plan = bf::reborn::rush::now_played();
    const u32 maps = ctx.r1.u32 + 100, was = station::word(base, maps); // the eleventh argument, on the caller's stack
    const u32 room = plan ? station::cleared(base, *plan, ctx.r3.u32, ctx.r6.u32, ctx.r8.u32, was) : 0;
    const auto set = [&](u32 to) { to = __builtin_bswap32(to), std::memcpy(bf::runtime::guest_pointer(base, maps), &to, 4); };
    if (room)
        set(room);
    __imp__sub_8279D098(ctx, base);
    if (room)
        set(was);
}
