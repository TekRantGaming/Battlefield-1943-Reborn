// The menu's "Detail distance", for all that it is meant for (docs/r2d/view-distance.md).
//
// The game has no such setting. It has a few numbers, each for a part of what it draws:
//
//   trees    trees and bushes: GlobalLodScale (+16) of its settings "Overgrowth". Every distance is multiplied by it before a
//            tree's detail is chosen, so a half of it keeps the detail twice as far
//   models   buildings, vehicles, soldiers and all other meshes: the same kind of number at 0x82AF7CE0 (0x8258AAD8)
//   things   the distance from which on a thing that stands still is not drawn at all (visibility.cpp)
//   ground   the shape of the ground: GeometryLodScale (+128) of its settings "VisualTerrain". See below
//   plants   grass and ferns: the ViewDistance (+44) of each kind of plant. The game lays its cells out for the largest one
//            when it makes a level's undergrowth, so for a new distance the undergrowth is made again, as the game does itself
//            when its settings change (0x827B32B0)
//   shadows  how far the sun's shadows reach (0x825E1DB0), with the shadow quality on Ultra alone
//
// 0.4.8.14 writes the first one alone. A thread of its own looks for the object through all of the game's memory, on Windows
// only. Here each number is written where the game is about to read it, with the object in its hands: no search, no thread,
// and the same on Linux.
//
// THE GROUND HAS A LIMIT. Its pieces are chosen by a tree that splits what is near (0x8279CD78), and the game has room for 368 of
// them, in lists on the stack that have this very size. At 8 times as far the sandbanks of Wake Island were missing: a piece
// that finds no room is left out. The tree also takes its nodes from a block of 256 KB and never looks for its end; the block
// has 1 MB here. So the cull runs with a finer number only as far as its pieces stay well below that room. When they do not, it runs once more in the
// same picture with a coarser number, down to the game's own, and comes back slowly.
//
// AND ITS MESHES HAVE ONE. The game makes 193 sets of buffers for them when a level begins, in five sizes: 8 of 1,024 corners, 25 of
// 576, 35 of 400, 50 of 324 and 75 of 289 (0x827A81A8). A piece with many materials needs a large one. One that finds none is
// not drawn at all, and nobody asks again for it. TekRantGaming saw it on 30 December 2026 on the three islands of Large Conquest,
// from high up and in the air raid: whole squares of the ground and of the sea's floor were gone. So there are more of each here.
//
// The way back, for each part: BF_VIEW_TREES, BF_VIEW_MODELS, BF_VIEW_THINGS, BF_VIEW_GROUND, BF_VIEW_PLANTS and BF_VIEW_SHADOWS name how many
// times as far this part goes, whatever the menu says. 1 is the game's own. BF_VIEW_LOG=1 writes down what a level has.
// BF_DEV_VIEW_FLIP=<seconds> turns all parts to and fro between their distance and the game's own, and the log has the time
// of each turn: two runs on a PC in use differ by more than the parts cost.
#include "bf/reborn/view_distance.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <bf/reborn/log.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

#include "visibility.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <ctime>
#endif

REX_EXTERN(__imp__sub_825FC638); // (renderer, what a frame takes from the settings, factor): once for each picture
REX_EXTERN(__imp__sub_825F2430); // (world renderer, ...): prepares a view, with the sun's shadows
REX_EXTERN(__imp__sub_825E1DB0); // (how many, direction, distance, ...): lays out the maps of the sun's shadows
REX_EXTERN(__imp__sub_8279CD78); // (cull): chooses the pieces of the ground for every view of a picture
REX_EXTERN(__imp__sub_827A81A8); // (pool, sizes, how many, all together): makes the buffers for the ground's meshes
REX_EXTERN(__imp__sub_82798ED0); // (pool, corners, indices, streams): takes one of them, or none
REX_EXTERN(__imp__sub_8279C648); // (walk, node): splits a node of its tree in four
REX_EXTERN(__imp__sub_8279C2D8); // (walk, node, neighbours, quad): the second pass, that adds what a neighbour needs
REX_EXTERN(__imp__sub_827B32B0); // (terrain): takes new settings, and makes what they change
REX_EXTERN(sub_8224DC90); // (a pointer): lets go of what it points to
REX_EXTERN(sub_8269C258); // (a pointer, object): points it to another object
REX_EXTERN(__imp__sub_827AEC58); // (update, live pieces): gives each chosen piece its mesh
REX_EXTERN(sub_827B1C60);
REX_EXTERN(__imp__sub_827B1C60); // (terrain, data, value, settings): makes the undergrowth, or none
REX_EXTERN(__imp__sub_827AB008); // (undergrowth, views, ...): what of the plants a picture sees
REX_EXTERN(__imp__sub_827B2058); // (terrain): its end

namespace bf::reborn::view_distance
{
namespace
{

using visibility::load32;
using visibility::load_float;
using visibility::store32;

constexpr u32 kModels = 0x82AF7CE0;
constexpr u32 kOvergrowthSettings = 0x82040568; // the class of the settings "Overgrowth"
constexpr float kMost = 8.0f;
constexpr float kMostGround = 3.0f; // on Wake Island the pieces allow for 2 to 2.5
constexpr float kMostShadows = 2.0f; // the last map covers more ground then, and is coarser from 21 m on
constexpr float kMostPlants = 2.0f; // more hides soldiers from whoever turns it up, and costs four times the plants

enum Part
{
    kTrees,
    kMeshes,
    kThings,
    kGround,
    kPlants,
    kShadows,
    kParts
};

std::atomic<float> g_times{1.0f};
std::atomic<bool> g_fine_shadows{false};

bool log_wanted()
{
    static const bool wanted = std::getenv("BF_VIEW_LOG") != nullptr;
    return wanted;
}

// For tests: whether it is the game's own turn now, and what each turn costs.
float flip_seconds()
{
    static const float seconds = []
    {
        const char *value = std::getenv("BF_DEV_VIEW_FLIP");
        return value ? std::strtof(value, nullptr) : 0.0f;
    }();
    return seconds;
}

double seconds_now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool own_turn()
{
    return flip_seconds() > 0.0f && i64(seconds_now() / flip_seconds()) % 2 == 0;
}

// The processor's time of the whole program in seconds.
double processor_seconds()
{
#if defined(_WIN32)
    FILETIME made, ended, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user))
        return 0.0;
    const auto ticks = [](const FILETIME &time) { return double(u64(time.dwHighDateTime) << 32 | time.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) * 1e-7;
#else
    return double(std::clock()) / CLOCKS_PER_SEC;
#endif
}

// Called once in each picture. The first third of a turn does not count, its plants and models are still on their way. Each turn has
// a line of its own: loading and the way to the place are for the reader to leave out.
void compare_turns()
{
    static bool s_own = false;
    static double s_from = 0, s_processor = 0;
    static u64 s_pictures = 0;
    const double now = seconds_now();
    ++s_pictures;
    if (s_from > now)
    {
        s_processor = processor_seconds();
        s_pictures = 0;
    }
    if (own_turn() == s_own)
        return;
    if (s_from != 0 && now > s_from && s_pictures != 0)
        REXLOG_INFO("View distance: a turn {}: {} pictures, {:.3f} ms for each, {:.3f} ms of all threads", s_own ? "of the game" : "farther",
                    s_pictures, (now - s_from) * 1000.0 / double(s_pictures),
                    (processor_seconds() - s_processor) * 1000.0 / double(s_pictures));
    s_own = own_turn();
    s_from = now + flip_seconds() / 3.0;
}

// How many times as far a part goes.
float times(Part part)
{
    static const auto fixed = []
    {
        constexpr const char *kNames[kParts] = {"BF_VIEW_TREES", "BF_VIEW_MODELS", "BF_VIEW_THINGS", "BF_VIEW_GROUND",
                                                "BF_VIEW_PLANTS", "BF_VIEW_SHADOWS"};
        std::array<float, kParts> all{};
        for (int i = 0; i < kParts; ++i)
            if (const char *value = std::getenv(kNames[i]))
                all[i] = std::clamp(std::strtof(value, nullptr), 0.05f, 32.0f);
        return all;
    }();
    if (own_turn())
        return 1.0f;
    if (fixed[part] > 0.0f)
        return fixed[part];
    const float menu = g_times.load(std::memory_order_relaxed);
    switch (part)
    {
    case kShadows: // coarser between 21 and 100 m, which only the largest maps hide (docs/r2d/view-distance.md)
        return g_fine_shadows.load(std::memory_order_relaxed) ? std::min(menu, kMostShadows) : 1.0f;
    case kThings: // in full to 2, half as fast from there on: they are the dearest part, and at 4 nobody sees what 2 left out
        return std::min(menu, std::max(2.0f, menu / 2.0f));
    case kGround:
        return std::min(menu, kMostGround);
    case kPlants:
        return std::min(menu, kMostPlants);
    default:
        return menu;
    }
}

void store_float(u8 *at, float value)
{
    store32(at, std::bit_cast<u32>(value));
}

// A number of the game's that we change: its own value stays known, so that a new setting starts from it again and not from
// what we wrote.
class Changed
{
public:
    float own(u32 address, float now)
    {
        const auto [at, fresh] = m_all.try_emplace(address, Pair{now, now});
        if (!fresh && at->second.ours != now)
            at->second = Pair{now, now}; // the game wrote it anew
        return at->second.own;
    }
    void wrote(u32 address, float value) { m_all[address].ours = value; }
    void clear() { m_all.clear(); }

private:
    struct Pair
    {
        float own, ours;
    };
    std::unordered_map<u32, Pair> m_all;
};

std::mutex g_mutex;
Changed g_numbers, g_plants;
float g_planted = 1.0f; // how far the undergrowth of this level was made for

// Writes the game's own value times a factor, but no more than the most unless the own is. False when nothing had to be written.
bool scale(Changed &changed, u8 *base, u32 address, float factor, float most = HUGE_VALF)
{
    const float now = load_float(base + address);
    if (!std::isfinite(now))
        return false;
    const float own = changed.own(address, now), wanted = std::min(own * factor, std::max(own, most));
    if (wanted == now)
        return false;
    store_float(base + address, wanted);
    changed.wrote(address, wanted);
    return true;
}

// The shadows of the sun are three maps, one behind the other. Where one ends and the next begins is a mix of even and logarithmic
// steps over the whole distance (0x825E1DB0), so a longer distance alone makes the near ones coarser too. Here the mix and the
// first end change with it, and the first two maps end where they ended: whatever lies in them looks as before, and the last
// map alone reaches farther.
struct Splits
{
    float distance, mix, first; // as in the settings
};

std::atomic<float> g_shadow_near{0.0f}; // where the view begins, from the picture before

float even_step(float near_end, float far_end, float part) { return near_end + (far_end - near_end) * part; }
float log_step(float near_end, float far_end, float part) { return near_end * std::pow(far_end / near_end, part); }

// False when the two ends cannot stay.
bool shadow_splits(const Splits &own, float near_end, float factor, Splits &out)
{
    const float far_end = own.distance * factor;
    const auto step = [&](float distance, float mix, float part)
    { return even_step(near_end, distance, part) * (1.0f - mix) + log_step(near_end, distance, part) * mix; };
    const float second = step(own.distance, own.mix, 2.0f / 3.0f);
    const float even = even_step(near_end, far_end, 2.0f / 3.0f), logarithmic = log_step(near_end, far_end, 2.0f / 3.0f);
    out = {far_end, (even - second) / (even - logarithmic), 0.0f};
    out.first = own.first * step(own.distance, own.mix, 1.0f / 3.0f) / step(far_end, out.mix, 1.0f / 3.0f);
    return out.mix >= 0.0f && out.mix <= 1.0f && std::isfinite(out.first) && out.first > 0.0f;
}

void shadows_farther(u8 *base, u32 settings)
{
    const u32 at[3] = {settings + 172, settings + 128, settings + 176};
    float now[3], own[3];
    for (int i = 0; i < 3; ++i)
    {
        now[i] = load_float(base + at[i]);
        own[i] = g_numbers.own(at[i], now[i]);
    }
    float wanted[3] = {own[0], own[1], own[2]};
    const float factor = times(kShadows), near_end = g_shadow_near.load(std::memory_order_relaxed);
    Splits out;
    if (factor > 1.0f && load32(base + settings + 132) == 3 && near_end > 0.0f && near_end < std::fabs(own[0]) &&
        shadow_splits({std::fabs(own[0]), own[1], own[2]}, near_end, factor, out))
    {
        wanted[0] = std::copysign(out.distance, own[0]);
        wanted[1] = out.mix;
        wanted[2] = out.first;
    }
    if (std::equal(now, now + 3, wanted))
        return;
    for (int i = 0; i < 3; ++i)
    {
        store_float(base + at[i], wanted[i]);
        g_numbers.wrote(at[i], wanted[i]);
    }
    if (log_wanted())
        REXLOG_INFO("View distance: shadows to {} m, mix {}, first {}; the game's own {} m, {}, {}; the view begins at {} m, maps of {} x {}",
                    wanted[0], wanted[1], wanted[2], own[0], own[1], own[2], near_end, load32(base + settings + 120),
                    load32(base + settings + 168));
}

// The ground's cull. Its argument: +0 how many views, +4 the views, +8 GeometryLodScale, +240 the memory of the picture. A view,
// 1200 bytes: +1176 its pieces, +1180 the room for them, +1184 how many. A piece, 48 bytes: +32 five half words that name it.
// The memory: +0 where it begins, +4 its size, +12 how much is taken.
constexpr u32 kMemoryBytes = 1u << 20;  // what the memory shall have. The game's own number uses 148 of its 256 KB already
constexpr u32 kMemorySpare = 16384;     // for what the picture takes after the cull, if anything
constexpr u32 kMostPieces = 170;        // of 368. A piece that goes keeps its mesh for some pictures more, so when the camera
                                        // jumps (a death, a new spawn) the old and the new pieces have to fit in together
constexpr u32 kFewPieces = 115;         // below it the number may grow again. Far below the most, so that it comes to rest: the
                                        // ground of a camera that stands still must not change its shape
constexpr u32 kLongEnough = 120;        // and only when so many culls in a row stayed below it. Not every cull has the same views:
                                        // one with few of them said "there is room" every few pictures, the number grew, the next
                                        // full one had too many pieces and took it down again, for ever. Squares of the ground went
                                        // to and fro between two shapes (TekRantGaming, 27 December 2026, a video of Iwo Jima)
thread_local u32 t_memory = 0;          // the memory of the cull that this thread runs, if we watch it
thread_local bool t_no_memory = false;

struct Ground
{
    float factor = 1.0f; // what the last picture had
    u32 pieces = 0, most = 0, most_memory = 0, again = 0, pictures = 0, least_free = ~0u;
    u32 few = 0;                               // how many culls in a row had few pieces
    u32 few_said = 0, grown = 0, least = ~0u; // for the log
};
Ground g_ground;

// How many different pieces the views want together.
u32 count_pieces(const u8 *base, u32 cull)
{
    struct Name
    {
        u8 bytes[10];
        auto operator<=>(const Name &) const = default;
    };
    static thread_local std::vector<Name> names;
    names.clear();
    const u32 views = load32(base + cull), first = load32(base + cull + 4);
    for (u32 view = first; view != first + views * 1200; view += 1200)
        for (u32 i = 0, pieces = load32(base + view + 1176), count = load32(base + view + 1184); i < count; ++i)
            std::memcpy(names.emplace_back().bytes, base + pieces + i * 48 + 32, sizeof(Name));
    std::sort(names.begin(), names.end());
    return u32(std::unique(names.begin(), names.end()) - names.begin());
}

bool memory_ends(const u8 *base)
{
    if (t_memory == 0 || load32(base + t_memory + 12) + kMemorySpare < load32(base + t_memory + 4))
        return false;
    t_no_memory = true;
    return true;
}

// Every kind of plant in the layers of a terrain: called with the address of its ViewDistance.
template <typename Each>
void each_plant(const u8 *base, u32 terrain, const Each &each)
{
    constexpr u32 kLayers = 3328, kLayer = 32, kLists = 16, kList = 16, kPlant = 80, kViewDistance = 44;
    for (u32 layer = load32(base + terrain + kLayers), end = load32(base + terrain + kLayers + 4); layer < end; layer += kLayer)
        for (u32 list = load32(base + layer + kLists), last = load32(base + layer + kLists + 4); list < last; list += kList)
            for (u32 plant = load32(base + list), stop = load32(base + list + 4); plant < stop; plant += kPlant)
                each(plant + kViewDistance);
}

} // namespace

void apply(u8 *base, double wanted, bool fine_shadows)
{
    const float menu = std::clamp(float(wanted), 1.0f, kMost);
    const bool new_shadows = g_fine_shadows.exchange(fine_shadows, std::memory_order_relaxed) != fine_shadows;
    if (g_times.exchange(menu, std::memory_order_relaxed) != menu || new_shadows)
        REXLOG_INFO("View distance: {:.2f} times the game's (trees {:.2f}, models {:.2f}, things {:.2f}, ground {:.2f}, plants "
                    "{:.2f}, shadows {:.2f})",
                    menu, times(kTrees), times(kMeshes), times(kThings), times(kGround), times(kPlants),
                    times(kShadows));
    if (flip_seconds() > 0.0f)
        compare_turns();
    visibility::g_farther.store(times(kThings), std::memory_order_relaxed);
    // The game writes this one once, at its start, and our menu may be there before that.
    if (const float models = 1.0f / times(kMeshes); load_float(base + kModels) != models)
        store_float(base + kModels, models);
}

} // namespace bf::reborn::view_distance

namespace view = bf::reborn::view_distance;

// (renderer, out, factor): the settings of trees and bushes that a picture takes.
REX_HOOK_RAW(sub_825FC638)
{
    const u32 settings = view::load32(base + ctx.r3.u32 + 6656);
    if (settings != 0 && view::load32(base + settings) == view::kOvergrowthSettings)
    {
        const std::lock_guard lock(view::g_mutex);
        view::scale(view::g_numbers, base, settings + 16, 1.0f / view::times(view::kTrees));
    }
    __imp__sub_825FC638(ctx, base);
}

// (world renderer, ...): the distance of the sun's shadows. The settings, "WorldRender": +128 the mix, +132 how many maps, +172 the
// distance (below 0 it goes before those of the level and of the view), +176 what the first end is multiplied by.
REX_HOOK_RAW(sub_825F2430)
{
    if (const u32 settings = view::load32(base + ctx.r3.u32 + 152); settings != 0)
    {
        const std::lock_guard lock(view::g_mutex);
        view::shadows_farther(base, settings);
    }
    __imp__sub_825F2430(ctx, base);
}

// (how many maps, direction, distance, ..., the view as the 14th): only to learn how near the view begins.
REX_HOOK_RAW(sub_825E1DB0)
{
    const u32 seen = view::load32(base + ctx.r1.u32 + 124);
    if (static thread_local double t_said = 0.0; view::log_wanted() && t_said != ctx.f1.f64)
    {
        t_said = ctx.f1.f64;
        REXLOG_INFO("View distance: {} shadow maps laid out for {} m, mix {}, first {}, the view begins at {} m", ctx.r3.u32, ctx.f1.f64,
                    ctx.f3.f64, ctx.f4.f64, seen != 0 ? view::load_float(base + seen + 24) : -1.0f);
    }
    if (seen != 0)
        view::g_shadow_near.store(view::load_float(base + seen + 24), std::memory_order_relaxed);
    __imp__sub_825E1DB0(ctx, base);
}

// (cull): with the finer number, and again with a coarser one when the ground's pieces came near their room.
REX_HOOK_RAW(sub_8279CD78)
{
    const u32 cull = ctx.r3.u32, memory = view::load32(base + cull + 240);
    const float wanted = view::times(view::kGround), own = view::load_float(base + cull + 8);
    if ((wanted == 1.0f && !view::log_wanted()) || memory == 0)
    {
        __imp__sub_8279CD78(ctx, base);
        return;
    }
    view::Ground &ground = view::g_ground; // one cull at a time: the next picture's waits for the end of this one's
    const u32 taken = view::load32(base + memory + 12);
    float factor = wanted < 1.0f ? wanted : std::clamp(ground.factor, 1.0f, wanted);
    if (ground.pictures == 0)
        factor = wanted;
    u32 pieces = 0;
    for (;;)
    {
        view::store_float(base + cull + 8, own * factor);
        ctx.r3.u64 = cull;
        view::t_memory = factor > 1.0f ? memory : 0;
        view::t_no_memory = false;
        __imp__sub_8279CD78(ctx, base);
        view::t_memory = 0;
        pieces = view::count_pieces(base, cull);
        if (factor <= 1.0f || (pieces <= view::kMostPieces && !view::t_no_memory))
            break;
        factor = std::max(1.0f, factor * 0.92f);
        view::store32(base + memory + 12, taken);
        ++ground.again;
    }
    view::store_float(base + cull + 8, own);
    ground.few = pieces < view::kFewPieces ? ground.few + 1 : 0;
    const bool grows = ground.few >= view::kLongEnough && factor < wanted;
    ground.factor = grows ? std::min(std::max(wanted, 1.0f), factor * 1.005f) : factor;
    ground.pieces = pieces;
    ++ground.pictures;
    if (!view::log_wanted())
        return;
    ground.few_said += pieces < view::kFewPieces;
    ground.grown += grows;
    ground.least = std::min(ground.least, pieces);
    ground.most = std::max(ground.most, pieces);
    ground.most_memory = std::max(ground.most_memory, view::load32(base + memory + 12));
    static u32 s_said = 0;
    if (ground.pictures - s_said < 1000)
        return;
    s_said = ground.pictures;
    REXLOG_INFO("View distance: the ground's last 1000 pictures: {} pieces now, {} at the most, {} KB of its memory, {:.2f} times as "
                "far now, {} culls again, {} meshes free at the least, {} views, {} pieces at the least, {} culls with few, grown {} times",
                pieces, ground.most, ground.most_memory / 1024, factor, ground.again, ground.least_free, view::load32(base + cull),
                ground.least, ground.few_said, ground.grown);
    ground.most = ground.most_memory = ground.again = ground.few_said = ground.grown = 0;
    ground.least_free = ground.least = ~0u;
}

// (pool, sizes, how many sizes, all together): a size, 16 bytes: +0 the streams, +4 how many sets, +8 the corners of each, +12 its
// indices. The last size gets what is left of them all. A list of the pool has room for 368 on the stack of who takes one.
REX_HOOK_RAW(sub_827A81A8)
{
    static constexpr struct
    {
        u32 corners, sets;
    } kSets[] = {{1024, 96}, {576, 128}, {400, 128}, {324, 160}, {289, 256}};
    const u32 sizes = ctx.r4.u32, count = ctx.r5.u32, all = ctx.r6.u32;
    static const bool s_own = std::getenv("BF_VIEW_MESHES") && *std::getenv("BF_VIEW_MESHES") == '0'; // the way back
    u32 before = 0, together = 0;
    for (u32 i = 0; i < count && !s_own; ++i)
    {
        const u32 at = sizes + i * 16, corners = view::load32(base + at + 8), indices = view::load32(base + at + 12);
        const u32 own = i + 1 == count ? (before < all ? all - before : 0) : view::load32(base + at + 4);
        u32 sets = own;
        for (const auto &size : kSets)
            if (indices != 0 && corners == size.corners)
                sets = std::max(own, size.sets);
        view::store32(base + at + 4, sets);
        before += own, together += sets;
    }
    if (!s_own)
        ctx.r6.u64 = together;
    REXLOG_INFO("View distance: the ground's meshes have {} sets of buffers in {} sizes, the game's own number is {}",
                s_own ? all : together, count, all);
    __imp__sub_827A81A8(ctx, base);
}

// (pool, corners, indices, streams): a piece that gets none is a hole in the ground. It is said, at most twenty times.
REX_HOOK_RAW(sub_82798ED0)
{
    const u32 corners = ctx.r4.u32, indices = ctx.r5.u32;
    __imp__sub_82798ED0(ctx, base);
    if (ctx.r3.u32 != 0)
        return;
    static std::atomic<u32> s_none{0};
    if (const u32 none = ++s_none; none <= 20)
        REXLOG_WARN("View distance: no buffers for a piece of the ground with {} corners and {} indices ({} so far): it is not drawn",
                    corners, indices, none);
}

// (walk, node): the node stays without children when the memory of the picture ends. That cull is not used.
REX_HOOK_RAW(sub_8279C648)
{
    if (!view::memory_ends(base))
        __imp__sub_8279C648(ctx, base);
}

// (walk, node, neighbours, quad): the same for the second pass.
REX_HOOK_RAW(sub_8279C2D8)
{
    if (!view::memory_ends(base))
        __imp__sub_8279C2D8(ctx, base);
}

// (update, live pieces): how many meshes are left, for the log.
REX_HOOK_RAW(sub_827AEC58)
{
    const u32 cache = view::load32(base + ctx.r3.u32 + 24);
    __imp__sub_827AEC58(ctx, base);
    if (view::log_wanted() && cache != 0)
        view::g_ground.least_free = std::min(view::g_ground.least_free, view::load32(base + cache + 36));
}

// (terrain, data, value, settings): makes the undergrowth for the distances that the plants have now.
REX_HOOK_RAW(sub_827B1C60)
{
    const u32 terrain = ctx.r3.u32, settings = ctx.r6.u32;
    {
        const std::lock_guard lock(view::g_mutex);
        const float factor = view::g_planted = view::times(view::kPlants);
        // The game lays out as many cells as two times the longest distance takes, one more if that is even, and never more
        // than 16 a side (0x827B08C0). A plant that reaches past 15 of them ends at a straight edge.
        const float most = settings != 0 ? view::load_float(base + settings + 0x54) * 7.5f : 0.0f;
        view::each_plant(base, terrain, [&](u32 distance) { view::scale(view::g_plants, base, distance, factor, most); });
    }
    if (view::log_wanted())
    {
        const auto number = [&](u32 at) { return view::load_float(base + settings + at); };
        const auto word = [&](u32 at) { return view::load32(base + settings + at); };
        REXLOG_INFO("View distance: ground {:08X}: patches {} of {}, detail {}, no pops from {}, draws in the depth to {}; plants: "
                    "density {} {}, cells of {} m, {} masks, {} jobs, side {}, mask {}, cache {}, most {}, cull {} {}, grown {}",
                    settings, word(0xC), word(0x10), number(0x80), number(0x18), number(0x8C), number(0x3C), number(0x50),
                    number(0x54), word(0x58), word(0x5C), int(word(0x60)), word(0x68), word(0x64), word(0x48), word(0x4C),
                    base[settings + 0xA5], base[settings + 0xC8]);
        std::unordered_map<u32, int> distances;
        view::each_plant(base, terrain, [&](u32 at) { ++distances[view::load32(base + at)]; });
        for (const auto &[distance, count] : distances)
            REXLOG_INFO("View distance: {} kinds of plants reach {} m", count, std::bit_cast<float>(distance));
    }
    __imp__sub_827B1C60(ctx, base);
}

// (undergrowth, how many views, ...): the log counts the plants and the cells that have none yet. A cell, 48 bytes: +40 its state,
// 6 and 7 with plants. A group of plants that is drawn, 24 bytes: +12 how many.
REX_HOOK_RAW(sub_827AB008)
{
    const u32 undergrowth = ctx.r3.u32;
    __imp__sub_827AB008(ctx, base);
    if (!view::log_wanted())
        return;
    static u32 s_pictures = 0, s_plants = 0, s_groups = 0, s_states[9]{};
    const u32 cells = view::load32(base + undergrowth + 84), count = view::load32(base + undergrowth + 80);
    for (u32 i = 0; i < count; ++i)
        ++s_states[std::min(view::load32(base + cells + i * 48 + 40), 8u)];
    u32 plants = 0, groups = 0;
    for (u32 at = view::load32(base + undergrowth + 2316), end = view::load32(base + undergrowth + 2320); at < end; at += 24, ++groups)
        plants += view::load32(base + at + 12);
    s_plants = std::max(s_plants, plants);
    s_groups = std::max(s_groups, groups);
    if (++s_pictures < 1000)
        return;
    REXLOG_INFO("View distance: the undergrowth's last 1000 pictures: {} cells, {} plants in {} groups at the most, cells of each state "
                "in a picture: {:.1f} {:.1f} {:.1f} {:.1f} {:.1f} {:.1f} {:.1f} {:.1f}", count, s_plants, s_groups,
                s_states[0] / 1e3, s_states[1] / 1e3, s_states[2] / 1e3, s_states[3] / 1e3, s_states[4] / 1e3, s_states[5] / 1e3,
                s_states[6] / 1e3, s_states[7] / 1e3);
    s_pictures = s_plants = s_groups = 0;
    std::fill(std::begin(s_states), std::end(s_states), 0u);
}

// (terrain): once for each picture before its part of the picture begins. New settings get more memory for the ground's
// cull. And new undergrowth when the plants' distance is another one, the way 0x827B1C60's own caller does it.
REX_HOOK_RAW(sub_827B32B0)
{
    const u32 terrain = ctx.r3.u32, pending = view::load32(base + terrain + 92);
    if (pending != 0 && view::load32(base + pending + 28) < view::kMemoryBytes && view::times(view::kGround) != 1.0f)
        view::store32(base + pending + 28, view::kMemoryBytes);
    __imp__sub_827B32B0(ctx, base);
    const u32 undergrowth = terrain + 104, surfaces = view::load32(base + terrain + 3344);
    if (view::load32(base + undergrowth) == 0 || surfaces == 0 || view::g_planted == view::times(view::kPlants))
        return;
    const auto begun = std::chrono::steady_clock::now();
    ctx.r3.u64 = undergrowth;
    sub_8224DC90(ctx, base);
    ctx.r3.u64 = terrain;
    ctx.r4.u64 = view::load32(base + surfaces);
    ctx.r5.u64 = view::load32(base + terrain + 96);
    ctx.r6.u64 = view::load32(base + terrain + 88);
    sub_827B1C60(ctx, base);
    ctx.r4.u64 = ctx.r3.u32;
    ctx.r3.u64 = undergrowth;
    sub_8269C258(ctx, base);
    REXLOG_INFO("View distance: the undergrowth was made again for {:.2f} times as far, {:.1f} ms", view::g_planted,
                std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - begun).count());
}

// (terrain): its end. The plants' memory goes with it, and another level's plants may lie in the same place.
REX_HOOK_RAW(sub_827B2058)
{
    {
        const std::lock_guard lock(view::g_mutex);
        view::g_plants.clear();
    }
    __imp__sub_827B2058(ctx, base);
}
