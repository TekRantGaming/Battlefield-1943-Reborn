// Where a frame's time goes (bind_render_times.h).
//
// Each long frame's record also goes to Reborn's black box (native_x_renderer's FrameDiagnostics), which writes the
// last seconds before a slow frame to the log and names the most likely cause.
#include "bind_render_times.h"
#include "bind_render_watch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <utility>
#include <vector>

#include <bf/runtime/log.h>

#include "bind_render.h"
#include "bind_render_begin.h"
#include "bind_render_feel.h"
#include "bind_render_load.h"
#include "renderer/backend/calls.h"
#include "renderer/backend/vk.h"
#include "renderer/draw/src/session.h"
#include "renderer/features/api/api.h"
#include "renderer/features/api/gpu_sections.h"
#include "renderer/features/present/src/frame_times.h"

#if defined(_WIN32)
#include <windows.h>

#include <psapi.h>
#else
#include <ctime>
#endif

namespace bf::app::render
{
namespace
{

namespace api = bf::render::api;
namespace backend = bf::render::backend;
namespace draw = bf::render::draw;
namespace present = bf::render::present;
using Clock = std::chrono::steady_clock;

constexpr double kLongest = 60.0;       // a longer frame is told
constexpr double kSmallest = 0.5;       // a shorter part of it is not
constexpr std::uint32_t kLinesAMinute = 30;
constexpr std::uint32_t kKept = 16;     // our thread is never so many frames behind

const char *const kOurNames[kParts] = {
    "draws", "clears", "resolves", "effects", "putting the picture together", "waiting for the window's thread",
    "waiting for the game's calls", "waiting for room in the stream", "waiting for itself", "the frame limit",
    "waiting for the session's lock", "waiting for the graphics card", "waiting for texels read back",
    "waiting for the last picture to be shown", "the swap chain's next picture", "the driver's present", "submits",
    "making pipelines and shaders", "making memory, buffers and images", "waiting to begin a frame"};
const char *const kGameNames[kParts] = {
    "the game's code", "clears", "resolves", "effects", "putting the picture together",
    "waiting for the window's thread", "waiting for calls", "waiting for room in the stream",
    "waiting for our thread", "held by the frame limit", "waiting for the session's lock",
    "waiting for the graphics card", "waiting for texels read back", "waiting for the last picture to be shown",
    "the swap chain's next picture", "the driver's present", "submits", "making pipelines and shaders",
    "making memory, buffers and images", "waiting to begin its next frame"};

// The thread that shows the pictures has nothing else to do.
const char *const *show_names()
{
    static const std::array<const char *, kParts> names = [] {
        std::array<const char *, kParts> out;
        std::copy(std::begin(kOurNames), std::end(kOurNames), out.begin());
        out[u32(Phase::kRest)] = "waiting for a picture";
        return out;
    }();
    return names.data();
}

// ---- the clocks ----

// Milliseconds of a tick, found over the whole run. 0 while that is too short to tell.
double tick_ms()
{
    static const Clock::time_point began = Clock::now();
    static const u64 first = ticks_now();
    const u64 ticks = ticks_now() - first;
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - began).count();
    return ticks && ms > 50.0 ? ms / double(ticks) : 0.0;
}

// The processor time of this thread, and its difference in milliseconds. Windows counts it in the ticks of rdtsc.
u64 ran_now()
{
#if defined(_WIN32)
    ULONG64 cycles = 0;
    return QueryThreadCycleTime(GetCurrentThread(), &cycles) ? cycles : 0;
#else
    timespec at{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &at);
    return u64(at.tv_sec) * 1'000'000'000 + u64(at.tv_nsec);
#endif
}

double ran_ms(u64 ran, double of_a_tick)
{
#if defined(_WIN32)
    return double(ran) * of_a_tick;
#else
    (void)of_a_tick;
    return double(ran) * 1e-6;
#endif
}

// Page faults of the process so far: many in a long frame mean memory that was new or paged out.
u32 page_faults()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counts{};
    return K32GetProcessMemoryInfo(GetCurrentProcess(), &counts, sizeof(counts)) ? counts.PageFaultCount : 0;
#else
    return 0;
#endif
}

// ---- the frames ----

struct Record
{
    u64 number = 0;    // of the swap that ended it
    bool known = false; // the thread was timed over the whole frame
    double ms = 0.0, ran = 0.0; // how long it took, and for how long of it the thread had a processor
    double parts[kParts] = {};
    u32 times[kParts] = {};
    Load load;              // of the PC, in a long frame only
    // Of the game's thread: what the game's threads did, and which of them this one is.
    GameThreads threads = {};
    u32 swaps = kGameThreads;
};

// The frame of the calling thread that ends here. The next begins.
Record end_frame(Watched who, u64 number)
{
    struct Began
    {
        u64 number = 0, ticks = 0, ran = 0;
    };
    static thread_local Began began;
    PhaseClock &clock = t_phases;
    const u64 now = ticks_now(), ran = ran_now();
    const double ms = tick_ms();
    Record out;
    out.number = number;
    if (clock.on && began.number + 1 == number && ms > 0.0)
    {
        clock.ticks[u32(clock.now)] += now - clock.since;
        bf::sync::timeline_add(bf::sync::Moment::kPart + u32(clock.now), clock.since, now);
        out.known = true;
        out.ms = double(now - began.ticks) * ms;
        out.ran = ran_ms(ran - began.ran, ms);
        for (u32 i = 0; i < kParts; ++i)
        {
            out.parts[i] = double(clock.ticks[i]) * ms;
            out.times[i] = clock.times[i];
        }
    }
    std::fill(std::begin(clock.ticks), std::end(clock.ticks), 0);
    std::fill(std::begin(clock.times), std::end(clock.times), 0);
    clock.on = true;
    clock.since = now;
    began = {number, now, ran};
    watch_frame(who, number, &clock);
    return out;
}

struct Sum
{
    u64 frames = 0;
    double ms = 0.0, ran = 0.0, parts[kParts] = {};
    void add(const Record &record)
    {
        if (!record.known)
            return;
        ++frames;
        ms += record.ms;
        ran += record.ran;
        for (u32 i = 0; i < kParts; ++i)
            parts[i] += record.parts[i];
    }
};

// What the session did, counted since its start.
struct Work
{
    u64 draws = 0, drawn = 0, compiling = 0, waits = 0, loads = 0, load_bytes = 0;
    double waited_ms = 0.0, load_ms = 0.0;
};

std::mutex g_mutex; // over the six below
Record g_game[kKept], g_show[kKept];
Sum g_game_sum, g_our_sum, g_show_sum, g_card_sum;
// Of our thread's last frame, and only for it: how long, and how much of that was a wait for the limit or the screen, ms.
struct Held
{
    double ms = 0.0, limit = 0.0, screen = 0.0;
} g_held;

// Our thread's.
Work g_work, g_work_before;
u32 g_faults = 0;
u64 g_card_frame = 0;
double g_card_ms = 0.0;

double part_of(const Record &record, Phase part) { return record.parts[u32(part)]; }

// The waits of the game's thread that Reborn's code makes and counts: in the loop of the library's fences, and for the
// frame limit. No part of ours has them, so they come out of the rest. But Reborn counts our wait in front of a frame as one
// of its limit's, and that has a part of its own. Under g_mutex.
void take_game_waits(Record &record)
{
    static u64 before[2] = {};
    const auto waits = reborn_render().game_waits;
    if (!waits)
        return;
    u64 now[2] = {};
    waits(&now[0], &now[1]);
    const Phase to[2] = {Phase::kPlayed, Phase::kLimit};
    for (u32 i = 0; i < 2; ++i)
    {
        const u64 last = std::exchange(before[i], now[i]);
        const double counted = double(now[i] >= last ? now[i] - last : now[i]) * 1e-3; // a line of its log starts it again
        const double ms = counted - (to[i] == Phase::kLimit ? record.parts[u32(Phase::kBegins)] : 0.0);
        double &rest = record.parts[u32(Phase::kRest)], &part = record.parts[u32(to[i])];
        const double more = std::min(rest, std::max(0.0, ms - part));
        rest -= more;
        part += more;
    }
}

std::string number_text(double ms)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", ms);
    return text;
}

// "12.3 ms (it ran 4.5): draws 8.0, submits 2.0". `inside` stands behind the first part of all, the rest.
std::string parts_text(double ms, double ran, const double (&parts)[kParts], const char *const *names, double smallest,
                       const std::string &inside)
{
    std::string out = number_text(ms) + " ms (it ran " + number_text(ran) + ")";
    std::vector<std::pair<double, u32>> order;
    for (u32 i = 0; i < kParts; ++i)
        if (parts[i] >= smallest)
            order.push_back({parts[i], i});
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    const char *between = ": ";
    for (const auto &[time, i] : order)
    {
        out += between + std::string(names[i]) + " " + number_text(time) + (i == u32(Phase::kRest) ? inside : "");
        between = ", ";
    }
    return out;
}

double long_frame()
{
    static const double told = [] {
        const char *value = std::getenv("BF_RENDER_LONG_FRAME");
        return value && *value ? std::atof(value) : -1.0;
    }();
    if (told >= 0.0)
        return told;
    const auto wanted = reborn_render().hitch_ms;
    const double ms = wanted ? wanted() : 0.0;
    return ms > 0.0 ? std::min(ms, kLongest) : kLongest;
}

bool is_long(const Record &record)
{
    const double limit = long_frame();
    return record.known && limit > 0.0 && record.ms > limit;
}

// What a test sees of every frame (BF_RENDER_FRAME_TIMES, scripts/r2d/times_pipe.py): the test made this memory with room
// for `room` frames and writes its file from it. Reborn's own way (BF_FRAME_TIMES) writes that file on the game's thread
// every 5 seconds. On a PC that other programs fill the whole game stood for such a write, 5.7 s once on the disk and
// 1.25 s in a pipe. Nothing here calls Windows while the game plays.
struct SharedTimes
{
    std::atomic<u64> count;
    u64 room;
    float ms[1];
};
SharedTimes *g_shared = nullptr;

void share_frame()
{
    static Clock::time_point last{};
    const Clock::time_point now = Clock::now(), before = std::exchange(last, now);
    const u64 at = g_shared->count.load(std::memory_order_relaxed);
    if (!before.time_since_epoch().count() || at >= g_shared->room)
        return;
    g_shared->ms[at] = std::chrono::duration<float, std::milli>(now - before).count();
    g_shared->count.store(at + 1, std::memory_order_release);
}

// Whether another line of a long frame may be written now. `untold`: how many were not since the last one.
bool may_tell(u32 &untold)
{
    static Clock::time_point minute{};
    static u32 lines = 0, left_out = 0;
    if (Clock::now() - minute > std::chrono::minutes(1))
    {
        minute = Clock::now();
        lines = 0;
    }
    if (++lines > kLinesAMinute)
    {
        ++left_out;
        return false;
    }
    untold = std::exchange(left_out, 0);
    return true;
}

// `show`: the frame before on the thread that shows the pictures.
void tell_long(const Record &ours, const Record &game, const Record &show, const Work &work, u32 faults)
{
    u32 untold = 0;
    if (!may_tell(untold))
        return;
    std::string text = "[render] hitch: frame " + std::to_string(ours.number) + ": ";
    const std::string waited =
        work.waited_ms >= kSmallest ? " (of it waiting for pipelines " + number_text(work.waited_ms) + ")" : "";
    if (ours.known)
        text += "our thread " + parts_text(ours.ms, ours.ran, ours.parts, kOurNames, kSmallest, waited) + "; ";
    if (show.known && ours.known && part_of(ours, Phase::kShown) >= kSmallest)
        text += "the picture before it " + parts_text(show.ms, show.ran, show.parts, show_names(), kSmallest, "") + "; ";
    if (game.known)
    {
        text += "the game's thread " + parts_text(game.ms, game.ran, game.parts, kGameNames, kSmallest, "") + "; ";
        if (const std::string threads = game_threads_text(game.threads, game.ms, game.swaps, part_of(game, Phase::kRest)); !threads.empty())
            text += "the game's threads: " + threads + "; ";
    }
    if (const std::string load = load_text(game.load.ms > 0.0 ? game.load : ours.load); !load.empty())
        text += load + "; ";
    text += std::to_string(work.draws) + " draws, " + std::to_string(work.loads) + " textures read (" +
            std::to_string(work.load_bytes >> 10) + " KB, " + number_text(work.load_ms) + " ms), " +
            std::to_string(ours.times[u32(Phase::kMake)]) +
            " pipelines and shaders made on our thread, " + std::to_string(ours.times[u32(Phase::kMemory)]) +
            " calls for memory, buffers and images, " + std::to_string(faults) + " page faults";
    if (api::VideoMemory memory; api::QueryVideoMemory(&memory) && memory.budget)
        text += ", " + std::to_string(memory.used >> 20) + " of " + std::to_string(memory.budget >> 20) +
                " MB of the card's memory";
    if (untold)
        text += "; " + std::to_string(untold) + " long frames before it were not told";
    bf::runtime::log_message(bf::runtime::LogLevel::info, "{}", {std::string_view(text)});
}

// Frames that the game has ended and that are not shown yet.
u32 frames_behind(u64 number)
{
    const u64 issued = swaps_issued();
    return u32(issued > number ? issued - number : 0);
}

// The game's thread waiting for ours.
double game_waited(const Record &game)
{
    return game.known ? part_of(game, Phase::kRoom) + part_of(game, Phase::kPlayed) : 0.0;
}

// Our thread's own work in a frame: without all that it waited for. Reborn's pacing holds the game's frames to it and to the
// card's time (bf_gpu_pacing_busy, on by default on Linux). With a wait in either the hold would measure itself.
double own_work(const Record &ours)
{
    double ms = ours.ms;
    for (const Phase wait : {Phase::kStream, Phase::kOverlay, Phase::kLock, Phase::kCard, Phase::kReadBack, Phase::kShown})
        ms -= part_of(ours, wait);
    return ms;
}

// The record that Reborn's black box keeps of each frame (native_x_renderer.h, FrameDiagnostics).
void deliver(const Record &ours, const Record &game, const Work &work)
{
    const api::FrameDiagnosticsFn to = api::frame_diagnostics_fn();
    if (!to || !ours.known)
        return;
    const double card = part_of(ours, Phase::kCard) + part_of(ours, Phase::kReadBack);
    const double swap_chain = part_of(ours, Phase::kPicture) + part_of(ours, Phase::kPresent);
    const double draws = part_of(ours, Phase::kRest) + part_of(ours, Phase::kMake) + part_of(ours, Phase::kMemory) +
                         part_of(ours, Phase::kSubmit);
    api::FrameDiagnostics f;
    f.frame = ours.number;
    f.interval_ms = float(ours.ms);
    f.gpu_wait_ms = float(card);
    f.renderer_ms = float(own_work(ours));
    f.swap_ms = float(swap_chain);
    f.submit_ms = float(part_of(ours, Phase::kSubmit));
    f.draws = u32(work.draws);
    f.drawn = u32(work.drawn);
    f.skipped_compiling = u32(work.compiling);
    f.waited_draws = u32(work.waits);
    f.waited_ms = float(work.waited_ms);
    f.pipelines = ours.times[u32(Phase::kMake)];
    f.pipelines_ms = float(part_of(ours, Phase::kMake));
    f.texture_loads = u32(work.loads);
    f.texture_load_kb = u32(work.load_bytes >> 10);
    f.texture_load_ms = float(work.load_ms);
    f.game_waited_ms = float(game_waited(game));
    f.frames_behind = std::uint16_t(std::min<u32>(frames_behind(ours.number), 65535));
    f.draws_ms = float(draws);
    f.resolves_ms = float(part_of(ours, Phase::kResolves) + part_of(ours, Phase::kClears));
    f.effects_ms = float(part_of(ours, Phase::kEffects));
    f.present_ms = float(part_of(ours, Phase::kShow) + swap_chain);
    f.thread_cpu_ms = float(ours.ran);
    f.slice_ms[api::kSliceDraws] = float(draws);
    f.slice_ms[api::kSliceClears] = float(part_of(ours, Phase::kClears));
    f.slice_ms[api::kSliceResolves] = float(part_of(ours, Phase::kResolves) + part_of(ours, Phase::kEffects));
    f.slice_ms[api::kSlicePresents] = f.present_ms;
    f.idle_ms = float(part_of(ours, Phase::kStream));
    f.wall_ms = float(ours.ms);
    to(f);
}

// What the features may ask for (features/present/src/frame_times.h).
void keep(const Record &ours, const Record &game, const Record &show, const Work &work)
{
    if (!ours.known)
        return;
    present::FrameTimes times;
    times.frame = ours.number;
    times.interval = ours.ms;
    times.game_wait = part_of(ours, Phase::kStream);
    times.card_wait = part_of(ours, Phase::kCard) + part_of(ours, Phase::kReadBack);
    times.picture = part_of(ours, Phase::kPicture) + part_of(show, Phase::kPicture);
    times.present = part_of(ours, Phase::kPresent) + part_of(show, Phase::kPresent);
    times.submit = part_of(ours, Phase::kSubmit);
    times.clears = part_of(ours, Phase::kClears);
    times.resolves = part_of(ours, Phase::kResolves);
    times.effects = part_of(ours, Phase::kEffects);
    times.show = part_of(ours, Phase::kShow);
    times.overlay = part_of(ours, Phase::kOverlay);
    times.memory = part_of(ours, Phase::kMemory);
    times.pipelines_ms = part_of(ours, Phase::kMake);
    times.pipeline_waits_ms = work.waited_ms;
    times.renderer = own_work(ours);
    times.ran = ours.ran;
    times.room = game_waited(game);
    times.behind = frames_behind(ours.number);
    times.draws = u32(work.draws);
    times.drawn = u32(work.drawn);
    times.pipelines = ours.times[u32(Phase::kMake)];
    times.textures = u32(work.loads);
    times.texture_kb = u32(work.load_bytes >> 10);
    times.textures_ms = work.load_ms;
    times.card_frame = g_card_frame;
    times.card = g_card_ms;
    present::set_last_frame(times);
}

// ---- the driver's calls ----

template <Phase part, auto Member> struct Timed;
template <Phase part, class Result, class... Arguments,
          Result(VKAPI_PTR *backend::Functions::*Member)(Arguments...)>
struct Timed<part, Member>
{
    static inline Result(VKAPI_PTR *original)(Arguments...) = nullptr;
    static Result VKAPI_PTR call(Arguments... arguments)
    {
        InPhase in(part);
        return original(arguments...);
    }
    static void put(backend::Functions &functions)
    {
        if (!(functions.*Member) || functions.*Member == &call)
            return;
        original = functions.*Member;
        functions.*Member = &call;
    }
};

// ---- what stands inside the draws ----

// BF_RENDER_LONG_CALLS=<ms>, for a measurement. "draws" is the time of our thread that no other part has, so a wait in
// it has no name. With this every function of the driver is timed, and what stands longer is told: a call by its name,
// or our own code by the two calls around it. A wait that is always in the same place is a lock; one that is now here
// and now there was a processor that was missing. It costs our thread a little at every call, so a player has it off.
double g_long_call_ms = 0.0;

struct LastCall
{
    u64 rest = 0; // the frame's ticks in no other part when it ended
    const char *name = nullptr;
};
thread_local LastCall t_last_call;

u64 rest_ticks(u64 at)
{
    const PhaseClock &clock = t_phases;
    return clock.ticks[u32(Phase::kRest)] + (clock.now == Phase::kRest ? at - clock.since : 0);
}

// `after`: null for a call, else the call in front of the code that stood.
void tell_standing(u64 ticks, const char *after, const char *name)
{
    static std::atomic<u32> told{0};
    const double ms = double(ticks) * tick_ms();
    if (ms < g_long_call_ms || told.fetch_add(1) >= 300)
        return;
    const std::string took = number_text(ms);
    if (after)
        bf::runtime::log_message(bf::runtime::LogLevel::info,
                                 "[render] standing: {} ms in our own code, between {} and {}",
                                 {std::string_view(took), std::string_view(after), std::string_view(name)});
    else
        bf::runtime::log_message(bf::runtime::LogLevel::info, "[render] standing: {} ms in the driver's {}",
                                 {std::string_view(took), std::string_view(name)});
}

// Far below any limit asked for: no conversion for the calls that are short.
constexpr u64 kSurelyShort = 1'000'000;

template <auto Member> struct Named;
template <class Result, class... Arguments, Result(VKAPI_PTR *backend::Functions::*Member)(Arguments...)>
struct Named<Member>
{
    static inline Result(VKAPI_PTR *original)(Arguments...) = nullptr;
    static inline const char *name = nullptr;
    struct Stands
    {
        const u64 begun = ticks_now();
        Stands()
        {
            const LastCall &last = t_last_call;
            const u64 rest = rest_ticks(begun);
            if (last.name && t_phases.on && rest > last.rest + kSurelyShort)
                tell_standing(rest - last.rest, last.name, name);
        }
        ~Stands()
        {
            const u64 ended = ticks_now();
            // The waits for the card and for the window have parts of their own, and a thread that makes pipelines (it
            // has no frames, so no parts) may take its time. The one that only makes the driver's calls may not.
            const Phase in = t_phases.now;
            if (ended - begun > kSurelyShort &&
                (backend::CallThread::here() ||
                 (t_phases.on && in != Phase::kCard && in != Phase::kPresent && in != Phase::kPicture)))
                tell_standing(ended - begun, nullptr, name);
            t_last_call = {rest_ticks(ticks_now()), name};
        }
    };
    static Result VKAPI_PTR call(Arguments... arguments)
    {
        const Stands stands;
        return original(arguments...);
    }
    static void put(backend::Functions &functions, const char *called)
    {
        if (!(functions.*Member) || functions.*Member == &call)
            return;
        name = called;
        original = functions.*Member;
        functions.*Member = &call;
    }
};

void name_driver(backend::Functions &functions)
{
#define BF_VK_GLOBAL(function)
#define BF_VK_INSTANCE(function)
#define BF_VK_INSTANCE_OPTIONAL(function)
#define BF_VK_DEVICE(function) Named<&backend::Functions::function>::put(functions, #function);
#define BF_VK_DEVICE_OPTIONAL(function) BF_VK_DEVICE(function)
#define BF_VK_DEVICE_ALIAS(function, alias, minor) BF_VK_DEVICE(function)
#include "renderer/backend/functions.inc"
}

} // namespace

void time_driver(backend::Functions &functions)
{
    tick_ms(); // its count begins
    if (const char *const wanted = std::getenv("BF_RENDER_LONG_CALLS"))
        g_long_call_ms = std::strtod(wanted, nullptr);
    if (g_long_call_ms > 0.0)
        name_driver(functions); // under the parts' own, which say in which part a call is
#define BF_TIMED(phase, name) Timed<Phase::phase, &backend::Functions::name>::put(functions)
    BF_TIMED(kSubmit, vkQueueSubmit);
    BF_TIMED(kSubmit, vkQueueSubmit2);
    BF_TIMED(kPresent, vkQueuePresentKHR);
    BF_TIMED(kPicture, vkAcquireNextImageKHR);
    BF_TIMED(kPicture, vkCreateSwapchainKHR);
    BF_TIMED(kPicture, vkDestroySwapchainKHR);
    BF_TIMED(kCard, vkWaitSemaphores);
    BF_TIMED(kCard, vkWaitForFences);
    BF_TIMED(kCard, vkQueueWaitIdle);
    BF_TIMED(kCard, vkDeviceWaitIdle);
    BF_TIMED(kMake, vkCreateGraphicsPipelines);
    BF_TIMED(kMake, vkCreateComputePipelines);
    BF_TIMED(kMake, vkCreateShaderModule);
    BF_TIMED(kMake, vkCreatePipelineLayout);
    BF_TIMED(kMemory, vkAllocateMemory);
    BF_TIMED(kMemory, vkFreeMemory);
    BF_TIMED(kMemory, vkMapMemory);
    BF_TIMED(kMemory, vkCreateBuffer);
    BF_TIMED(kMemory, vkDestroyBuffer);
    BF_TIMED(kMemory, vkBindBufferMemory);
    BF_TIMED(kMemory, vkCreateImage);
    BF_TIMED(kMemory, vkDestroyImage);
    BF_TIMED(kMemory, vkBindImageMemory);
    BF_TIMED(kMemory, vkCreateImageView);
    BF_TIMED(kMemory, vkCreateDescriptorPool);
#undef BF_TIMED
}

void share_frame_times()
{
#if defined(_WIN32)
    const char *const name = std::getenv("BF_RENDER_FRAME_TIMES");
    const HANDLE memory = name && *name && !g_shared ? OpenFileMappingA(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name) : nullptr;
    if (!memory)
        return;
    g_shared = static_cast<SharedTimes *>(MapViewOfFile(memory, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0));
    CloseHandle(memory);
    if (!g_shared)
        return;
    // Each page once now, so that none is brought in while the game plays.
    for (u64 i = 0; i < g_shared->room; i += 1024)
        static_cast<volatile float *>(g_shared->ms)[i] = 0.0f;
    _putenv_s("BF_FRAME_TIMES", "");
#endif
}

void game_frame_ended(u64 number)
{
    if (g_shared)
        share_frame();
    Record record = end_frame(Watched::kGame, number);
    record.threads = game_threads();
    record.swaps = game_thread_number();
    if (is_long(record))
        record.load = load_since(record.ms);
    api::note_frame_captured();
    std::lock_guard<std::mutex> hold(g_mutex);
    take_game_waits(record); // the limit's wait and the one for our thread are no part of the game's code from here on
    if (record.known)
        feel_unserved(number, without_processor(record.threads, record.ms, record.swaps, part_of(record, Phase::kRest)));
    g_game[number % kKept] = record;
    g_game_sum.add(record);
}

void frame_work_locked(const draw::HostSession &session)
{
    const draw::HostSession::Stats &s = session.stats();
    const draw::HostDraws::Stats &d = session.draws().stats();
    const draw::HostTextures::Stats &t = session.textures().stats();
    g_work.draws = s.draws;
    g_work.drawn = s.results[u32(draw::DrawResult::kDrawn)] + s.results[u32(draw::DrawResult::kUploads)];
    g_work.compiling = s.results[u32(draw::DrawResult::kCompiling)];
    g_work.waits = d.waits;
    g_work.waited_ms = d.waited_ms;
    g_work.loads = t.loads;
    g_work.load_bytes = t.loaded_bytes;
    g_work.load_ms = t.load_ms;
}

void our_frame_ended(u64 number)
{
    Record ours = end_frame(Watched::kOurs, number);
    if (is_long(ours))
        ours.load = load_since(ours.ms);
    Work work;
    work.draws = g_work.draws - g_work_before.draws;
    work.drawn = g_work.drawn - g_work_before.drawn;
    work.compiling = g_work.compiling - g_work_before.compiling;
    work.waits = g_work.waits - g_work_before.waits;
    work.waited_ms = g_work.waited_ms - g_work_before.waited_ms;
    work.loads = g_work.loads - g_work_before.loads;
    work.load_bytes = g_work.load_bytes - g_work_before.load_bytes;
    work.load_ms = g_work.load_ms - g_work_before.load_ms;
    g_work_before = g_work;
    const u32 faults = page_faults(), faulted = faults - std::exchange(g_faults, faults);
    Record game, show;
    {
        std::lock_guard<std::mutex> hold(g_mutex);
        g_our_sum.add(ours);
        if (g_game[number % kKept].number == number)
            game = g_game[number % kKept];
        if (g_show[(number - 1) % kKept].number == number - 1)
            show = g_show[(number - 1) % kKept];
    }
    if (ours.known)
    {
        api::note_renderer_frame(own_work(ours));
        const double drew = own_work(ours) - part_of(ours, Phase::kPicture) - part_of(ours, Phase::kPresent);
        begin_ours(drew);
        feel_ours(number, drew);
    }
    g_held.ms = ours.known ? ours.ms : 0.0;
    g_held.limit = game.known ? part_of(game, Phase::kLimit) : 0.0;
    g_held.screen = part_of(ours, Phase::kShown) + part_of(ours, Phase::kPicture) + part_of(ours, Phase::kPresent) +
                    (game.known ? part_of(game, Phase::kBegins) : 0.0);
    keep(ours, game, show, work);
    deliver(ours, game, work);
    if (is_long(ours) || is_long(game))
        tell_long(ours, game, show, work, faulted);
}

double frame_was_held(bool vsync)
{
    return g_held.ms > 0.0 ? std::min((g_held.limit + (vsync ? g_held.screen : 0.0)) / g_held.ms, 1.0) : 0.0;
}

void show_frame_ended(u64 number)
{
    const Record record = end_frame(Watched::kShow, number);
    std::lock_guard<std::mutex> hold(g_mutex);
    g_show[number % kKept] = record;
    g_show_sum.add(record);
}

void card_frame_ended(u64 number, double ms)
{
    g_card_frame = number;
    g_card_ms = ms;
    api::note_gpu_frame(ms);
    bf::render::features::GpuSections::whole_frame(number, ms);
    {
        std::lock_guard<std::mutex> hold(g_mutex);
        ++g_card_sum.frames;
        g_card_sum.ms += ms;
    }
    const double limit = long_frame();
    u32 untold = 0;
    if (limit > 0.0 && ms > limit && may_tell(untold))
        bf::runtime::log_message(bf::runtime::LogLevel::info,
                                 "[render] hitch: frame {}: the graphics card worked {} ms on it",
                                 {number, std::string_view(number_text(ms))});
}

const char *phase_name(Watched who, u32 phase)
{
    if (who == Watched::kTick)
        return phase ? "in a tick" : "between two ticks";
    const char *const *names = who == Watched::kOurs ? kOurNames : who == Watched::kGame ? kGameNames : show_names();
    return phase < kParts ? names[phase] : "?";
}

std::string average_frame()
{
    Sum ours, game, show, card;
    {
        std::lock_guard<std::mutex> hold(g_mutex);
        ours = std::exchange(g_our_sum, Sum());
        game = std::exchange(g_game_sum, Sum());
        show = std::exchange(g_show_sum, Sum());
        card = std::exchange(g_card_sum, Sum());
    }
    std::string out;
    const auto add = [&](const char *whose, const Sum &sum, const char *const *names) {
        if (!sum.frames)
            return;
        double parts[kParts];
        for (u32 i = 0; i < kParts; ++i)
            parts[i] = sum.parts[i] / double(sum.frames);
        out += (out.empty() ? "" : "; ") + std::string(whose) + " " +
               parts_text(sum.ms / double(sum.frames), sum.ran / double(sum.frames), parts, names, 0.05, "");
    };
    add("our thread", ours, kOurNames);
    add("the thread that shows", show, show_names());
    add("the game's thread", game, kGameNames);
    if (card.frames)
        out += (out.empty() ? "" : "; ") + ("the graphics card " + number_text(card.ms / double(card.frames))) + " ms";
    return out;
}

} // namespace bf::app::render
