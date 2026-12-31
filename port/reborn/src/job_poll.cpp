// The game's job scheduler on the host: the look for a job (0x82609000), the wake of its threads (0x826070B8) and
// their sleep (0x826061E0).
//
// THE LOOK
//
// Every thread of the game that has nothing to do, and the main thread while it waits for a frame's work, asks the job
// scheduler for a job. The console's code of that poll was compiled without optimisation: it walks over every slot of
// the pool with each value kept on its stack and one call for each eight bytes it loads, for each job that it runs.
// Measured on Guadalcanal on 22 Dec 2026 (r2d/lead 2a66559e, scripts of local/r2d): 3.4 ms of processor time a frame
// over all threads, and 1.3 of the main thread's 3.9 ms.
//
// Here the search reads the same words on the host. Every step after it is the game's own, in its order and by its own
// functions: the claim (compare and exchange), the job's run, the slot's last state, the scheduler's note.
//
// The game's poll also tries to claim a job that another thread runs already, when there is no other: it cannot, and the
// answer is that there was none. A match on Wake Island did that 11 million times in three minutes (counted on 24 Dec
// 2026), each time with a locked exchange on the word that the other thread is about to write. Here only ready jobs
// count, and slots without one are passed over eight at a time.
//
// Where another thread takes the job first, the game's poll says that there was none. Here it looks again: a thread that
// goes to sleep after a look must know that nothing is left for it.
//
// Reborn's hook of 0x82609000 (frame_rate.cpp) calls this instead of the game's function (patches/0004-job-poll.patch).
// BF_JOB_POLL=game gives the game's own function, to compare. BF_JOB_POLL=turns takes the game's own in every second
// four seconds of the wall clock, so that one run compares both under the same load (local/r2d/turns.py reads it).
//
// THE WAKE AND THE SLEEP
//
// The scheduler has up to six threads of its own ("JobManager1" and so on). Whoever makes a job ready calls the wake
// after it, and so does every look after the job that it ran. The game sets the event of all six then, whether they
// sleep or not and whatever they may run. Counted on Guadalcanal on 24 Dec 2026 (BF_DEV_JOBWAITS): 1,550 times a second
// such a thread found a job after a sleep, and 5,200 times it was woken for nothing. A profile of the same day has the
// events, those looks and the sleeps at 0.6 of 9.1 ms of processor time a frame, 0.16 of the main thread's 1.0.
//
// Here a thread says that it goes to sleep, and the wake looks for the jobs that are ready: each of them wakes one
// thread, one that sleeps and may run it. No job is missed by that:
// - A thread counts the wakes before its last look, says that it sleeps and counts again. The wake counts first and asks
//   for the sleepers then. So the thread sees the new count and looks again, or the wake sees the thread asleep.
// - A thread that was woken and has not looked yet counts as on its way: no second one is woken for the same job.
// - It may take another job than the one it was woken for. So whoever takes a job wakes for those that are left.
// - A thread that is busy looks again before it sleeps, as in the game.
// - On a full PC a woken thread can be left without a processor (docs/r2d/core.md, "The long stops"). In the game one of
//   the other five has the job then. Here a thread that has not come after a tenth of a millisecond no longer counts as
//   on its way: the next wake, and every thread that waits and may not run the job itself, wakes another one for it.
// The sleep has the game's own time limit as well (1 ms, 5 with runtime.job_wait_floor_ms), and the game's own event ends
// it: the scheduler's end sets that one itself.
//
// A look that found nothing also holds until the next wake, a tenth of a millisecond at most: a thread that waits for a
// job's end by looking again and again (0x82396A78 and others) reads the pool only once for each wake then. After a
// sleep it always looks.
//
// BF_JOB_WAKE=game gives the game's own wake and sleep, to compare.
//
// THE SCHEDULER
//
// +0 its functions, +4 the jobs (656 bytes each), +8 a 64 bit word for each job, +16 how many, +1588 the address of a
// byte: finished jobs keep their slot, +1597 a byte: the wake runs the jobs itself. From +32 on its threads, 48 bytes
// each: +4 the scheduler, +8 used, +9 its end is wanted, +32 the priorities that it may run, +44 its event. A job's
// word: bits 61 to 63 the state (0 ready, 1 claimed, 2 being made, 3 finished; every bit set: a free slot), bits 53 to
// 60 the priorities that may NOT run it, below them its order.
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <smmintrin.h>

#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>

#include "renderer/sync/src/timeline.h"

REX_EXTERN(__imp__sub_82609000);
REX_EXTERN(sub_82605C80); // (word, from, to): compare and exchange, 1 when it was from
REX_EXTERN(sub_82606130); // the group of a job
REX_EXTERN(sub_82606138); // whether a job is of a group
REX_EXTERN(sub_82606B28); // enters a group's lock
REX_EXTERN(sub_82606B90); // leaves it
REX_EXTERN(sub_82607280); // tells the group that a job of it is done
REX_EXTERN(sub_82608E60); // runs a job
REX_EXTERN(__imp__sub_826070B8); // the game's wake
REX_EXTERN(__imp__sub_826061E0); // the game's loop of one of the scheduler's threads
REX_EXTERN(sub_827D8FB8); // (event): sets it
REX_EXTERN(sub_827D8600); // (event, milliseconds): waits for it

namespace
{

constexpr u32 kJobSize = 656;
constexpr u32 kJobFunction = 44; // in a job: the function that it is
constexpr u32 kFrame = 240; // the frame of the game's function: those it calls store into it
constexpr u64 kStateBits = u64(7) << 61;
constexpr u64 kClaimed = u64(1) << 61;
constexpr u64 kFinished = u64(3) << 61;
constexpr u64 kFree = ~u64(0);
constexpr int kPriorityShift = 53;

u32 load32(u8 *base, u32 address)
{
    u32 value;
    std::memcpy(&value, bf::runtime::guest_pointer(base, address), sizeof(value));
    return __builtin_bswap32(value);
}

u64 load64(const u8 *at)
{
    u64 value;
    std::memcpy(&value, at, sizeof(value));
    return __builtin_bswap64(value);
}

void store32(u8 *base, u32 address, u32 value)
{
    value = __builtin_bswap32(value);
    std::memcpy(bf::runtime::guest_pointer(base, address), &value, sizeof(value));
}

// A call through the table of the game's functions, as the game code makes it.
void call_address(PPCContext &ctx, u8 *base, u32 address)
{
    const bf::runtime::CodeLayout &layout = bf::runtime::FunctionTable::current()->layout;
    PPCFunc *function = nullptr;
    std::memcpy(&function, base + layout.table_address() + u64(address - layout.code_base) * 2, sizeof(function));
    function(ctx, base);
}

bool exchange(PPCContext &ctx, u8 *base, u32 word, u64 from, u64 to, u32 from_where)
{
    ctx.r3.u64 = word;
    ctx.r4.u64 = from;
    ctx.r5.u64 = to;
    ctx.lr = from_where;
    sub_82605C80(ctx, base);
    return (ctx.r3.u32 & 0xFF) != 0;
}

// Whether one of the eight words from here on is a ready job. A word's state is in the highest bits of its first byte.
bool any_ready(const u8 *words)
{
    const auto two = [words](int i) { return _mm_loadu_si128(reinterpret_cast<const __m128i *>(words) + i); };
    const __m128i smallest = _mm_min_epu8(_mm_min_epu8(two(0), two(1)), _mm_min_epu8(two(2), two(3)));
    const __m128i state = _mm_and_si128(smallest, _mm_set1_epi64x(0xE0));
    return _mm_movemask_epi8(_mm_cmpeq_epi64(state, _mm_setzero_si128())) != 0;
}

// The slot of the ready job whose word is the smallest under the flags, the first of equal ones. -1: none is ready.
// `ready` counts the ready ones, whoever may run them.
i32 pick(const u8 *words, i32 count, u64 not_asked, u32 &ready)
{
    u64 smallest = kFree;
    i32 found = -1;
    ready = 0;
    for (i32 from = 0; from < count; from += 8)
    {
        const i32 end = from + 8 <= count ? from + 8 : count;
        if (end - from == 8 && !any_ready(words + 8 * std::size_t(from)))
            continue;
        for (i32 i = from; i < end; ++i)
        {
            const u64 word = load64(words + 8 * std::size_t(i));
            if ((word & kStateBits) != 0)
                continue;
            ++ready;
            if ((word | not_asked) < smallest)
            {
                smallest = word | not_asked;
                found = i;
            }
        }
    }
    return found;
}

// The scheduler's threads: who sleeps, and who was woken and has not looked yet.
constexpr u32 kFirstThread = 32, kThreadSize = 48; // in the scheduler
constexpr u32 kMostThreads = 32;
constexpr u32 kOwner = 4, kEnd = 9, kMayRun = 32, kEvent = 44; // in a thread's part
constexpr u32 kRunsThemselves = 1597;
constexpr u32 kWakeFrame = 112, kThreadFrame = 96;

struct Threads
{
    alignas(64) std::atomic<u32> wakes{0};     // how often the wake was called
    alignas(64) std::atomic<u64> state{0};     // a bit for each thread: the lower half asleep, the upper half on its way
    alignas(64) std::atomic<u64> woken[kMostThreads] = {}; // when, by the processor's clock
    alignas(64) std::atomic<u32> scheduler{0}; // whose threads they are. 0: nobody's, then the game's own way
    std::mutex mutex;                          // for the two that follow and for a change of the one above
    u32 count = 0;
} g_threads;

constexpr u64 kSoon = 300'000; // 60 to 150 us at 2 to 5 GHz

u64 clock_now() { return __builtin_ia32_rdtsc(); }

bool games_wake()
{
    static const bool games = []
    {
        const char *value = std::getenv("BF_JOB_WAKE");
        return value && std::strcmp(value, "game") == 0;
    }();
    return games;
}

// One more thread of this scheduler. False: it belongs to a second scheduler, which goes the game's own way.
bool join(u32 scheduler)
{
    const std::lock_guard lock(g_threads.mutex);
    if (g_threads.count == 0)
    {
        g_threads.state = 0;
        g_threads.scheduler = scheduler;
    }
    if (g_threads.scheduler != scheduler)
        return false;
    ++g_threads.count;
    return true;
}

// Leaves again, also when the program stops the thread in the middle of its sleep.
struct Membership
{
    u64 bits;
    ~Membership()
    {
        g_threads.state.fetch_and(~bits);
        const std::lock_guard lock(g_threads.mutex);
        if (--g_threads.count == 0)
            g_threads.scheduler = 0;
    }
};

// The pool's ready jobs by what may run them: a bit for each priority.
struct Ready
{
    u8 jobs[256] = {}; // how many of each kind, 255 for more
    u8 kinds[256];     // the kinds there are
    u32 count = 0;     // how many kinds
};

void find_ready(u8 *base, u32 scheduler, Ready &out)
{
    const u8 *words = bf::runtime::guest_pointer(base, load32(base, scheduler + 8));
    const i32 count = i32(load32(base, scheduler + 16));
    for (i32 from = 0; from < count; from += 8)
    {
        const i32 end = from + 8 <= count ? from + 8 : count;
        if (end - from == 8 && !any_ready(words + 8 * std::size_t(from)))
            continue;
        for (i32 i = from; i < end; ++i)
        {
            const u64 word = load64(words + 8 * std::size_t(i));
            if ((word & kStateBits) != 0)
                continue;
            const u8 kind = u8(~(word >> kPriorityShift));
            if (out.jobs[kind] == 0)
                out.kinds[out.count++] = kind;
            out.jobs[kind] += out.jobs[kind] != 255;
        }
    }
}

u32 lowest(u32 bits) { return bits & (0 - bits); }

// The sleeping threads that the ready jobs need: one for each job, but for those that a thread on its way is there for.
// `runs` has what each thread may run.
u32 needed(const Ready &ready, const u8 *runs, u32 asleep, u32 on_the_way)
{
    const u32 all = asleep | on_the_way;
    u32 wake = 0;
    // The jobs that only one of them may run come first, or a job that any may run would take its thread.
    for (const bool only_one : {true, false})
    {
        for (u32 i = 0; i < ready.count; ++i)
        {
            u32 may = 0;
            for (u32 left = all; left != 0; left &= left - 1)
                may |= (runs[std::countr_zero(left)] & ready.kinds[i]) != 0 ? lowest(left) : 0;
            if ((std::popcount(may) == 1) != only_one)
                continue;
            for (u32 jobs = ready.jobs[ready.kinds[i]]; jobs != 0; --jobs)
            {
                if (const u32 coming = lowest(may & on_the_way))
                    on_the_way &= ~coming;
                else if (const u32 sleeping = lowest(may & asleep))
                    asleep &= ~sleeping, wake |= sleeping;
                else
                    break;
            }
        }
    }
    return wake;
}

// Wakes one sleeping thread for each ready job that needs one. The caller has made its jobs ready and counted its wake.
void wake_for_ready(PPCContext &ctx, u8 *base, u32 scheduler)
{
    for (u64 state = g_threads.state.load(); u32(state) != 0;)
    {
        Ready ready;
        find_ready(base, scheduler, ready);
        if (ready.count == 0)
            return;
        const u32 asleep = u32(state);
        u32 on_the_way = u32(state >> 32);
        const u64 now = clock_now();
        u8 runs[kMostThreads];
        for (u32 left = asleep | on_the_way; left != 0; left &= left - 1)
        {
            const u32 index = u32(std::countr_zero(left));
            runs[index] = u8(load32(base, scheduler + kFirstThread + index * kThreadSize + kMayRun));
            if (now - g_threads.woken[index].load(std::memory_order_relaxed) > kSoon)
                on_the_way &= ~lowest(left); // it has no processor
        }
        const u32 wake = needed(ready, runs, asleep, on_the_way);
        if (wake == 0)
            return;
        for (u32 left = wake; left != 0; left &= left - 1)
            g_threads.woken[std::countr_zero(left)].store(now, std::memory_order_relaxed);
        // Another one woke or went to sleep meanwhile: all of it again, with what is so now.
        if (!g_threads.state.compare_exchange_weak(state, (state & ~u64(wake)) | u64(wake) << 32))
            continue;
        for (u32 left = wake; left != 0; left &= left - 1)
        {
            const u32 thread = scheduler + kFirstThread + u32(std::countr_zero(left)) * kThreadSize;
            ctx.r3.u64 = load32(base, thread + kEvent);
            ctx.lr = 0x82607120;
            sub_827D8FB8(ctx, base);
        }
        return;
    }
}

// What a thread knows after a look that found nothing.
struct Nothing
{
    u32 scheduler = 0, flags = 0, wakes = 0; // scheduler 0: nothing
    u64 since = 0;
};
thread_local Nothing t_nothing;

// For a test (renderer/sync/src/timeline.h): looks that found nothing, one right after the other. They are one line, told
// at the next look that is none of them. The main thread's wait for the frame's jobs (sub_823C2430) is a loop of nothing but
// looks, and Reborn lets it sleep a quarter of a millisecond between them (jobwake::Sleep), so there a later one belongs to it too.
struct Looked
{
    u64 from = 0, to = 0;
    bool frame_wait = false;
};
thread_local Looked t_looked;

void tell_looked(bool found, u64 now, u64 caller)
{
    constexpr u32 kFrameWait = 0x823C24C8;
    const bool frame_wait = u32(caller) == kFrameWait;
    Looked &row = t_looked;
    if (!found && row.from && now - row.to < (frame_wait && row.frame_wait ? 20 : 1) * kSoon)
    {
        row.to = now;
        return;
    }
    if (row.to > row.from)
        bf::sync::timeline_add(bf::sync::Moment::kLook, row.from, row.to);
    row = found ? Looked{} : Looked{now, now, frame_wait};
}

bool poll(PPCContext &ctx, u8 *base, u32 scheduler, u32 flags)
{
    const u64 not_asked = u64(~flags & 0xFF) << kPriorityShift;
    const u32 words = load32(base, scheduler + 8);
    u32 word = 0, ready_ones = 0;
    i32 slot = 0;
    u64 ready = 0;
    for (;;)
    {
        slot = pick(bf::runtime::guest_pointer(base, words), i32(load32(base, scheduler + 16)), not_asked, ready_ones);
        if (slot < 0)
            return false;
        word = words + u32(slot) * 8;
        ready = load64(bf::runtime::guest_pointer(base, word));
        if ((ready & kStateBits) != 0)
            continue; // another thread has it since
        if ((~u32(ready >> kPriorityShift) & flags) == 0)
        {
            if (scheduler == g_threads.scheduler.load(std::memory_order_relaxed))
                wake_for_ready(ctx, base, scheduler); // the threads that may run it: they may have no processor
            return false;
        }
        if (exchange(ctx, base, word, ready, ready | kClaimed, 0x82609134))
            break;
    }
    if (ready_ones > 1 && scheduler == g_threads.scheduler.load(std::memory_order_relaxed))
        wake_for_ready(ctx, base, scheduler);

    const u32 job = load32(base, scheduler + 4) + u32(slot) * kJobSize;
    const bool told = bf::sync::timeline_on(); // for a test
    const u32 function = told ? load32(base, job + kJobFunction) : 0;
    const u64 begun = told ? bf::sync::timeline_now() : 0;
    if (told)
        tell_looked(true, begun, 0);
    ctx.r3.u64 = job;
    ctx.lr = 0x82609160;
    sub_82608E60(ctx, base);
    if (told)
        bf::sync::timeline_add(function, begun, bf::sync::timeline_now());

    ctx.r3.u64 = job;
    ctx.lr = 0x82609174;
    sub_82606138(ctx, base);
    if (ctx.r3.u32 & 0xFF)
    {
        ctx.r3.u64 = job;
        ctx.lr = 0x82609188;
        sub_82606130(ctx, base);
        const u32 group = ctx.r3.u32;
        ctx.r3.u64 = group;
        ctx.lr = 0x82609194;
        sub_82606B28(ctx, base);
        exchange(ctx, base, word, ready | kClaimed, ready | kFinished, 0x826091A4);
        ctx.r3.u64 = job;
        ctx.lr = 0x826091B0;
        sub_82607280(ctx, base);
        ctx.r3.u64 = group;
        ctx.lr = 0x826091B8;
        sub_82606B90(ctx, base);
    }
    else if (*bf::runtime::guest_pointer(base, load32(base, scheduler + 1588)) != 0)
        exchange(ctx, base, word, ready | kClaimed, ready | kFinished, 0x826091E0);
    else
        exchange(ctx, base, word, ready | kClaimed, kFree, 0x826091F8);

    ctx.r3.u64 = scheduler;
    ctx.lr = 0x82609214;
    call_address(ctx, base, load32(base, load32(base, scheduler) + 32));
    return true;
}

} // namespace

REX_EXTERN(bf_job_poll)
{
    enum class Whose
    {
        ours,
        games,
        turns
    };
    static const Whose whose = []
    {
        const char *value = std::getenv("BF_JOB_POLL");
        if (value && std::strcmp(value, "game") == 0)
            return Whose::games;
        return value && std::strcmp(value, "turns") == 0 ? Whose::turns : Whose::ours;
    }();
    if (whose != Whose::ours)
    {
        using namespace std::chrono;
        const bool games_turn = (duration_cast<seconds>(system_clock::now().time_since_epoch()).count() / 4) & 1;
        if (whose == Whose::games || games_turn)
        {
            __imp__sub_82609000(ctx, base);
            return;
        }
    }
    const u32 scheduler = ctx.r3.u32;
    const u32 flags = ctx.r4.u32 & 0xFF;
    // Read before the look: what becomes ready after it is counted after it.
    const u32 wakes = g_threads.wakes.load();
    const u64 now = clock_now();
    if (t_nothing.scheduler == scheduler && t_nothing.wakes == wakes && t_nothing.flags == flags &&
        now - t_nothing.since < kSoon)
    {
        if (bf::sync::timeline_on())
            tell_looked(false, now, ctx.lr);
        _mm_pause();
        ctx.r3.u64 = 0;
        return;
    }
    const u64 back = ctx.lr;
    store32(base, ctx.r1.u32 - 8, u32(back));
    store32(base, ctx.r1.u32 - kFrame, ctx.r1.u32);
    ctx.r1.u32 -= kFrame;
    const bool ran = poll(ctx, base, scheduler, flags);
    ctx.r1.s64 = ctx.r1.s64 + kFrame;
    ctx.lr = back;
    ctx.r3.u64 = ran ? 1 : 0;
    if (!ran && bf::sync::timeline_on())
        tell_looked(false, clock_now(), back);
    const bool holds = !ran && scheduler == g_threads.scheduler.load(std::memory_order_relaxed);
    t_nothing = {holds ? scheduler : 0, flags, wakes, now};
}

// (scheduler): a job may be ready.
REX_HOOK_RAW(sub_826070B8)
{
    const u32 scheduler = ctx.r3.u32;
    g_threads.wakes.fetch_add(1); // after the job's word, before the question who sleeps
    if (bf::sync::timeline_on())
        bf::sync::timeline_add(bf::sync::Moment::kReady, bf::sync::timeline_now(), 0);
    if (scheduler != g_threads.scheduler.load() || *bf::runtime::guest_pointer(base, scheduler + kRunsThemselves) != 0)
    {
        __imp__sub_826070B8(ctx, base);
        return;
    }
    const u64 back = ctx.lr;
    store32(base, ctx.r1.u32 - 8, u32(back));
    store32(base, ctx.r1.u32 - kWakeFrame, ctx.r1.u32);
    ctx.r1.u32 -= kWakeFrame;
    wake_for_ready(ctx, base, scheduler);
    ctx.r1.s64 = ctx.r1.s64 + kWakeFrame;
    ctx.lr = back;
}

// (thread): one of the scheduler's threads, from its beginning to its end.
REX_HOOK_RAW(sub_826061E0)
{
    const u32 thread = ctx.r3.u32, scheduler = load32(base, thread + kOwner);
    const u32 index = (thread - scheduler - kFirstThread) / kThreadSize;
    if (games_wake() || index >= kMostThreads || !join(scheduler))
    {
        __imp__sub_826061E0(ctx, base);
        return;
    }
    const u64 back = ctx.lr;
    store32(base, ctx.r1.u32 - 8, u32(back));
    store32(base, ctx.r1.u32 - kThreadFrame, ctx.r1.u32);
    ctx.r1.u32 -= kThreadFrame;
    const u64 asleep = u64(1) << index, on_the_way = asleep << 32;
    const Membership member{asleep | on_the_way};
    const auto end_wanted = [end = static_cast<const volatile u8 *>(bf::runtime::guest_pointer(base, thread + kEnd))]
    { return *end != 0; };
    while (!end_wanted())
    {
        const u32 wakes = g_threads.wakes.load();
        ctx.r3.u64 = scheduler;
        ctx.r4.u64 = load32(base, thread + kMayRun);
        ctx.lr = 0x82606218;
        call_address(ctx, base, load32(base, load32(base, scheduler) + 104));
        if ((ctx.r3.u32 & 0xFF) != 0)
            continue;
        ctx.r3.u64 = scheduler;
        ctx.lr = 0x82606238;
        call_address(ctx, base, load32(base, load32(base, scheduler) + 108));
        const u32 most = ctx.r3.u32; // milliseconds
        g_threads.state.fetch_or(asleep);
        if (g_threads.wakes.load() == wakes)
        {
            ctx.r3.u64 = load32(base, thread + kEvent);
            ctx.r4.u64 = most;
            ctx.lr = 0x82606244;
            sub_827D8600(ctx, base);
        }
        g_threads.state.fetch_and(~(asleep | on_the_way)); // before the next look, so that this look sees all of it
    }
    ctx.r1.s64 = ctx.r1.s64 + kThreadFrame;
    ctx.lr = back;
    ctx.r3.u64 = 0;
}
