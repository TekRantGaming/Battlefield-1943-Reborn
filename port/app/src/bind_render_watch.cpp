// The watch over long stops: what every thread of the program does while the game or our drawing stands still.
//
//   BF_RENDER_WATCH        <milliseconds>: a longer time without a frame is a stop (500 in a developers' build, 0 is
//                          off and what a player has). Without the variable a developers' build looks at shorter stops too,
//                          from 100 ms on, but only at a few each minute: what stands that long is a hitch that a player
//                          sees, and the line of the long frame in the log cannot say why.
//   BF_RENDER_WATCH_OUT    the file written (default render-stops.txt in the folder of the program's log).
//   BF_SERVER_WATCH        <milliseconds>: a dedicated server that began no tick for longer has stopped (500 in a
//                          developers' build, 0 is off and what a player has). Its file is server-stops.txt beside the
//                          server's log. 60 finds the small stops too.
//
// A line of a long frame in the log says which thread waited and in which part of its frame. It cannot say why a
// thread that waits for nothing of ours stands still. So when no frame ends for that long, or the driver keeps a
// picture that long, the watch looks at every thread while the stop lasts, first at once and then every 250 ms: whether Windows has it running, ready but without a
// processor, or waiting and for what, its priority, how long it ran since the look before, and its call stack. When a
// thread waits for a critical section, the thread that holds it is named too. And who has the PC's processors then. The
// names of the functions are found when the stop is over, from the .pdb beside the program.
//
// The states are read several times, a few milliseconds apart: this thread wakes with the tick of a timer, as many
// others do, and just then all of them are ready and none runs yet. Once a second they are read too while all is well,
// so that the first look of a stop can say how long each thread ran since then.
//
// A thread is stopped while its stack is read, and nothing is allocated meanwhile. Windows only.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <bf/runtime/log.h>

#include "bind_render_profile.h"
#include "bind_render_stack.h"
#include "bind_render_times.h"
#include "bind_render_watch.h"
#include "reborn_net.h"

#if defined(_WIN32)
#include <windows.h>

#include <dbghelp.h>
#include <tlhelp32.h>
#endif

namespace bf::app::render
{

#if defined(_WIN32)

namespace
{

constexpr int kDepth = 48;
constexpr int kThreads = 256;
constexpr int kLooks = 12;           // of one stop
constexpr int kStops = 240;          // written in one run
constexpr int kStopsAMinute = 12;    // so that the first seconds of a match do not use them up
constexpr double kShortStop = 100.0; // milliseconds: the short stops of a developers' build
constexpr int kShortStops = 60;      // have a share of their own, so that a long one always finds room
constexpr int kShortStopsAMinute = 4;
constexpr DWORD kBetweenLooks = 250; // milliseconds
constexpr int kReads = 6;            // of the states, in one look
constexpr double kBetweenReads = 2.5;
constexpr std::uint32_t kWatched = std::uint32_t(Watched::kCount);

struct Beat
{
    // GetTickCount64 of the last frame's end, 0 before the first. Of the thread that shows: of the moment it got the
    // picture that the driver has now, 0 while the driver has none.
    std::atomic<std::uint64_t> at{0};
    std::atomic<std::uint64_t> frame{0};
    std::atomic<const PhaseClock *> phases{nullptr};
    std::atomic<DWORD> thread{0};
};
Beat g_beats[kWatched];

// What NtQuerySystemInformation(SystemProcessInformation) gives, as far as it is read here.
struct ThreadInformation
{
    LARGE_INTEGER kernel, user, created;
    ULONG waited;
    PVOID start;
    HANDLE process, thread;
    LONG priority, base;
    ULONG switches;
    ULONG state, reason;
};
struct ProcessInformation
{
    ULONG next, threads;
    BYTE unused1[8];
    ULONG disk_faults; // page faults that read from a disk, since the process began
    BYTE unused2[36];
    USHORT name_bytes, name_room;
    PWSTR name;
    LONG base;
    HANDLE process;
    BYTE unused3[40];
    ULONG faults; // all of them
    BYTE unused4[124];
    ThreadInformation thread[1];
};
static_assert(offsetof(ProcessInformation, disk_faults) == 16 && offsetof(ProcessInformation, faults) == 128);
static_assert(offsetof(ProcessInformation, process) == 80 && offsetof(ProcessInformation, thread) == 256);
static_assert(sizeof(ThreadInformation) == 80);

struct ThreadLook
{
    DWORD id = 0, holder = 0; // holder: of the critical section that it waits for
    ULONG state = 0, switches = 0; // as at the last read
    ULONG stood = 5, reason = 0;   // at the last read that found it waiting: a thread that runs keeps an old reason
    int running = 0, ready = 0; // of the reads
    LONG priority = 0, base = 0;
    double ran = 0.0; // milliseconds in all
    int count = 0;
    DWORD64 stack[kDepth];
};
struct Look
{
    double when = 0.0;  // milliseconds(), at its end
    double after = 0.0; // milliseconds after the stop's begin
    int phase[kWatched] = {};
    int count = 0;
    ThreadLook threads[kThreads];
    int reads = 0;
    ULONG faults = 0, disk_faults = 0; // of this program, since it began
    std::uint64_t all_disk_faults = 0; // of all programs that run
    char others[700] = {};             // who has the processors
};

using Query = LONG(NTAPI *)(ULONG, PVOID, ULONG, PULONG);

double milliseconds()
{
    static const double rate = [] {
        LARGE_INTEGER ticks;
        QueryPerformanceFrequency(&ticks);
        return 1000.0 / double(ticks.QuadPart);
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return double(now.QuadPart) * rate;
}

class Looker
{
public:
    Looker() : looks_(std::make_unique<Look[]>(kLooks)), calm_(std::make_unique<Look>())
    {
        query_ = reinterpret_cast<Query>(
            reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
        room_ = static_cast<BYTE *>(VirtualAlloc(nullptr, kRoom, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    }
    bool ready() const { return query_ && room_; }

    // While all is well: how long each thread ran so far.
    void look_calm()
    {
        begin(*calm_);
        read(*calm_, true);
        calm_->when = milliseconds();
    }
    void look(int index, double after)
    {
        Look &look = looks_[index];
        begin(look);
        look.after = after;
        for (int i = 0; i < kReads; ++i)
        {
            for (const double until = milliseconds() + kBetweenReads; milliseconds() < until;)
                YieldProcessor();
            read(look, i + 1 == kReads);
        }
        look.when = milliseconds();
        for (int i = 0; i < look.count; ++i)
            stack_of(look, look.threads[i]);
    }
    const Look &at(int index) const { return looks_[index]; }
    const Look &calm() const { return *calm_; }

private:
    static constexpr ULONG kRoom = 12u << 20;

    struct Holder
    {
        char name[40]; // the program's file; this one's own threads and other games of the same name are told apart
        LONG priority;
        int running, ready;
    };

    void begin(Look &look)
    {
        look.count = look.reads = kinds_ = 0;
        look.others[0] = 0;
        for (std::uint32_t i = 0; i < kWatched; ++i)
        {
            const PhaseClock *phases = g_beats[i].phases.load(std::memory_order_acquire);
            look.phase[i] = phases ? int(*const_cast<const volatile Phase *>(&phases->now)) : -1;
        }
    }

    // The state of every thread, once more. `last`: who has the processors is written down.
    void read(Look &look, bool last)
    {
        ULONG needed = 0;
        if (query_(5, room_, kRoom, &needed) < 0)
            return;
        ++look.reads;
        look.all_disk_faults = 0;
        const DWORD process = GetCurrentProcessId(), self = GetCurrentThreadId();
        for (const BYTE *at = room_;;)
        {
            const auto &one = *reinterpret_cast<const ProcessInformation *>(at);
            const DWORD id = DWORD(reinterpret_cast<ULONG_PTR>(one.process));
            look.all_disk_faults += one.disk_faults;
            if (id == process)
                look.faults = one.faults, look.disk_faults = one.disk_faults;
            for (ULONG i = 0; i < one.threads; ++i)
            {
                const ThreadInformation &thread = one.thread[i];
                const bool running = thread.state == 2, ready = thread.state == 1 || thread.state == 3 || thread.state == 7;
                const DWORD number = DWORD(reinterpret_cast<ULONG_PTR>(thread.thread));
                if (id && number == self)
                    continue;
                if (id && (running || ready)) // without the threads that stand for a processor with no work
                    count_holder(one, thread.priority, running);
                if (id != process)
                    continue;
                ThreadLook *into = nullptr;
                for (int k = 0; k < look.count && !into; ++k)
                    into = look.threads[k].id == number ? &look.threads[k] : nullptr;
                if (!into)
                {
                    if (look.count >= kThreads)
                        continue;
                    into = &look.threads[look.count++];
                    into->id = number;
                    into->holder = 0;
                    into->running = into->ready = into->count = 0;
                    into->stood = 5;
                    into->reason = 0;
                }
                into->running += running;
                into->ready += ready;
                into->state = thread.state;
                if (!running && !ready)
                    into->stood = thread.state, into->reason = thread.reason;
                into->switches = thread.switches;
                into->priority = thread.priority;
                into->base = thread.base;
                into->ran = double(thread.kernel.QuadPart + thread.user.QuadPart) * 1e-4;
            }
            if (!one.next)
                break;
            at += one.next;
        }
        if (last)
            tell_holders(look);
    }

    void count_holder(const ProcessInformation &process, LONG priority, bool running)
    {
        char name[sizeof(Holder::name)] = {};
        for (int c = 0; c < 23 && c < process.name_bytes / 2; ++c)
            name[c] = process.name[c] < 128 ? char(process.name[c]) : '?';
        if (const DWORD id = DWORD(reinterpret_cast<ULONG_PTR>(process.process)); id == GetCurrentProcessId())
            std::snprintf(name, sizeof(name), "this program");
        else if (!std::strncmp(name, "bf1943", 6))
            std::snprintf(name + std::strlen(name), sizeof(name) - std::strlen(name), " (%lu)", id);
        int k = 0;
        while (k < kinds_ && (holders_[k].priority != priority || std::strcmp(holders_[k].name, name)))
            ++k;
        if (k == kinds_)
        {
            if (kinds_ == int(std::size(holders_)))
                return;
            holders_[kinds_++] = Holder{{}, priority, 0, 0};
            std::memcpy(holders_[k].name, name, sizeof(name));
        }
        ++(running ? holders_[k].running : holders_[k].ready);
    }

    void tell_holders(Look &look)
    {
        std::sort(holders_, holders_ + kinds_, [](const Holder &a, const Holder &b) {
            return a.running != b.running ? a.running > b.running : a.ready > b.ready;
        });
        int used = 0;
        for (int k = 0; k < kinds_ && used < int(sizeof(look.others)) - 80; ++k)
            used += std::snprintf(look.others + used, sizeof(look.others) - std::size_t(used),
                                  "%s%s at %ld: %.1f and %.1f", k ? "; " : "", holders_[k].name, holders_[k].priority,
                                  double(holders_[k].running) / look.reads, double(holders_[k].ready) / look.reads);
    }

    void stack_of(const Look &look, ThreadLook &thread)
    {
        // Since the first read of this look it may have ended, and another program's thread may have its number.
        const HANDLE handle = open_own_thread(thread.id, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT);
        if (!handle)
            return;
        const NT_TIB *const block = thread_block(handle);
        if (SuspendThread(handle) != DWORD(-1))
        {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_FULL;
            if (GetThreadContext(handle, &context))
            {
                thread.holder = thread.state == 5 ? holder_of(look, context) : 0;
                thread.count = walk_stack(context, stack_limits(block), thread.stack, kDepth);
            }
            ResumeThread(handle);
        }
        CloseHandle(handle);
    }

    static bool copy(DWORD64 address, void *to, SIZE_T size)
    {
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(address), to, size, &got) &&
               got == size;
    }

    // A thread that waits for a critical section has its address in the registers or near the top of its stack: one that
    // is held, by a thread of this program.
    static DWORD holder_of(const Look &look, const CONTEXT &context)
    {
        DWORD64 words[8 + 96] = {context.Rbx, context.Rsi, context.Rdi, context.Rbp,
                                 context.R12, context.R13, context.R14, context.R15};
        if (!copy(context.Rsp, words + 8, 96 * 8))
            return 0;
        for (const DWORD64 word : words)
        {
            struct
            {
                DWORD64 debug;
                LONG locks, recursions;
                DWORD64 owner, semaphore, spins;
            } section;
            if (word < 0x10000 || (word & 7) || word >> 47 || !copy(word, &section, sizeof(section)))
                continue;
            if (section.recursions < 1 || section.recursions > 16 || section.locks >= 0 || section.owner > 0xFFFFFFFF ||
                !section.owner)
                continue;
            for (int i = 0; i < look.count; ++i)
                if (look.threads[i].id == DWORD(section.owner))
                    return look.threads[i].id;
        }
        return 0;
    }

    std::unique_ptr<Look[]> looks_;
    std::unique_ptr<Look> calm_;
    Query query_ = nullptr;
    BYTE *room_ = nullptr;
    Holder holders_[64] = {};
    int kinds_ = 0;
};

std::string thread_name(DWORD id)
{
    std::string out;
    if (const HANDLE handle = open_own_thread(id, 0))
    {
        PWSTR text = nullptr;
        if (SUCCEEDED(GetThreadDescription(handle, &text)) && text)
            for (const wchar_t *at = text; *at; ++at)
                out += *at < 128 ? char(*at) : '?';
        LocalFree(text);
        CloseHandle(handle);
    }
    return out;
}

class Names
{
public:
    Names()
    {
        // The symbol file lies beside the program. Without the folder Windows looks where the program was linked, and
        // a copy of it has no names any more as soon as that place has a newer one.
        wchar_t program[1024] = {};
        GetModuleFileNameW(nullptr, program, DWORD(std::size(program) - 1));
        const std::wstring folder = std::filesystem::path(program).parent_path().wstring();
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitializeW(GetCurrentProcess(), folder.empty() ? nullptr : folder.c_str(), TRUE);
    }
    const std::string &of(DWORD64 address)
    {
        auto [at, added] = names_.try_emplace(address);
        if (added)
            at->second = find(address);
        return at->second;
    }

private:
    static std::string find(DWORD64 address)
    {
        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 1024] = {};
        auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 1023;
        DWORD64 inside = 0;
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(address), &module);
        char path[MAX_PATH] = "?", text[MAX_PATH + 32];
        if (module)
            GetModuleFileNameA(module, path, MAX_PATH);
        const char *file = std::strrchr(path, '\\');
        std::snprintf(text, sizeof(text), "%s+0x%llx", file ? file + 1 : path,
                      static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module)));
        if (!SymFromAddr(GetCurrentProcess(), address, &inside, symbol))
            return text;
        const bool ours = module == GetModuleHandleW(nullptr);
        return ours ? std::string(symbol->Name).substr(0, 160) : std::string(text) + " " + symbol->Name;
    }
    std::map<DWORD64, std::string> names_;
};

// Windows finds names for one thread at a time.
std::mutex g_names_mutex;
Names &names_locked()
{
    static Names names;
    return names;
}

std::string reason_name(ULONG reason)
{
    switch (reason)
    {
    case 4: return "asleep for a time";
    case 5: return "suspended";
    case 6: return "for an object, a message or a time";
    case 8: case 9: case 14: case 18: case 19: case 20: return "for memory or a page from the disk";
    case 15: return "for work of a pool";
    case 32: return "for a turn of the processor";
    case 33: return "after a yield";
    case 37: return "for a lock or a word of memory";
    case 28: return "for a lock inside Windows";
    case 39: return "for a page that is being read";
    default: return "for something of Windows (" + std::to_string(reason) + ")";
    }
}

// "running", "waiting for ...", or what the reads found when they differ.
std::string state_text(const ThreadLook &thread, int reads)
{
    if (thread.state == 4)
        return "ended";
    std::string out;
    if (thread.running)
        out = "running in " + std::to_string(thread.running) + " of " + std::to_string(reads) + " reads";
    if (thread.ready)
        out += (out.empty() ? "" : ", ") + ("READY BUT WITHOUT A PROCESSOR in " + std::to_string(thread.ready)) + " of " +
               std::to_string(reads);
    if (thread.running + thread.ready < reads)
        out += (out.empty() ? "" : ", ") + ("waiting " + reason_name(thread.reason)) +
               (thread.stood == 5 ? std::string() : " (state " + std::to_string(thread.stood) + ")");
    return out;
}

// One look, after the stop. `before`: the look before it.
void write_look(std::FILE *file, Names &names, const Look &look, const Look &before)
{
    std::fprintf(file, "\n-- %.0f ms after the last frame", look.after);
    if (before.when > 0.0)
        std::fprintf(file, ", %.0f ms after the look before", look.when - before.when);
    std::fprintf(file, ". The PC's threads, running and ready but without a processor: %s\n", look.others);
    if (before.when > 0.0)
        std::fprintf(file, "   this program's page faults since then: %lu, of them %lu from a disk (all programs: %lld)\n",
                     static_cast<unsigned long>(look.faults - before.faults),
                     static_cast<unsigned long>(look.disk_faults - before.disk_faults),
                     static_cast<long long>(look.all_disk_faults - before.all_disk_faults));
    for (std::uint32_t i = 0; i < kWatched; ++i)
        if (look.phase[i] >= 0)
            std::fprintf(file, "   thread %lu, %s: %s\n", static_cast<unsigned long>(g_beats[i].thread.load()),
                         i == 0 ? "ours" : i == 1 ? "the game's" : i == 2 ? "the one that shows" : "the server's",
                         phase_name(Watched(i), std::uint32_t(look.phase[i])));
    std::vector<const ThreadLook *> order;
    for (int i = 0; i < look.count; ++i)
        order.push_back(&look.threads[i]);
    const auto rank = [](const ThreadLook &thread) {
        for (std::uint32_t i = 0; i < kWatched; ++i)
            if (thread.id == g_beats[i].thread.load())
                return int(i);
        return thread.running || thread.ready ? 10 : thread.holder ? 11 : 12;
    };
    std::stable_sort(order.begin(), order.end(),
                     [&](const ThreadLook *a, const ThreadLook *b) { return rank(*a) < rank(*b); });
    for (const ThreadLook *thread : order)
    {
        const ThreadLook *last = nullptr;
        for (int i = 0; i < before.count; ++i)
            if (before.threads[i].id == thread->id)
                last = &before.threads[i];
        std::fprintf(file, "thread %lu '%s' %s, priority %ld of %ld", static_cast<unsigned long>(thread->id),
                     thread_name(thread->id).c_str(), state_text(*thread, look.reads).c_str(),
                     static_cast<long>(thread->priority), static_cast<long>(thread->base));
        if (last)
            std::fprintf(file, ", ran %.1f ms and got a processor %lu times since the look before",
                         thread->ran - last->ran, static_cast<unsigned long>(thread->switches - last->switches));
        if (thread->holder)
            std::fprintf(file, ", WAITS FOR A LOCK THAT THREAD %lu HOLDS", static_cast<unsigned long>(thread->holder));
        // The same stack as at the look before, of a thread that did not run: not told again.
        if (last && last->count && last->switches == thread->switches && last->count == thread->count)
        {
            std::fprintf(file, ", stands where it stood\n");
            continue;
        }
        std::fprintf(file, "\n");
        // The first with its place in the program, so that the very instruction can be found.
        const DWORD64 program = reinterpret_cast<DWORD64>(GetModuleHandleW(nullptr));
        for (int i = 0; i < thread->count; ++i)
        {
            char place[32] = {};
            if (!i && thread->stack[0] - program < 0x40000000)
                std::snprintf(place, sizeof(place), " at +0x%llx",
                              static_cast<unsigned long long>(thread->stack[0] - program));
            std::fprintf(file, "    %s%s\n", names.of(thread->stack[i]).c_str(), place);
        }
    }
}

const char *who_name(Watched who)
{
    return who == Watched::kOurs   ? "our thread"
           : who == Watched::kGame ? "the game's thread"
           : who == Watched::kShow ? "the thread that shows"
                                   : "the server";
}

// A server and the game that plays on it may have the same environment, so the server's file has a name of its own.
std::string stops_file(bool server)
{
    if (server)
        return beside_log("server-stops.txt");
    const char *out = std::getenv("BF_RENDER_WATCH_OUT");
    return out && *out ? out : "render-stops.txt";
}

void write_stop(int number, const Looker &looker, int looks, Watched who, std::uint64_t frame, double ms, const std::string &later)
{
    static const std::string path = stops_file(who == Watched::kTick);
    std::FILE *file = std::fopen(path.c_str(), number == 1 ? "w" : "a");
    if (!file)
        return;
    const std::lock_guard<std::mutex> hold(g_names_mutex);
    Names &names = names_locked();
    std::fprintf(file, "%s==== stop %d: %s %s for %.0f ms%s after %s %llu\n", number == 1 ? "" : "\n\n", number,
                 who_name(who), who == Watched::kTick ? "began no tick" : "ended no frame", ms, later.c_str(),
                 who == Watched::kTick ? "tick" : "frame", static_cast<unsigned long long>(frame));
    for (int i = 0; i < looks; ++i)
        write_look(file, names, looker.at(i), i ? looker.at(i - 1) : looker.calm());
    std::fclose(file);
}

// `from`: a stop of this length is looked at while the short ones have room, one of `limit` in any case.
void run(double limit, double from)
{
    SetThreadDescription(GetCurrentThread(), L"BF Watch");
    // Above everything that could keep it from looking. It sleeps nearly always.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    Looker looker;
    if (!looker.ready())
        return;
    double calm = 0.0;
    std::uint64_t minute = 0;
    int in_minute = 0, short_in_minute = 0, short_stops = 0;
    for (int stops = 0; stops - short_stops < kStops;)
    {
        Sleep(DWORD(std::clamp(from / 10.0, 10.0, 50.0)));
        // Ours, the game's or the driver with a picture, whichever stands still for longer.
        const std::uint64_t now = GetTickCount64();
        Watched who = Watched::kOurs;
        std::uint64_t since = 0, frame = 0;
        for (const Watched one : {Watched::kOurs, Watched::kGame, Watched::kShow, Watched::kTick})
        {
            const Beat &beat = g_beats[std::uint32_t(one)];
            const std::uint64_t at = beat.at.load(std::memory_order_acquire);
            if (at && now > at && now - at > since)
                who = one, since = now - at, frame = beat.frame.load(std::memory_order_relaxed);
        }
        if (double(since) < from)
        {
            if (since < 50 && milliseconds() - calm > 1000.0)
            {
                looker.look_calm();
                calm = milliseconds();
            }
            continue;
        }
        if (now / 60000 != minute)
            minute = now / 60000, in_minute = short_in_minute = 0;
        const bool room = double(since) >= limit ? in_minute < kStopsAMinute
                                                 : short_in_minute < kShortStopsAMinute && short_stops < kShortStops;
        if (!room)
            continue;
        ++stops;
        const Beat &beat = g_beats[std::uint32_t(who)];
        const std::uint64_t begun = now - since;
        int looks = 0;
        while (beat.frame.load(std::memory_order_acquire) == frame)
        {
            if (looks < kLooks)
                looker.look(looks++, double(GetTickCount64() - begun));
            // Another look is worth it only while the stop lasts.
            for (int i = 0; i < 10 && beat.frame.load(std::memory_order_acquire) == frame; ++i)
                Sleep(kBetweenLooks / 10);
        }
        const double lasted = double(GetTickCount64() - begun);
        // A look halts each thread for a moment, and one that has no processor is halted only when it gets one. On a full PC a
        // look takes seconds, and the stop was over long before.
        const std::uint64_t passed = beat.frame.load(std::memory_order_acquire) - frame;
        const std::string later =
            passed > 1 ? " or less (" + std::to_string(passed) + " had passed when the look was done)" : std::string();
        if (lasted >= limit)
            ++in_minute;
        else
            ++short_in_minute, ++short_stops;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        write_stop(stops, looker, looks, who, frame, lasted, later);
        char text[24];
        std::snprintf(text, sizeof(text), "%.0f", lasted);
        if (who == Watched::kTick)
            bf::runtime::log_message(bf::runtime::LogLevel::info,
                                     "[server] stop: no tick began for {} ms{} after tick {}; what every thread did then is "
                                     "stop {} in server-stops.txt beside this log",
                                     {std::string_view(text), std::string_view(later), frame, std::uint64_t(stops)});
        else
            bf::runtime::log_message(
                bf::runtime::LogLevel::info,
                "[render] stop: {} ended no frame for {} ms{} after frame {}; what every thread did "
                "then is stop {} in the file of BF_RENDER_WATCH_OUT (render-stops.txt)",
                {std::string_view(who_name(who)), std::string_view(text), std::string_view(later), frame, std::uint64_t(stops)});
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    }
}

// The milliseconds that count as a stop: of the variable, else 500 in a developers' build, else 0, which is off.
double limit_of(const char *variable)
{
    const char *value = std::getenv(variable);
    return value && *value ? std::atof(value) : reborn_net().developer ? 500.0 : 0.0;
}

// Who names a limit gets the stops of that length and no others.
double short_limit(const char *variable, double limit)
{
    const char *value = std::getenv(variable);
    return value && *value ? limit : std::min(limit, kShortStop);
}

} // namespace

void watch_frame(Watched who, std::uint64_t number, const PhaseClock *phases)
{
    static const double limit = limit_of("BF_RENDER_WATCH");
    if (!(limit > 0.0))
        return;
    Beat &beat = g_beats[std::uint32_t(who)];
    beat.thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    beat.phases.store(phases, std::memory_order_release);
    if (who == Watched::kShow)
        return; // watch_picture
    beat.frame.store(number, std::memory_order_release);
    beat.at.store(GetTickCount64(), std::memory_order_release);
    static const bool started = [] {
        std::thread(run, limit, short_limit("BF_RENDER_WATCH", limit)).detach();
        return true;
    }();
    (void)started;
}

void watch_server_tick(bool begins)
{
    if (begins)
        profile_tick();
    static const double limit = limit_of("BF_SERVER_WATCH");
    if (!(limit > 0.0))
        return;
    static PhaseClock phases;
    static std::uint64_t ticks = 0;
    phases.now = Phase(begins);
    if (!begins)
        return;
    Beat &beat = g_beats[std::uint32_t(Watched::kTick)];
    beat.frame.store(++ticks, std::memory_order_release);
    beat.at.store(GetTickCount64(), std::memory_order_release);
    if (ticks > 1)
        return;
    beat.thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    beat.phases.store(&phases, std::memory_order_release);
    std::thread(run, limit, limit).detach();
}

std::string place_name(std::uint64_t address)
{
    const std::lock_guard<std::mutex> hold(g_names_mutex);
    return names_locked().of(address);
}

void watch_picture(std::uint64_t number)
{
    Beat &beat = g_beats[std::uint32_t(Watched::kShow)];
    if (!number)
        beat.at.store(0, std::memory_order_release);
    beat.frame.store(number, std::memory_order_release);
    if (number)
        beat.at.store(GetTickCount64(), std::memory_order_release);
}

#else

void watch_frame(Watched, std::uint64_t, const PhaseClock *) {}
void watch_server_tick(bool) {}
void watch_picture(std::uint64_t) {}
std::string place_name(std::uint64_t) { return {}; }

#endif

} // namespace bf::app::render
