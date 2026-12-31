// How busy the PC was and what the game's threads did (bind_render_load.h).
#include "bind_render_load.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <mutex>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <ctime>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#endif

namespace bf::app::render
{
namespace
{

using Clock = std::chrono::steady_clock;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u32 kNotes = 16; // a second of them
constexpr u32 kKinds = u32(bf::sync::StoodFor::kCount);

// Since the PC or the program began. `idle` is of all processors together, in the system's own counts: turned into
// milliseconds as a whole, a change of the last digit of tick_ms would be more than a frame. `ours` is of all our threads,
// counted as ran_so_far counts.
struct Note
{
    Clock::time_point at{};
    u64 idle = 0, ours = 0;
    u32 processors = 0; // 0: not known
};
std::mutex g_mutex; // over the two below
Note g_notes[kNotes];
u32 g_next = 0;

#if defined(_WIN32)

// Windows counts the idle time in the ticks of rdtsc. GetSystemTimes says the same and takes 85 millionths of a second.
double tick_ms()
{
    static const Clock::time_point began = Clock::now();
    static const u64 first = __builtin_ia32_rdtsc();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - began).count();
    return ms > 50.0 ? ms / double(__builtin_ia32_rdtsc() - first) : 0.0;
}

Note note_now()
{
    Note note;
    note.at = Clock::now();
    ULONG64 idle[256], ours = 0;
    ULONG bytes = sizeof(idle);
    // GetProcessTimes takes half a millionth, but counts in steps of 16 ms.
    if (!QueryIdleProcessorCycleTime(&bytes, idle) || !QueryProcessCycleTime(GetCurrentProcess(), &ours))
        return note;
    note.processors = bytes / sizeof(idle[0]);
    for (u32 i = 0; i < note.processors; ++i)
        note.idle += idle[i];
    note.ours = ours;
    return note;
}
double idle_ms(u64 idle) { return double(idle) * tick_ms(); }

using ThreadClock = HANDLE;
ThreadClock clock_of_this_thread()
{
    HANDLE out = nullptr;
    const HANDLE process = GetCurrentProcess();
    return DuplicateHandle(process, GetCurrentThread(), process, &out, THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0) ? out : nullptr;
}
void let_go(ThreadClock clock) { CloseHandle(clock); }
u64 ran_so_far(ThreadClock clock)
{
    ULONG64 cycles = 0;
    return clock && QueryThreadCycleTime(clock, &cycles) ? cycles : 0;
}
double ran_ms(u64 ran) { return double(ran) * tick_ms(); }
bool has_ended(ThreadClock clock)
{
    DWORD code = 0;
    return !clock || !GetExitCodeThread(clock, &code) || code != STILL_ACTIVE;
}

#else

// The first line of /proc/stat: "cpu", then the ticks that all processors were in programs, in nice ones, in the system,
// idle, idle with a disk at work, and so on.
Note note_now()
{
    Note note;
    note.at = Clock::now();
    static const int file = open("/proc/stat", O_RDONLY | O_CLOEXEC);
    char text[256];
    const ssize_t length = file >= 0 ? pread(file, text, sizeof(text) - 1, 0) : -1;
    timespec ours{};
    if (length <= 0 || clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ours) != 0)
        return note;
    text[length] = 0;
    unsigned long long idle = 0, disk = 0;
    if (std::sscanf(text, "cpu %*u %*u %*u %llu %llu", &idle, &disk) != 2)
        return note;
    note.processors = u32(std::max(1L, sysconf(_SC_NPROCESSORS_ONLN)));
    note.idle = idle + disk;
    note.ours = u64(ours.tv_sec) * 1'000'000'000 + u64(ours.tv_nsec);
    return note;
}
double idle_ms(u64 idle) { return double(idle) * 1e3 / double(std::max(1L, sysconf(_SC_CLK_TCK))); }

using ThreadClock = clockid_t;
ThreadClock clock_of_this_thread()
{
    clockid_t out{};
    return pthread_getcpuclockid(pthread_self(), &out) == 0 ? out : clockid_t{};
}
void let_go(ThreadClock) {}
u64 ran_so_far(ThreadClock clock)
{
    timespec at{};
    return clock && clock_gettime(clock, &at) == 0 ? u64(at.tv_sec) * 1'000'000'000 + u64(at.tv_nsec) : 0;
}
double ran_ms(u64 ran) { return double(ran) * 1e-6; }
bool has_ended(ThreadClock clock) { return ran_so_far(clock) == 0; }

#endif

// Milliseconds of ticks_now, which the waits are timed with.
#if defined(_WIN32)
double wait_ms() { return tick_ms(); }
#else
double wait_ms()
{
    static const Clock::time_point began = Clock::now();
    static const u64 first = bf::sync::timeline_now();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - began).count();
    return ms > 50.0 ? ms / double(bf::sync::timeline_now() - first) : 0.0;
}
#endif

struct Known
{
    std::string name;
    bf::sync::Standing *standing = nullptr; // never given back: a thread that ends may still write it
    ThreadClock clock{};
    // At the last call.
    u64 ran = 0, stood[kKinds] = {};
};
std::mutex g_threads_mutex;
std::vector<Known> g_threads; // in the order they came

std::string ms_text(double ms)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", ms);
    return text;
}

// "JobManager1 (F8000024)" is JobManager1.
std::string short_name(std::string name)
{
    const std::size_t at = name.rfind(" (");
    if (at == std::string::npos || at == 0)
        return name;
    // Linux keeps 15 letters of a thread's name, so there the number may have lost its end.
    const std::size_t after = name.find_first_not_of("0123456789ABCDEF", at + 2);
    if (after == std::string::npos || (after == name.size() - 1 && name.ends_with(")")))
        name.resize(at);
    return name;
}

// What is left of `ms` when a thread neither ran nor stood.
double unserved(const GameThread &thread, double ms)
{
    double rest = ms - thread.ran;
    for (const float stood : thread.stood)
        rest -= stood;
    return std::max(0.0, rest);
}

std::string percent(double part) { return std::to_string(int(std::clamp(part, 0.0, 1.0) * 100.0 + 0.5)) + "%"; }

} // namespace

void note_load()
{
#if defined(_WIN32)
    constexpr auto kBetween = std::chrono::milliseconds(60);
#else
    constexpr auto kBetween = std::chrono::milliseconds(100); // the kernel writes the whole file for each look
#endif
    static Clock::time_point last{};
    if (Clock::now() - last < kBetween)
        return;
    const Note note = note_now();
    last = note.at;
    std::lock_guard<std::mutex> hold(g_mutex);
    g_notes[g_next++ % kNotes] = note;
}

Load load_since(double ms)
{
    const Note now = note_now();
    Note then;
    {
        std::lock_guard<std::mutex> hold(g_mutex);
        for (const Note &note : g_notes)
            if (note.processors && std::chrono::duration<double, std::milli>(now.at - note.at).count() >= ms && note.at > then.at)
                then = note;
    }
    Load out;
    if (!now.processors || now.processors != then.processors)
        return out;
    out.ms = std::chrono::duration<double, std::milli>(now.at - then.at).count();
    out.processors = now.processors;
    const double all = out.ms * double(now.processors);
    out.busy = std::clamp(1.0 - idle_ms(now.idle - then.idle) / all, 0.0, 1.0);
    out.ours = std::clamp(ran_ms(now.ours - then.ours) / all, 0.0, out.busy);
    return out;
}

std::string load_text(const Load &load)
{
    if (!(load.ms > 0.0))
        return {};
    return "the PC's " + std::to_string(load.processors) + " processors were " + percent(load.busy) + " busy over " +
           std::to_string(int(load.ms + 0.5)) + " ms, " + percent(load.ours) + " with this program";
}

void add_game_thread(const std::string &name)
{
    if (bf::sync::t_standing)
        return;
    Known one{short_name(name), new bf::sync::Standing, clock_of_this_thread()};
    one.ran = ran_so_far(one.clock);
    std::lock_guard<std::mutex> hold(g_threads_mutex);
    const auto at = std::find_if(g_threads.begin(), g_threads.end(), [&](const Known &known) { return known.name == one.name; });
    if (at == g_threads.end() && g_threads.size() == kGameThreads)
    {
        let_go(one.clock);
        delete one.standing;
        return;
    }
    bf::sync::t_standing = one.standing;
    if (at == g_threads.end())
        g_threads.push_back(std::move(one));
    else
    {
        // The one of this name before it has ended.
        let_go(at->clock);
        *at = std::move(one);
    }
}

GameThreads game_threads()
{
    GameThreads out{};
    const double tick = wait_ms();
    const u64 now = bf::sync::timeline_now();
    const u32 round = bf::sync::g_stood_round.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> hold(g_threads_mutex);
        for (std::size_t i = 0; i < g_threads.size(); ++i)
        {
            Known &one = g_threads[i];
            const bf::sync::Standing &standing = *one.standing;
            const u64 ran = ran_so_far(one.clock), before = std::exchange(one.ran, ran);
            if (ran <= before && has_ended(one.clock))
                continue;
            out[i].known = true;
            out[i].ran = ran > before ? float(ran_ms(ran - before)) : 0.0f;
            u64 stood[kKinds];
            for (u32 k = 0; k < kKinds; ++k)
                stood[k] = standing.ticks[k].load(std::memory_order_acquire);
            // It may stand now. What of that lies before this moment is of this frame, or of those before it.
            const u64 since = standing.since.load(std::memory_order_acquire);
            const u64 woken = standing.woken.load(std::memory_order_acquire), until = woken > since ? std::min(woken, now) : now;
            if (since && until > since)
                stood[standing.what.load(std::memory_order_relaxed)] += until - since;
            for (u32 k = 0; k < kKinds; ++k)
            {
                const u64 last = std::exchange(one.stood[k], stood[k]);
                out[i].stood[k] = stood[k] > last ? float(double(stood[k] - last) * tick) : 0.0f;
            }
            if (standing.round.load(std::memory_order_acquire) != round)
                continue; // no wait of it ended
            out[i].longest = float(double(standing.longest.load(std::memory_order_relaxed)) * tick);
            out[i].late = float(double(standing.late.load(std::memory_order_relaxed)) * tick);
            out[i].longest_for = standing.longest_what.load(std::memory_order_relaxed);
            out[i].by = standing.by.load(std::memory_order_relaxed);
        }
    }
    bf::sync::g_stood_round.store(round + 1, std::memory_order_relaxed);
    return out;
}

double without_processor(const GameThreads &threads, double ms, std::uint32_t swaps, double code_ms)
{
    double all = 0.0;
    for (u32 i = 0; i < threads.size(); ++i)
        if (threads[i].known)
            all += unserved(threads[i], i == swaps ? code_ms : ms);
    return all;
}

std::uint32_t game_thread_number()
{
    std::lock_guard<std::mutex> hold(g_threads_mutex);
    for (std::size_t i = 0; i < g_threads.size(); ++i)
        if (g_threads[i].standing == bf::sync::t_standing)
            return u32(i);
    return kGameThreads;
}

std::string game_threads_text(const GameThreads &threads, double ms, std::uint32_t swaps, double code_ms)
{
    constexpr double kSmallest = 0.5;
    static const char *const names[] = {"events", "critical sections", "its own sleep", "files", "the frame's jobs"};
    static_assert(std::size(names) == kKinds);
    std::vector<std::string> known;
    {
        std::lock_guard<std::mutex> hold(g_threads_mutex);
        for (const Known &one : g_threads)
            known.push_back(one.name);
    }
    std::string out;
    const auto tell = [&](u32 i) {
        const GameThread &one = threads[i];
        out += (out.empty() ? "" : "; ") + known[i] + (i == swaps ? ", which swaps, ran " : " ran ") + ms_text(one.ran);
        for (u32 k = 0; k < kKinds; ++k)
            if (one.stood[k] >= kSmallest)
                out += ", stood " + ms_text(one.stood[k]) + " for " + names[k];
        if (one.longest >= kSmallest && one.by)
            out += " (the longest " + ms_text(one.longest) + ", ended by " + name_of_thread(one.by) +
                   (one.late >= kSmallest ? " " + ms_text(one.late) + " before it ran again)" : ")");
        if (const double rest = unserved(one, i == swaps ? code_ms : ms); rest >= kSmallest)
            out += ", without a processor " + ms_text(rest);
    };
    if (swaps < known.size() && threads[swaps].known)
        tell(swaps);
    for (u32 i = 0; i < known.size(); ++i)
        if (i != swaps && threads[i].known)
            tell(i);
    return out;
}

std::string name_of_thread(std::uint32_t number)
{
    std::string out;
#if defined(_WIN32)
    if (const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, number))
    {
        // Windows gives the number of a thread that has ended to the next one, of any program.
        const bool own = GetProcessIdOfThread(thread) == GetCurrentProcessId();
        PWSTR text = nullptr;
        if (own && SUCCEEDED(GetThreadDescription(thread, &text)) && text)
            for (const wchar_t *at = text; *at; ++at)
                out += *at >= 32 && *at < 127 ? char(*at) : '?';
        if (text)
            LocalFree(text);
        CloseHandle(thread);
    }
#else
    const std::string path = "/proc/self/task/" + std::to_string(number) + "/comm";
    if (std::FILE *const file = std::fopen(path.c_str(), "r"))
    {
        char text[32] = {};
        const std::size_t length = std::fread(text, 1, sizeof(text) - 1, file);
        std::fclose(file);
        for (std::size_t i = 0; i < length && text[i] != '\n'; ++i)
            out += text[i];
    }
#endif
    return out.empty() ? "a thread without a name" : short_name(out);
}

} // namespace bf::app::render
