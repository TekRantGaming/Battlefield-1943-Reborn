// Capture the Flag on a level whose own bases are aircraft carriers: the points and the vehicles of the table in ctf_places.h.
//
// The game makes a capture point from its data in the level (CapturePointEntityData, 0x140 bytes) and reads the team that
// holds it at the start, whether it can change hands and whether it is shown on the maps right there. So the table is
// written into that data just before the point is made: on the server (0x823507D8) and in each player's game (0x82240728,
// Reborn's ctf_world.cpp). A point hands its team to the soldiers' and vehicles' places in its list (0x8234CAA0), and a place
// without a team brings nothing: a closed point needs no more than to belong to nobody for good.
//
// Some vehicles are asked about on their own: those of a closed point that stay for a base (0x823409D8 gives a place its
// team, and the one that stands elsewhere is moved there with its place), and the planes
// and boats of a closed carrier, which belong to no team (0x82354858 picks what a place brings).
//
// The way back: --bf_ctf_places=false on the server; its players' games follow by what the host tells them.
#include "bf/reborn/ctf_places.h"

#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <string>

#include <bf/reborn/held_flag.h>
#include <bf/reborn/log.h>
#include <bf/reborn/rush.h>
#include <bf/runtime/context.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

namespace bf1943
{
std::string LastLevelFolder();                           // level_variants.cpp: the level opened last
std::string LevelFilesFolder(const std::string &folder); // the one that a variant of ours was made from
namespace ctf
{
bool WorldIsCtf();
bool PlacesOn();
bool ServerSide();
} // namespace ctf
} // namespace bf1943

REX_EXTERN(__imp__sub_8241DF90); // (HUD, marker, out): where a marker stands in the picture; false: it is not in it
REX_EXTERN(__imp__sub_823507D8); // (point, ?, data): the server's capture point is made
REX_EXTERN(__imp__sub_823409D8); // (vehicle's place, team): it belongs to that team now
REX_EXTERN(__imp__sub_82354858); // (vehicle's place): the vehicle that it brings for its team, or nothing

namespace bf::reborn::ctf_places
{
namespace
{

constexpr u32 kPointData = 0x8205CF60;     // CapturePointEntityData
constexpr u32 kServerVehicles = 0x82018898; // ServerVehicleSpawnEntity
constexpr u32 kPlace = 0x60, kPole = 0xC8, kName = 0x11C, kTeam = 0x128, kVisible = 0x12D, kOnMaps = 0x12E, kFromBelow = 0x131,
              kFixed = 0x135;

std::atomic<const Level *> g_made{nullptr};

bool address(u32 a)
{
    return a >= 0x00100000U && a < 0xFFF00000U && (a & 3) == 0;
}
u32 load(const u8 *base, u32 a)
{
    u32 value = 0;
    std::memcpy(&value, base + a, 4);
    return std::byteswap(value);
}
void store(u8 *base, u32 a, u32 value)
{
    value = std::byteswap(value);
    std::memcpy(base + a, &value, 4);
}
void store(u8 *base, u32 a, float value)
{
    store(base, a, std::bit_cast<u32>(value));
}

std::string name_of(const u8 *base, u32 data)
{
    std::string name;
    const u32 at = load(base, data + kName);
    if (at < 0x00100000U || at >= 0xFFF00000U)
        return name;
    for (u32 i = 0; i < 63 && base[at + i] >= 32 && base[at + i] < 127; ++i)
        name += static_cast<char>(base[at + i]);
    return name;
}

void place_of(const u8 *base, u32 data, float place[3])
{
    for (u32 i = 0; i < 3; ++i)
        place[i] = std::bit_cast<float>(load(base, data + kPlace + 4 * i));
}

// Where the closed carriers of a table are, as their points were made.
struct Empty
{
    std::atomic<float> x{0}, z{0}, radius{0};
};
Empty g_empty[4];

// Where the points that nobody can take are in a player's game: the game writes a name over each, with a crossed out flag.
struct Fixed
{
    std::atomic<Role> role{Role::kNone};
    std::atomic<float> x{0}, z{0};
};
Fixed g_fixed[8];

// The role of the point that a marker stands over, a few metres above it.
Role fixed_under(const u8 *base, u32 marker)
{
    if (g_made.load(std::memory_order_acquire) == nullptr || !address(marker))
        return Role::kNone;
    const float x = std::bit_cast<float>(load(base, marker + 0x40)), z = std::bit_cast<float>(load(base, marker + 0x48));
    for (const Fixed &point : g_fixed)
        if (const Role role = point.role.load(std::memory_order_acquire);
            role != Role::kNone && std::hypot(x - point.x.load(std::memory_order_relaxed), z - point.z.load(std::memory_order_relaxed)) < 1.0F)
            return role;
    return Role::kNone;
}

// Rush: the marks of its level are for the maps. In the world its stations have marks of their own (game/rush_ui.inc), and the
// places to start from have none.
bool of_rush(const u8 *base, u32 marker)
{
    return address(marker) && rush::on() &&
           rush::is_mark(std::bit_cast<float>(load(base, marker + 0x40)), std::bit_cast<float>(load(base, marker + 0x48)));
}

// The place's line of the table, and whether nothing may come there.
struct Found
{
    const Vehicle *vehicle = nullptr;
    bool empty = false;
};
Found find(const u8 *base, u32 entity)
{
    Found found;
    const Level *level = g_made.load(std::memory_order_acquire);
    if (level == nullptr || !address(entity) || load(base, entity) != kServerVehicles)
        return found;
    const u32 data = load(base, entity + 20);
    if (!address(data))
        return found;
    float place[3];
    place_of(base, data, place);
    found.vehicle = vehicle_at(level, place);
    for (const Empty &empty : g_empty)
    {
        const float radius = empty.radius.load(std::memory_order_relaxed);
        if (radius > 0 && std::hypot(place[0] - empty.x.load(std::memory_order_relaxed), place[2] - empty.z.load(std::memory_order_relaxed)) < radius)
            found.empty = true;
    }
    return found;
}

// The place itself goes elsewhere, not just the vehicle: the game takes a vehicle for left alone when it stands empty far from its
// place, and brings another after 55 s.
void move_place(u8 *base, u32 entity, const Vehicle &vehicle)
{
    u16 flags = 0;
    std::memcpy(&flags, base + entity + 46, 2);
    const u32 where = load(base, entity + 48);
    if ((std::byteswap(flags) & 0x100) != 0 || !address(where)) // (it hangs on something else: no place of this kind does)
        return;
    if (std::bit_cast<float>(load(base, where + 48)) == vehicle.to[0] && std::bit_cast<float>(load(base, where + 56)) == vehicle.to[2])
        return;
    // Its rows: right, up, forward and where it is.
    const float angle = vehicle.facing * 3.14159265F / 180.0F;
    const float s = std::sin(angle), c = std::cos(angle);
    const float rows[4][3] = {{c, 0, -s}, {0, 1, 0}, {s, 0, c}, {vehicle.to[0], vehicle.to[1], vehicle.to[2]}};
    for (u32 row = 0; row < 4; ++row)
        for (u32 i = 0; i < 3; ++i)
            store(base, where + 16 * row + 4 * i, rows[row][i]);
    REXLOG_INFO("ctf: a vehicle's place of {} is at {:.0f} {:.0f} {:.0f} now, for {}", vehicle.point, vehicle.to[0], vehicle.to[1], vehicle.to[2],
            vehicle.team == 1 ? "the US" : "Japan");
}

} // namespace

const Level *made()
{
    return g_made.load(std::memory_order_acquire);
}

const Level *wanted()
{
    if (!bf1943::ctf::WorldIsCtf() || !bf1943::ctf::PlacesOn())
        return nullptr;
    return level_of(bf1943::LevelFilesFolder(bf1943::LastLevelFolder()));
}

const Point *prepare(unsigned char *base, unsigned data)
{
    if (!address(data) || load(base, data) != kPointData)
        return nullptr;
    const Level *level = wanted();
    if (g_made.exchange(level, std::memory_order_acq_rel) != level)
    {
        for (Empty &empty : g_empty)
            empty.radius.store(0, std::memory_order_relaxed);
        for (Fixed &fixed : g_fixed)
            fixed.role.store(Role::kNone, std::memory_order_relaxed);
        if (level != nullptr)
            REXLOG_INFO("ctf: {}'s points go by our table (bf_ctf_places)", level->title);
    }
    const std::string name = name_of(base, data);
    const Point *point = point_of(level, name);
    if (point == nullptr)
        return nullptr;
    const bool server = bf1943::ctf::ServerSide();
    switch (point->role)
    {
    case Role::kNone:
        return nullptr;
    case Role::kBase:
        store(base, data + kTeam, static_cast<u32>(point->team));
        base[data + kFixed] = 1;
        base[data + kVisible] = 1;
        base[data + kOnMaps] = 0; // (as the carriers: the two flags are drawn by Reborn)
        base[data + kFromBelow] = 0;
        break;
    case Role::kFree:
    case Role::kCarrier:
        break;
    case Role::kClosed:
        store(base, data + kTeam, 0U);
        base[data + kFixed] = 1;
        base[data + kVisible] = 0;
        base[data + kOnMaps] = 0;
        base[data + kFromBelow] = 1;
        break;
    }
    if (point->role == Role::kCarrier && point->loose_pole != 0)
        base[data + kVisible] = 0;
    // Only a player's game keeps a loose pole: the server's would stand where nobody sees it.
    if (point->role == Role::kClosed && (server || point->loose_pole == 0))
        store(base, data + kPole, 0U);
    float place[3];
    place_of(base, data, place);
    if (point->empty > 0)
        for (Empty &empty : g_empty)
            if (empty.radius.load(std::memory_order_relaxed) == 0 ||
                (empty.x.load(std::memory_order_relaxed) == place[0] && empty.z.load(std::memory_order_relaxed) == place[2]))
            {
                empty.x.store(place[0], std::memory_order_relaxed);
                empty.z.store(place[2], std::memory_order_relaxed);
                empty.radius.store(point->empty, std::memory_order_relaxed);
                break;
            }
    if ((point->role == Role::kClosed || point->role == Role::kBase) && !server)
        for (Fixed &fixed : g_fixed)
            if (fixed.role.load(std::memory_order_relaxed) == Role::kNone ||
                (fixed.x.load(std::memory_order_relaxed) == place[0] && fixed.z.load(std::memory_order_relaxed) == place[2]))
            {
                fixed.x.store(place[0], std::memory_order_relaxed);
                fixed.z.store(place[2], std::memory_order_relaxed);
                fixed.role.store(point->role, std::memory_order_release);
                break;
            }
    constexpr const char *kRoles[] = {"left as it is", "a base", "free", "a carrier", "closed"};
    REXLOG_INFO("ctf: {} at {:.0f} {:.0f} {:.0f}: {}, team {}", name, place[0], place[1], place[2], kRoles[static_cast<int>(point->role)],
            load(base, data + kTeam));
    return point;
}

bool marks_base(const unsigned char *base, unsigned marker)
{
    return fixed_under(base, marker) == Role::kBase;
}

} // namespace bf::reborn::ctf_places

REX_HOOK_RAW(sub_8241DF90)
{
    using namespace bf::reborn::ctf_places;
    if (fixed_under(base, ctx.r4.u32) == Role::kClosed || of_rush(base, ctx.r4.u32))
        ctx.r3.u64 = 0; // as a marker that is not in the picture
    else
        __imp__sub_8241DF90(ctx, base);
}

REX_HOOK_RAW(sub_823507D8)
{
    if (bf1943::ctf::ServerSide())
        bf::reborn::ctf_places::prepare(base, ctx.r5.u32);
    const u32 flag = ctx.r3.u32, data = ctx.r5.u32;
    __imp__sub_823507D8(ctx, base);
    bf::reborn::held_flag::made(base, flag, data);
    bf::reborn::rush::point_made(base, flag, data);
}

REX_HOOK_RAW(sub_823409D8)
{
    using namespace bf::reborn::ctf_places;
    if (const Vehicle *vehicle = find(base, ctx.r3.u32).vehicle)
    {
        ctx.r4.u64 = static_cast<u64>(vehicle->team);
        if (vehicle->moves())
            move_place(base, ctx.r3.u32, *vehicle);
    }
    __imp__sub_823409D8(ctx, base);
}

REX_HOOK_RAW(sub_82354858)
{
    const auto found = bf::reborn::ctf_places::find(base, ctx.r3.u32);
    if (found.empty || (found.vehicle != nullptr && found.vehicle->team == 0))
    {
        ctx.r3.u64 = 0;
        return;
    }
    __imp__sub_82354858(ctx, base);
}
