// The game's frame and what it waits for: the answers to the library's Swap, Synchronize and Present, the fences, the
// locks of a resource, the event queries, the times of the card and the callback at each refresh of the screen
// (docs/app-render.md, "The frame and the fences").
//
// On the console these wrote packets for the graphics chip, and the chip wrote into memory how far it had come. Here a
// fence is a place in the stream of our own calls (renderer/sync/src/fences.h). It has passed once the stream is played
// that far, since a draw reads all it needs of the game's memory when it is played. Whoever waits for one sleeps until
// our thread is there.
//
// The engine's frame (src/render/c0541): it draws, calls Synchronize, resolves into the front buffer, calls Present, lets
// its bindings go and puts a fence.
#include "bind_library.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <utility>

#include <bf/app/app_host.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

#include "bind_play.h"
#include "bind_render.h"
#include "bind_render_begin.h"
#include "bind_render_draw.h"
#include "bind_render_feel.h"
#include "bind_render_profile.h"
#include "bind_render_timeline.h"
#include "bind_render_times.h"
#include "platform/core/threads/host_sleep.h"
#include "renderer/device/src/constants.h"
#include "renderer/device/src/draw_state.h"
#include "renderer/sync/src/fences.h"
#include "renderer/sync/src/refresh.h"

namespace bf::app::render
{
namespace
{

namespace at = bf::device::at;
using bf::loader::start::Thread;
using bf::device::Guest;
using bf::runtime::LogLevel;
using bf::runtime::write_log;
using bf::sync::Fences;

// Of the device: the setting D3DRS_PRESENTINTERVAL, and the word with its threshold (src/d3d/c1079/views.h).
constexpr u32 kPresentInterval = 13596, kPresentThreshold = 11860;
constexpr u32 kSetSwapCallback = 0x82160FF0;

u64 now_ns()
{
    return u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                   .count());
}

// ---- the fences ----

// Never destroyed: a thread of the game may still ask while the program ends.
Fences &fences()
{
    static Fences &all = *new Fences;
    return all;
}

std::mutex g_making; // a number, and the device's word that names the next one
std::atomic<u64> g_presents{0};

// Everything called up to here gets the next number, and may be played. The number after it goes into the main device:
// the engine and our entries write that one into the resources they let go.
u32 make_fence(Guest &guest)
{
    std::lock_guard<std::mutex> hold(g_making);
    const u32 fence = fences().make(publish_program());
    if (const u32 device = main_device(guest))
        guest.store32(device + at::kFence, fences().next());
    return fence;
}

bool has_passed(u32 fence)
{
    const Fences::Look look = fences().look(fence);
    if (look.state != Fences::State::kMade)
        return look.state == Fences::State::kPassed;
    // With the renderer gone nobody plays the stream any more, and nobody reads what stands in it.
    if (started() && !work_passed(look.place))
        return false;
    fences().reached(fence);
    return true;
}

// The next number is asked for before anybody made it: its point is here. Only the thread that draws may say so, since
// what it writes meanwhile would stand behind the point. Any other waits until that thread does, but not for ever: that
// thread may be waiting for this one.
void make_next(Guest &guest, u32 fence)
{
    constexpr u32 kPatience = 100; // milliseconds
    const u32 device = main_device(guest);
    const u32 owner = device ? guest.load32(device + at::kOwnerThread) : 0;
    const Thread *const thread = Thread::current();
    const bool another = owner && thread && thread->thread_id() != owner;
    for (u32 i = 0; another && i < kPatience && fences().look(fence).state == Fences::State::kNext; ++i)
        bf::platform::threads::host_sleep_for_us(1000);
    if (fences().look(fence).state == Fences::State::kNext)
        make_fence(guest);
}

} // namespace

void wait_for_fence(Guest &guest, u32 fence)
{
    if (has_passed(fence))
        return;
    if (fences().look(fence).state == Fences::State::kNext)
        make_next(guest, fence);
    const Fences::Look look = fences().look(fence);
    if (look.state != Fences::State::kMade || has_passed(fence))
        return;
    const u64 from = now_ns();
    work_wait(look.place);
    fences().reached(fence);
    if (const auto told = reborn_render().fence_waited)
        told((now_ns() - from) / 1000);
}

// ---- what a device asks at its start and its end ----

bf::device::Host::Screen GameHost::screen()
{
    const RebornRender &reborn = reborn_render();
    const VideoMode mode = reborn.video_mode ? reborn.video_mode() : VideoMode();
    return {std::clamp(mode.width, 640u, 4095u), std::clamp(mode.height, 480u, 4095u),
            float(std::clamp(mode.refresh, 24.0, 240.0))};
}

uint32_t GameHost::next_fence() { return fences().next(); }

void GameHost::finish()
{
    Guest guest = guest_of(bf::app::AppHost::current()->virtual_base());
    wait_for_fence(guest, make_fence(guest));
}

// ---- the refresh of the screen ----

RebornRender &reborn_render()
{
    static RebornRender given;
    return given;
}

u64 swaps_issued() { return g_presents.load(std::memory_order_relaxed); }

u64 refresh_period()
{
    const RebornRender &reborn = reborn_render();
    if (reborn.guest_vsync && !reborn.guest_vsync())
        return 1'000'000;
    const double rate = reborn.video_mode ? reborn.video_mode().refresh : 60.0;
    return u64(1e9 / std::clamp(rate, 24.0, 240.0));
}

namespace
{

// SetSwapCallback 82160FF0(device, function): the library called the function at each refresh, from the chip's interrupt,
// with the refreshes and the frames shown so far. A thread of ours calls it, from the first one the game gives on.
int beat()
{
    constexpr u32 kProcessor = 2; // the one the interrupt came to
    Thread *const thread = Thread::current();
    bf::runtime::FunctionTable *const table = bf::runtime::FunctionTable::current();
    if (!thread || !table)
        return 0;
    thread->set_active_cpu(u8(kProcessor));
    Guest guest = guest_of(bf::app::AppHost::current()->virtual_base());
    u32 refreshes = 0;
    for (u64 next = now_ns() + refresh_period(); started();)
    {
        const u64 now = now_ns();
        if (now < next)
        {
            bf::platform::threads::host_sleep_for_us(std::min<u64>((next - now) / 1000 + 1, 20'000));
            continue;
        }
        next = std::max(next + refresh_period(), now); // what came too late is made up for by no burst
        ++refreshes;
        const u32 device = main_device(guest);
        const u32 callback = device ? guest.load32(device + at::kSwapCallback) : 0;
        if (!callback)
            continue;
        const u32 words = thread->scratch();
        guest.store32(words, refreshes);
        guest.store32(words + 4, u32(swaps_played()));
        guest.store32(words + 8, 0);
        const u64 args[] = {words};
        table->execute_interrupt(*thread->context(), callback, args, 1);
    }
    return 0;
}

void set_swap_callback(Call &c)
{
    c.guest.store32(c.at + at::kSwapCallback, c.w(1));
    static std::once_flag once;
    if (!c.w(1) || !started())
        return;
    std::call_once(once, [] {
        Thread::Params params;
        params.stack_size = 128 * 1024;
        params.guest = false;
        params.host_fn = beat;
        auto *const thread = new Thread(bf::app::AppHost::current()->kernel(), std::move(params));
        thread->set_name("Screen Refresh");
        thread->create();
    });
}

// ---- the frame ----

// Swap 82160310(device, front buffer), and Synchronize 82160848(device), which gives it none: the frame's draws end. The
// game's own frame limit goes along.
void swap(Call &c)
{
    take_ownership(c.context);
    set_predication(c.guest, c.at, 0, 0);
    record_swap(bf::sync::swap_interval(c.guest.load32(c.at + kPresentInterval)),
                bf::sync::swap_threshold(c.guest.load32(c.at + kPresentThreshold)));
}

struct HandOver
{
    const Guest &guest;
    u32 texture; // the front buffer
};

void hand_over(void *what)
{
    const HandOver &frame = *static_cast<const HandOver *>(what);
    const u64 number = g_presents.fetch_add(1, std::memory_order_relaxed) + 1;
    feel_swapped(number);
    game_frame_ended(number);
    record_present(frame.texture, number, frame.guest);
}

// Present 82160850(device, front buffer, parameters): the picture goes to the screen. Then the game waits until the
// picture before it was played, so it is one frame ahead at the most, or two with Reborn's "Future frame rendering".
void present(Call &c)
{
    static u32 last = 0, older = 0; // the fences of the frames before. One thread at a time has the main device.
    take_ownership(c.context);
    HandOver frame{c.guest, c.w(1)};
    const RebornRender &reborn = reborn_render();
    const bool late = begins_late();
    if (reborn.present_begins)
        reborn.present_begins(late);
    if (reborn.game_frame)
        reborn.game_frame(c.base, hand_over, &frame); // Reborn's work once a frame, with its frame limit in front
    else
        hand_over(&frame);
    const u32 fence = make_fence(c.guest);
    const u32 before = reborn.two_frames && reborn.two_frames() ? older : last;
    older = std::exchange(last, fence);
    wait_for_fence(c.guest, before);
    disown_all(c.context);
    if (reborn.others_took)
        reborn.others_took(begin_others_took());
    const u64 next = swaps_issued() + 1;
    using Moment = std::chrono::steady_clock::time_point;
    if (feel_measures() && reborn.limit_begins)
        feel_limit(next, reborn.limit_begins());
    double waited = 0.0;
    if (late)
    {
        InPhase in(Phase::kBegins);
        waited = begin_wait(next, reborn.limit_begins ? reborn.limit_begins() : Moment{});
    }
    const bool looked = reborn.present_returned && reborn.present_returned(waited);
    begin_begun(next);
    feel_begins(next, looked, waited);
    timeline_frame(next);
    profile_frame();
    if (!started())
        bf::platform::threads::host_sleep_for_us(1000); // nothing else holds the game's frames then
}

// ---- points in the work ----

// InsertFence 82165DE0(device). A recording has no point of its own: it stands where it is run.
void insert_fence(Call &c)
{
    if (c.guest.load8(c.at + at::kFlags0) & 0x80)
        return c.answer(c.guest.load32(c.at + at::kFence));
    take_ownership(c.context);
    c.answer(make_fence(c.guest));
}

// InsertCallback 82165EA8(device, flags, function, value): the function runs once everything before it is done. The
// engine gives two of its own, which write the time base into its table of the card's times (src/render/c0543/timing.cpp).
void insert_callback(Call &c)
{
    constexpr u32 kEnd = 0x82599248, kBegin = 0x82599290;       // the engine's functions
    constexpr u32 kEnds = 0x82AF7DA8, kBegins = 0x82AF7D90;     // and its times, 8 bytes each
    const u32 function = c.w(2), value = c.w(3);
    if (function == kEnd || function == kBegin)
        return record_stamp(c.guest.host((function == kEnd ? kEnds : kBegins) + 8 * value));
    static std::atomic<bool> told{false};
    if (!told.exchange(true))
        write_log(LogLevel::warn, "render: the game wants {:08X} called at a point of the card's work", function);
    wait_for_fence(c.guest, make_fence(c.guest));
    const u32 args[] = {value};
    c.game.call(function, args, 1);
}

// ---- the lock of a resource ----

// A range of changed lines, 128 bytes each: the first and the one after the last, 16 bits each. Bit 15 of a half says
// that it counts 16 lines.
u32 widened(u32 range, u32 offset, u32 size)
{
    constexpr u32 kCoarse = 0x8000, kLargestFine = 32767, kCoarseBias = 0x80000;
    const auto lines = [](u32 half) { return half & kCoarse ? (half & 0x7FFF) << 4 : half; };
    u32 first = std::min(lines(range >> 16), offset >> 7);
    u32 last = std::max(lines(range & 0xFFFF), (offset + size + 127) >> 7);
    if (first >= kLargestFine)
        first = (first + kCoarseBias) >> 4;
    if (last >= kLargestFine)
        last = (last + kCoarseBias + 15) >> 4;
    return (first << 16) | last;
}

// 82175EB8(resource, level, base data, mip data, address, size, flags), under every lock of a texture, a surface or a
// buffer. It waits for the last draw that uses the memory, or, for a lock that only reads, for the last resolve into it.
// What the game may change is noted in the resource, and the unlock (821761B0, the library's own code) tells it to
// FlushCpuRange. Gives the address, or its view without the processor's cache.
void lock_resource(PPCContext &ctx, u8 *base)
{
    constexpr u32 kReadsOnly = 0x1010, kUncached = 0x10, kChangesNothing = 1;
    constexpr u32 kFence = 8, kReadFence = 12, kBaseRange = 20, kMipRange = 24, kParent = 24;
    constexpr u32 kTypeSurface = 4, kHasParent = 0x40000000, kTracksChanges = 0x200000, kOneLock = 0x100;
    Guest guest = guest_of(base);
    const u32 resource = ctx.r3.u32, level = ctx.r4.u32, base_data = ctx.r5.u32, mip_data = ctx.r6.u32;
    const u32 address = ctx.r7.u32, size = ctx.r8.u32, flags = ctx.r9.u32;
    const u32 common = guest.load32(resource);
    u32 owner = resource;
    if ((common & 0xF) == kTypeSurface && (common & kHasParent))
        if (const u32 parent = guest.load32(resource + kParent))
            owner = parent;
    wait_for_fence(guest, guest.load32(owner + (flags & kReadsOnly ? kReadFence : kFence)));
    guest.atomic_add32(resource, kOneLock);
    const bool uncached = flags & kUncached;
    if ((uncached || (common & kTracksChanges)) && !(flags & kChangesNothing))
    {
        const bool mips = level && mip_data;
        const u32 range = resource + (mips ? kMipRange : kBaseRange);
        guest.store32(range, widened(guest.load32(range), address - ((mips ? mip_data : base_data) & ~127u), size));
    }
    ctx.r3.u64 = uncached ? bf::device::gpu_address(address) + 0xC0000000u : address;
}

// ---- the queries ----
//
// The game only asks for events: is everything before a point done? The object is the library's, of 156 bytes in the
// game's memory (src/d3d/c1090/query.cpp).

constexpr u32 kEvent = 8; // the type
constexpr u32 kQueryBytes = 156, kQueryDevice = 0, kQueryType = 4, kQueryFill = 8, kQueryReferences = 12,
              kQueryState = 16, kQueryFlags = 20, kQueryFence = 24, kQueryActive = 148, kQuerySlots = 152;
constexpr u8 kAsked = 0x40; // of the flags: Issue ended it once
constexpr u32 kNotAsked = 0x8876086A;

// CreateQuery 821734E8(device, type, slots).
void create_query(Call &c)
{
    c.answer(0);
    if (c.w(1) != kEvent)
        return write_log(LogLevel::error, "render: the game asks for a query of type {}, which it never did before",
                         c.w(1));
    const u32 args[] = {kQueryBytes, 0x64800000u}; // cleared
    const u32 query = u32(c.game.call(bf::device::game::kAllocate, args, 2));
    if (!query)
        return;
    c.guest.store32(query + kQueryDevice, c.at);
    c.guest.store32(query + kQueryType, kEvent);
    c.guest.store32(query + kQueryReferences, 1);
    c.guest.store32(query + kQueryActive, 1);
    c.guest.store32(query + kQuerySlots, c.w(2));
    c.guest.store8(query + kQueryState, 2);
    c.guest.store32(query + kQueryFence, fences().next());
    c.answer(query);
}

// 821735D0(query) and 821735E8(query).
void add_query_reference(PPCContext &ctx, u8 *base)
{
    Guest guest = guest_of(base);
    const u32 at = ctx.r3.u32 + kQueryReferences, count = guest.load32(at) + 1;
    guest.store32(at, count);
    ctx.r3.u64 = count;
}

void release_query(PPCContext &ctx, u8 *base)
{
    Guest guest = guest_of(base);
    const u32 query = ctx.r3.u32, count = guest.load32(query + kQueryReferences) - 1;
    guest.store32(query + kQueryReferences, count);
    if (!count)
    {
        guest.store32(query + kQueryFill, 0x78787878u);
        const u64 args[] = {query, 0x24800000u};
        bf::runtime::FunctionTable::current()->execute(ctx, bf::device::game::kFree, args, 2);
    }
    ctx.r3.u64 = count;
}

// Issue 82173830(query, flags): its point is the next fence.
void issue_query(PPCContext &ctx, u8 *base)
{
    constexpr u32 kEnd = 1, kBegin = 2;
    Guest guest = guest_of(base);
    const u32 query = ctx.r3.u32, flags = ctx.r4.u32;
    if (flags & kBegin)
        guest.store8(query + kQueryState, 2);
    else if (flags & kEnd)
    {
        guest.store32(query + kQueryFence, fences().next());
        guest.store8(query + kQueryFlags, guest.load8(query + kQueryFlags) | kAsked);
    }
    ctx.r3.u64 = 0;
}

// GetData 82173AB8(query, data, size, flags): 1 while it goes on. It never waits.
void query_data(PPCContext &ctx, u8 *base)
{
    Guest guest = guest_of(base);
    const u32 query = ctx.r3.u32, data = ctx.r4.u32;
    if (!(guest.load8(query + kQueryFlags) & kAsked))
    {
        ctx.r3.u64 = kNotAsked;
        return;
    }
    guest.store32(data, 1);
    const u32 fence = guest.load32(query + kQueryFence);
    if (fences().look(fence).state == Fences::State::kNext)
        make_next(guest, fence);
    ctx.r3.u64 = has_passed(fence) ? 0 : 1;
}

} // namespace

// ---- what the hooks call ----

void frame_call(u32 address, PPCContext &ctx, u8 *base)
{
    Call c(ctx, base, ctx.r3.u32);
    switch (address)
    {
    case library::kSwap:
    case library::kSynchronize: return swap(c);
    case library::kPresent: return present(c);
    case library::kInsertFence: return insert_fence(c);
    case library::kInsertCallback: return insert_callback(c);
    case library::kBlockUntilIdle: return wait_for_fence(c.guest, make_fence(c.guest));
    case library::kCreateQuery: return create_query(c);
    case kSetSwapCallback: return set_swap_callback(c);
    default: return;
    }
}

} // namespace bf::app::render

// ---- the hooks ----

#define BF_FRAME_HOOK(address, name)                                                                                   \
    REX_HOOK_RAW(sub_##address) { ::bf::app::render::frame_call(0x##address, ctx, base); }

BF_FRAME_HOOK(82160310, Swap)
BF_FRAME_HOOK(82160848, Synchronize)
BF_FRAME_HOOK(82160850, Present)
BF_FRAME_HOOK(82160FF0, SetSwapCallback)
BF_FRAME_HOOK(82165D60, BlockUntilIdle)
BF_FRAME_HOOK(82165DE0, InsertFence)
BF_FRAME_HOOK(82165EA8, InsertCallback)
BF_FRAME_HOOK(821734E8, CreateQuery)

// The library's own wait for a fence (device, fence, kind, flags): what is left of its code ends an object with it.
REX_HOOK_RAW(sub_821659B0)
{
    bf::device::Guest guest = bf::app::render::guest_of(base);
    bf::app::render::wait_for_fence(guest, ctx.r4.u32);
}
// FlushAndIdle 8216BA78: the chip was to write its caches back and to be idle. Ours has no such caches.
REX_HOOK_RAW(sub_8216BA78) {}
REX_HOOK_RAW(sub_82175EB8) { bf::app::render::lock_resource(ctx, base); }
REX_HOOK_RAW(sub_821735D0) { bf::app::render::add_query_reference(ctx, base); }
REX_HOOK_RAW(sub_821735E8) { bf::app::render::release_query(ctx, base); }
REX_HOOK_RAW(sub_82173830) { bf::app::render::issue_query(ctx, base); }
REX_HOOK_RAW(sub_82173AB8) { bf::app::render::query_data(ctx, base); }
