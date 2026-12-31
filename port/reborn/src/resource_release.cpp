// How the game lets go of a resource (a texture, a model, a sound) that nobody uses any more (0x82640DE0), so that the
// loader cannot take it up again at the same moment.
//
// THE GAME'S WAY
//
// The resource manager has a table of names, and each resource counts its users. A thread of its own loads the packages
// of a level. For each name in a package it asks the table (0x82634DF0). When the resource is there already, the loader
// puts it into the list of the package and counts itself as one more user.
//
// Whoever takes the count to zero, mostly the main thread, takes the resource apart: out of the lists of all packages,
// then its data, then its name out of the table, then its memory. So for all that time the table still names a resource
// that is on its way out. A loader that asks for it then gets it, and puts it into its list after the lists were looked
// through. Its memory is freed under the loader. When the package is through, the loader calls a function of each
// resource in the list (0x82632FB8), and of this one whatever stands in the freed memory by now.
//
// The other way to the same end: at a level's end the main thread goes through the table and takes back the use that the
// loader noted for each resource (0x82632B30). A resource that the loader has just got from the table goes with it.
//
// Any thread may also load one resource by its name (0x8264F490). When another thread is loading that one already, it
// waits until it is there, and that whole time it has not counted itself either.
//
// Seen once in 412 runs of ours (24 Dec 2026: a player joined a match, "Call to invalid or unregistered function at
// guest address 0x00000000", the fourth of eleven resources in the list). The original hung once at the same place
// (22 Dec 2026, in about sixty starts). It is the game's own fault, and it needs a level's end and the load of the next
// one at the same moment.
//
// HERE
//
// - The last user and the name go in one step, under the table's lock. From then on nobody finds the resource any more:
//   who asks gets a new one, as after the end of the game's own work.
// - A resource that the loader has from the table, an old one or a new one, counts one user more until the loader asks
//   for the next one. By then it has counted itself. A load by name counts one user more until it is through.
// - Before the loader calls the resources of a list, each of them is looked at. One that is gone would end the program:
//   the log says so, and it is taken out. That has not been seen since the two steps above.
//
// Everything else is the game's own, in its order and by its own functions.
//
// BF_RESOURCE_RELEASE=game gives the game's own way, to compare. BF_DEV_RESOURCES=count writes for each package how many
// resources were asked for, found, and let go of meanwhile. Two more words make a dangerous moment longer while a package
// is loaded: gap:20 has the last user wait for 20 ms before the name goes, late:20 has the loader wait for 20 ms behind
// each look into the table that found something. With both, gap:20,late:20, the game's own way ends the program at the
// first join, and ours plays on (docs/r2d/resources.md).
//
// WHERE THINGS LIE
//
// A resource, 36 bytes: +0 its functions (0 one user more, 4 one less, 8 its name, 12 its type), +4 its data, +28 how
// many users, +33 flags. The manager (its address stands at 0x82CADB84): +48 the lock of the table of names, +308 a byte:
// the loader is at work. A package: +16 its lock, +52 and +56 the begin and the end of its list.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <utility>

#include <bf/reborn/log.h>
#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

REX_EXTERN(__imp__sub_82640DE0); // (resource): one user less, how many are left; the last one takes it apart
REX_EXTERN(__imp__sub_82634DF0); // (manager, name, type, how, found): the resource of a name, a new one if there is none
REX_EXTERN(__imp__sub_8263EC90); // (manager, name, its loader, how, found): the next resource of a package
REX_EXTERN(__imp__sub_8264C1F0); // (manager, package's name, ..): loads what is in a package
REX_EXTERN(__imp__sub_8264F490); // (manager, its loader, name, how, what): loads one resource by its name
REX_EXTERN(__imp__sub_82632FB8); // (manager, package): tells each resource of a package that all are there
REX_EXTERN(__imp__sub_826374D8); // (manager, name, type): takes a name out of the table
REX_EXTERN(sub_826374D8);
REX_EXTERN(sub_82637470); // (resource): waits for a load of it that still runs
REX_EXTERN(sub_8263EA90); // (manager, resource, its name too): out of all lists, frees its data
REX_EXTERN(sub_82624D90); // (address): frees memory
REX_EXTERN(sub_82652000); // the note of the last lock that this thread took
REX_EXTERN(sub_82651FF0); // (note): sets it
REX_EXTERN(sub_82652020); // (lock): enters it
REX_EXTERN(sub_82652028); // (lock): leaves it
REX_EXTERN(sub_82640DE0);

namespace
{

constexpr u32 kManager = 0x82CADB84, kNamesLock = 48, kLoading = 308;
constexpr u32 kFunctions = 0x82042B28, kCountLess = 4, kName = 8, kType = 12;
constexpr u32 kData = 4, kUsers = 28, kFlags = 33;
constexpr u8 kNamed = 2, kAlways = 4; // in the table of names; never counted and never freed
constexpr i64 kAlwaysUsers = 100000; // what the game's functions say of such a one
constexpr u32 kPackageLock = 16, kList = 52, kListEnd = 56;
constexpr u32 kNameSize = 512;
constexpr u32 kNote = 80, kText = 112; // in our frame, below them what the functions we call may write
constexpr u32 kFrame = 704;

struct Watch
{
    bool on = false;
    std::chrono::milliseconds gap{0}, late{0};
};

const Watch &watch()
{
    static const Watch value = []
    {
        Watch w;
        if (const char *text = std::getenv("BF_DEV_RESOURCES"))
        {
            const auto after = [text](const char *word) {
                const char *const at = std::strstr(text, word);
                return std::chrono::milliseconds(at ? std::atoi(at + std::strlen(word)) : 0);
            };
            w.on = *text != 0;
            w.gap = after("gap:");
            w.late = after("late:");
        }
        return w;
    }();
    return value;
}

bool games_way()
{
    static const bool value = []
    {
        const char *text = std::getenv("BF_RESOURCE_RELEASE");
        return text && std::strcmp(text, "game") == 0;
    }();
    return value;
}

struct Counts
{
    std::atomic<u32> asked{0}, found{0}, found_without_a_user{0}, by_name{0};
    std::atomic<u32> gone{0}, gone_while_loading{0};
} g_counts;

u32 load32(u8 *base, u32 address)
{
    u32 value;
    std::memcpy(&value, bf::runtime::guest_pointer(base, address), sizeof(value));
    return __builtin_bswap32(value);
}

void store32(u8 *base, u32 address, u32 value)
{
    value = __builtin_bswap32(value);
    std::memcpy(bf::runtime::guest_pointer(base, address), &value, sizeof(value));
}

u8 &flags_of(u8 *base, u32 resource)
{
    return *bf::runtime::guest_pointer(base, resource + kFlags);
}

// The count of users as the game's own functions change it: a word of the console, in one step.
u32 *users_of(u8 *base, u32 resource)
{
    return reinterpret_cast<u32 *>(bf::runtime::guest_pointer(base, resource + kUsers));
}

i32 users(u8 *base, u32 resource)
{
    return i32(__builtin_bswap32(__atomic_load_n(users_of(base, resource), __ATOMIC_SEQ_CST)));
}

// Adds to the count, unless it is not above `above`. Returns whether it did, and the count before.
struct Counted
{
    bool done;
    i32 before;
};
Counted count(u8 *base, u32 resource, i32 more, i32 above)
{
    u32 *const at = users_of(base, resource);
    u32 seen = __atomic_load_n(at, __ATOMIC_SEQ_CST);
    while (true)
    {
        const i32 before = i32(__builtin_bswap32(seen));
        if (before <= above)
            return {false, before};
        const u32 wanted = __builtin_bswap32(u32(before + more));
        if (__atomic_compare_exchange_n(at, &seen, wanted, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
            return {true, before};
    }
}
constexpr i32 kAnyCount = INT32_MIN;

// A call through a function table of the game's, as its own code makes it. Returns what the function gives back.
u32 call(PPCContext &ctx, u8 *base, u32 object, u32 function)
{
    const u32 address = load32(base, load32(base, object) + function);
    const bf::runtime::CodeLayout &layout = bf::runtime::FunctionTable::current()->layout;
    PPCFunc *host = nullptr;
    std::memcpy(&host, base + layout.table_address() + u64(address - layout.code_base) * 2, sizeof(host));
    ctx.r3.u64 = object;
    host(ctx, base);
    return ctx.r3.u32;
}

// A frame on the game's stack for the calls from here.
class Frame
{
public:
    Frame(PPCContext &ctx, u8 *base) : ctx_(ctx), back_(ctx.lr)
    {
        store32(base, ctx.r1.u32 - 8, u32(back_));
        store32(base, ctx.r1.u32 - kFrame, ctx.r1.u32);
        ctx.r1.u32 -= kFrame;
    }
    ~Frame()
    {
        ctx_.r1.u32 += kFrame;
        ctx_.lr = back_;
    }
    Frame(const Frame &) = delete;
    Frame &operator=(const Frame &) = delete;

private:
    PPCContext &ctx_;
    u64 back_;
};

// A lock of the game's, taken as its own code takes it: each thread keeps a note of the last one, on its stack.
class GameLock
{
public:
    GameLock(PPCContext &ctx, u8 *base, u32 lock) : ctx_(ctx), base_(base), lock_(lock)
    {
        const u32 note = ctx.r1.u32 + kNote;
        sub_82652000(ctx, base);
        before_ = ctx.r3.u32;
        store32(base, note, lock);
        store32(base, note + 4, before_);
        ctx.r3.u64 = lock;
        sub_82652020(ctx, base);
        ctx.r3.u64 = note;
        sub_82651FF0(ctx, base);
    }
    ~GameLock()
    {
        ctx_.r3.u64 = before_;
        sub_82651FF0(ctx_, base_);
        ctx_.r3.u64 = lock_;
        sub_82652028(ctx_, base_);
    }
    GameLock(const GameLock &) = delete;
    GameLock &operator=(const GameLock &) = delete;

private:
    PPCContext &ctx_;
    u8 *base_;
    u32 lock_, before_;
};

bool loading(u8 *base)
{
    const u32 manager = load32(base, kManager);
    return manager != 0 && *bf::runtime::guest_pointer(base, manager + kLoading) != 0;
}

} // namespace

// For bf::reborn::level_loads (port/app/src/app_host.cpp).
bool level_loads_at(std::uint8_t *base) { return loading(base); }

namespace
{

void count_gone(u8 *base)
{
    ++g_counts.gone;
    if (loading(base))
        ++g_counts.gone_while_loading;
}

// For tests: makes a dangerous moment longer while a package is loaded.
void make_longer(u8 *base, std::chrono::milliseconds by)
{
    if (by.count() > 0 && loading(base))
        std::this_thread::sleep_for(by);
}

// What the loader of this thread has from the table and may not have counted itself for yet. Each package and each load
// by name has its own: one may begin inside the other.
struct Held
{
    u32 resource = 0;
    bool had_no_user = false; // a new one, or somebody else made it and is about to use it
    bool asks = false; // the next look into the table is the loader's own
};
thread_local Held t_held;

void let_go_of_held(PPCContext &ctx, u8 *base)
{
    const u32 resource = std::exchange(t_held.resource, 0);
    if (resource == 0)
        return;
    if (t_held.had_no_user && users(base, resource) == 1)
    {
        count(base, resource, -1, 0); // as it was found
        return;
    }
    ctx.r3.u64 = resource;
    sub_82640DE0(ctx, base);
}

} // namespace

// (resource): one user less. Returns how many are left.
REX_HOOK_RAW(sub_82640DE0)
{
    const u32 resource = ctx.r3.u32;
    if (games_way())
    {
        __imp__sub_82640DE0(ctx, base);
        if (watch().on && ctx.r3.u32 == 0)
            count_gone(base);
        return;
    }
    if (flags_of(base, resource) & kAlways)
    {
        ctx.r3.s64 = kAlwaysUsers;
        return;
    }
    if (const Counted one = count(base, resource, -1, 1); one.done)
    {
        ctx.r3.s64 = i64(one.before) - 1;
        return;
    }
    // Perhaps the last one. Nobody can get the resource by its name while we hold the table.
    i32 left;
    {
        const Frame frame(ctx, base);
        ctx.lr = 0x82640E3C;
        const u32 manager = load32(base, kManager);
        {
            const GameLock names(ctx, base, manager + kNamesLock);
            left = count(base, resource, -1, kAnyCount).before - 1;
            if (left == 0 && (flags_of(base, resource) & kNamed) != 0)
            {
                const u32 type = call(ctx, base, resource, kType);
                ctx.r4.u64 = ctx.r1.u32 + kText;
                ctx.r5.u64 = kNameSize;
                const u32 name = call(ctx, base, resource, kName);
                ctx.r3.u64 = manager;
                ctx.r4.u64 = name;
                ctx.r5.u64 = type;
                sub_826374D8(ctx, base);
                flags_of(base, resource) &= u8(~kNamed);
            }
        }
        if (left == 0)
        {
            if (watch().on)
                count_gone(base);
            make_longer(base, watch().gap);
            ctx.r3.u64 = resource;
            sub_82637470(ctx, base);
            ctx.r3.u64 = manager;
            ctx.r4.u64 = resource;
            ctx.r5.u64 = 0;
            sub_8263EA90(ctx, base);
            store32(base, resource, kFunctions);
            if (const u32 data = load32(base, resource + kData))
                call(ctx, base, data, kCountLess);
            ctx.r3.u64 = resource;
            sub_82624D90(ctx, base);
        }
    }
    ctx.r3.s64 = left;
}

// (manager, name, type, how, found): the resource of a name.
REX_HOOK_RAW(sub_82634DF0)
{
    const u32 manager = ctx.r3.u32, found = ctx.r7.u32;
    if (!std::exchange(t_held.asks, false))
    {
        __imp__sub_82634DF0(ctx, base);
        return;
    }
    if (games_way())
    {
        __imp__sub_82634DF0(ctx, base);
        if (*bf::runtime::guest_pointer(base, found) != 0 && users(base, ctx.r3.u32) == 0)
            ++g_counts.found_without_a_user;
        return;
    }
    const PPCRegister given[] = {ctx.r3, ctx.r4, ctx.r5, ctx.r6, ctx.r7};
    u32 resource;
    {
        const Frame frame(ctx, base);
        const GameLock names(ctx, base, manager + kNamesLock);
        ctx.r3 = given[0], ctx.r4 = given[1], ctx.r5 = given[2], ctx.r6 = given[3], ctx.r7 = given[4];
        __imp__sub_82634DF0(ctx, base);
        resource = ctx.r3.u32;
        if (resource != 0 && (flags_of(base, resource) & kAlways) == 0)
        {
            t_held.resource = resource;
            t_held.had_no_user = count(base, resource, 1, kAnyCount).before == 0;
            if (t_held.had_no_user && *bf::runtime::guest_pointer(base, found) != 0)
                ++g_counts.found_without_a_user;
        }
    }
    ctx.r3.u64 = resource;
}

// (manager, name, its loader, how, found): the next resource of a package.
REX_HOOK_RAW(sub_8263EC90)
{
    const PPCRegister given[] = {ctx.r3, ctx.r4, ctx.r5, ctx.r6, ctx.r7};
    const u64 back = ctx.lr;
    let_go_of_held(ctx, base);
    ctx.r3 = given[0], ctx.r4 = given[1], ctx.r5 = given[2], ctx.r6 = given[3], ctx.r7 = given[4];
    ctx.lr = back;
    t_held.asks = true;
    __imp__sub_8263EC90(ctx, base);
    if (!watch().on)
        return;
    ++g_counts.asked;
    if (*bf::runtime::guest_pointer(base, given[4].u32) == 0)
        return;
    ++g_counts.found;
    make_longer(base, watch().late);
}

// (manager, package's name, ..): loads what is in a package.
REX_HOOK_RAW(sub_8264C1F0)
{
    const Held outer = std::exchange(t_held, Held{});
    __imp__sub_8264C1F0(ctx, base);
    const PPCRegister result = ctx.r3;
    const u64 back = ctx.lr;
    let_go_of_held(ctx, base);
    t_held = outer;
    ctx.r3 = result;
    ctx.lr = back;
    if (watch().on)
        REXLOG_INFO("Resources: a package is loaded. So far {} asked for, {} found, {} of them without a user, {} loaded by "
                    "name; {} let go of for good, {} of them while a package was loaded",
                    g_counts.asked.load(), g_counts.found.load(), g_counts.found_without_a_user.load(),
                    g_counts.by_name.load(), g_counts.gone.load(), g_counts.gone_while_loading.load());
}

// (manager, its loader, name, how, what): loads one resource by its name. Who called this counts itself behind it. So the
// count goes back to what it would be without us, and nobody takes the resource apart here, also when that is no user.
REX_HOOK_RAW(sub_8264F490)
{
    ++g_counts.by_name;
    if (games_way())
    {
        __imp__sub_8264F490(ctx, base);
        return;
    }
    const Held outer = std::exchange(t_held, Held{0, false, true});
    __imp__sub_8264F490(ctx, base);
    const Held own = std::exchange(t_held, outer);
    if (own.resource != 0)
        count(base, own.resource, -1, kAnyCount);
}

// (manager, package): tells each resource of a package that all are there.
REX_HOOK_RAW(sub_82632FB8)
{
    const PPCRegister manager = ctx.r3, package = ctx.r4;
    const u64 back = ctx.lr;
    {
        const Frame frame(ctx, base);
        const GameLock lock(ctx, base, package.u32 + kPackageLock);
        u32 at = load32(base, package.u32 + kList), end = load32(base, package.u32 + kListEnd);
        const u32 begin = at, all = (end - begin) / 4;
        while (at < end)
        {
            const u32 resource = load32(base, at);
            if (load32(base, resource) == kFunctions)
            {
                at += 4;
                continue;
            }
            std::string words;
            for (u32 i = 0; i < 9; ++i)
            {
                char word[12];
                std::snprintf(word, sizeof(word), " %08X", load32(base, resource + 4 * i));
                words += word;
            }
            REXLOG_ERROR("Resources: number {} of {} in a package's list is gone. At {:08X} stands{}",
                         (at - begin) / 4 + 1, all, resource, words);
            if (games_way())
            {
                at += 4;
                continue;
            }
            std::memmove(bf::runtime::guest_pointer(base, at), bf::runtime::guest_pointer(base, at + 4), end - at - 4);
            end -= 4;
            store32(base, package.u32 + kListEnd, end);
        }
    }
    ctx.r3 = manager;
    ctx.r4 = package;
    ctx.lr = back;
    __imp__sub_82632FB8(ctx, base);
}

// (manager, name, type): takes a name out of the table. In the game's own way the last step but one, and until here the
// loader can still find the resource.
REX_HOOK_RAW(sub_826374D8)
{
    if (games_way())
        make_longer(base, watch().gap);
    __imp__sub_826374D8(ctx, base);
}
