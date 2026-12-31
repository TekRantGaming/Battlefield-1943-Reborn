// The runtime of the fixed route of Level 3 (task T-0011, docs/verify/levels.md). Only the bf-route build of the
// private copy has it.
//
//   BF_ROUTE_FILE    the route file to write. The process ends after the last frame.
//   BF_ROUTE_NAME    the route's name in that file
//   BF_ROUTE_FRAMES  how many server ticks, from the first one with a level
//   BF_ROUTE_DETAIL  a table of the parts of each frame's hash, to see what differs first
//
// The client route (task T-0137). A process started without --server is a client:
//
//   BF_ROUTE_CLIENT_FILE    the client's route file. The client ends after its last frame.
//   BF_ROUTE_CLIENT_FRAMES  how many frames (Presents) of the client, after the skipped ones
//   BF_ROUTE_CLIENT_SKIP    how many frames from the client's first are not in the route (the detail table has them)
//   BF_ROUTE_CLIENT_DETAIL  a table of each frame's parts
//   BF_ROUTE_LINK           a name both processes share: the server and the client then take turns (below)
//   BF_ROUTE_HOLD           the server's turns before it waits for the client (600 when not set)
//   BF_ROUTE_QUIET          1: each turn of the client begins when its other threads are blocked (Threads below)
//   BF_ROUTE_TRACE          each import call of the client's main loop thread, to see where two runs part
//   BF_ROUTE_TRACE_FRAMES   how many frames the trace has (all when not set)
//   BF_ROUTE_NET_REPLAY     a trace of an earlier run: the main loop's recv and select answer as they did there
//
// A client frame ends with each Present, on whichever thread presents (the main loop's in the menus, another one in
// a level). Its hash is what the renderer is given since the last Present: each draw with its numbers and the
// vertex and pixel shader constants of the device, each clear and each viewport, in their order (the hooks of
// bf_route_render.h). No guest address goes into it.
//
// The turns: with BF_ROUTE_LINK the server runs its first HOLD + 1 turns alone, then waits. The client's turn m
// begins when the server has done its turn HOLD + m, and the server's turn HOLD + m + 1 begins when the client has
// done its turn m. So the two never run at once, and each turn of the client follows the same turn of the server.
// A wait of over 60 s ends the taking of turns for both (the detail table says so).
//
// The clock: 50 MHz guest ticks. It moves by one tick of the simulation for each turn of the main loop and by
// what the timer asks when it would sleep. It never reads the PC's clock.
//
// SDK 0.10 (Reborn 0.4.8 testing) has rex/ppc.h. SDK 0.12 (Reborn 0.4.8.7) has only the headers of rex/ppc/:
// context.h for PPCContext, recompiled_code.h for REX_EXTERN (tasks T-0240 and T-0256).
#if __has_include(<rex/ppc.h>)
#include <rex/ppc.h>
#else
#include <rex/ppc/context.h>
#include <rex/ppc/recompiled_code.h>
#endif

#include "bf_route_state.h"
#include "bf_swap.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

REX_EXTERN(__imp__sub_82397278); // one turn of the main loop
extern "C" const char *const bf_route_import_names[]; // bf_route_imports.cpp of route.py
extern "C" void (*const bf_route_import_calls[])(PPCContext &, uint8_t *);
REX_EXTERN(__imp__sub_82412778); // one tick of the server
REX_EXTERN(__imp__sub_82651F68); // the timer reads the clock
REX_EXTERN(__imp__sub_827E43E8); // the sleep

bool bf_route_game_state(PPCContext &ctx, uint8_t *base, bf_route::State &out);
void bf_route_render(int kind, int call, PPCContext &ctx, uint8_t *base);

namespace {

constexpr uint64_t kFrequency = 50000000;             // the guest's time base
constexpr uint64_t kRate = 60;                        // ticks a second, as a server of 0.4.8
constexpr uint64_t kPeriod = kFrequency / kRate + 1;  // never short of a period: the timer would spin
constexpr uint64_t kBootTime = kFrequency;            // until the first turn of the main loop
constexpr uint64_t kFirstTurn = 100 * kFrequency;     // the clock at that turn
constexpr uint64_t kEpoch = 0x01DB000000000000ull;    // a fixed date for KeQuerySystemTime
constexpr uint32_t kTimerSleepReturns[] = {0x822C7484, 0x822C750C};
constexpr uint32_t kTimerWaitRead = 0x822C743C;

std::atomic<uint64_t> g_boot_reads{0}, g_time{0}, g_random{0}, g_turns{0};
thread_local bool t_main = false;

uint64_t now()
{
    const uint64_t time = g_time.load();
    return time ? time : kBootTime + 50 * g_boot_reads.fetch_add(1);
}

// Where a guest address lies in host memory. At E0000000 and above the host memory lies 0x1000 further on.
const uint8_t *guest(const uint8_t *base, uint32_t address)
{
    return base + uint64_t(address) + (address >= 0xE0000000u ? 0x1000 : 0);
}

// A store to guest memory. At E0000000 and above the host memory lies 0x1000 further on, as on Windows in the
// generated code.
void store8(uint8_t *base, uint32_t address, uint8_t value)
{
    base[uint64_t(address) + (address >= 0xE0000000u ? 0x1000 : 0)] = value;
}

const char *setting(const char *name)
{
    const char *value = std::getenv(name);
    return value ? value : "";
}

uint64_t mix(uint64_t x)
{
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// A hash of each committed page of guest memory, for BF_ROUTE_PAGES=<frame>: to see which memory differs between
// two runs. Windows only.
void write_pages(uint8_t *base, size_t frame)
{
#if defined(_WIN32)
    const std::string path = std::string(setting("BF_ROUTE_DETAIL")) + ".pages" + std::to_string(frame);
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (!file)
        return;
    // BF_ROUTE_PAGES_DUMP=1: the bytes of every page too, in the order of the table.
    std::FILE *dump = *setting("BF_ROUTE_PAGES_DUMP") ? std::fopen((path + ".bin").c_str(), "wb") : nullptr;
    uint64_t at = 0;
    while (at < 0x100000000ull) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(base + at, &info, sizeof info))
            break;
        const uint64_t start = uint64_t(static_cast<uint8_t *>(info.BaseAddress) - base);
        const uint64_t end = start + info.RegionSize;
        const bool readable = info.State == MEM_COMMIT && !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                              (info.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READWRITE));
        if (readable && (info.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) {
            for (uint64_t page = start; page < end && page < 0x100000000ull; page += 4096) {
                const uint64_t *words = reinterpret_cast<const uint64_t *>(base + page);
                uint64_t hash = 0;
                for (int i = 0; i < 512; ++i)
                    hash = mix(hash ^ words[i]) + i;
                std::fprintf(file, "%08llX\t%016llX\n", static_cast<unsigned long long>(page),
                             static_cast<unsigned long long>(hash));
                if (dump)
                    std::fwrite(base + page, 1, 4096, dump);
            }
        }
        at = end > at ? end : at + 4096;
    }
    std::fclose(file);
    if (dump)
        std::fclose(dump);
#else
    (void)base;
    (void)frame;
#endif
}

struct Route {
    std::mutex lock;
    std::vector<uint64_t> hashes;
    std::FILE *detail = nullptr;
    std::FILE *part = nullptr; // the frames so far, for a game that crashes before the last one
    uint32_t wanted = 0;

    Route()
    {
        wanted = uint32_t(std::atoi(setting("BF_ROUTE_FRAMES")));
        if (*setting("BF_ROUTE_DETAIL"))
            detail = std::fopen(setting("BF_ROUTE_DETAIL"), "wb");
        if (detail)
            std::fputs("frame\tturn\tinput\tplayers\tvehicles\tflags\tbots\tn_bots\tn_soldiers\tn_vehicles\tn_flags\n",
                       detail);
    }

    static void counters(unsigned &on, uint64_t &ours, uint64_t &generated)
    {
        on = 0, ours = 0, generated = 0;
        for (int i = 0; i < bf_swap_count; ++i) {
            on += bf_swap_active[i] != 0;
            ours += __atomic_load_n(&bf_swap_ours[i], __ATOMIC_RELAXED);
            generated += __atomic_load_n(&bf_swap_generated_on[i], __ATOMIC_RELAXED);
        }
    }

    [[noreturn]] void end(int code)
    {
        uint64_t ours, generated;
        unsigned on;
        counters(on, ours, generated);
        if (part)
            std::fclose(part);
        if (detail) {
            for (int i = 0; i < bf_swap_count; ++i)
                std::fprintf(detail, "# swap 0x%08X %s %llu\n", bf_swap_addresses[i], bf_swap_active[i] ? "on" : "off",
                             static_cast<unsigned long long>(__atomic_load_n(&bf_swap_ours[i], __ATOMIC_RELAXED)));
            std::fprintf(detail, "# generated_while_ours_on %llu\n", static_cast<unsigned long long>(generated));
            std::fclose(detail);
        }
        if (generated) // the generated body of a function that is on ran: the run shows nothing
            code = 4;
        if (!code) {
            std::FILE *file = std::fopen(setting("BF_ROUTE_FILE"), "wb");
            if (!file)
                std::_Exit(5);
            std::fprintf(file, "# bf_route 1\n# route %s\n# swapped_on %u\n# ours_calls %llu\n",
                         setting("BF_ROUTE_NAME"), on, static_cast<unsigned long long>(ours));
            for (size_t i = 0; i < hashes.size(); ++i)
                std::fprintf(file, "%zu\t%016llX\n", i, static_cast<unsigned long long>(hashes[i]));
            std::fprintf(file, "# end %zu\n", hashes.size());
            if (std::fclose(file))
                code = 5;
        }
        std::fflush(nullptr);
        std::_Exit(code);
    }

    void tick(uint8_t *base, const bf_route::State &state, const bf_route::Hash &input)
    {
        std::lock_guard<std::mutex> held(lock);
        if (state.humans)
            end(3); // someone joined: this is not the route
        bf_route::Hash all;
        for (const bf_route::Hash *part : {&input, &state.players, &state.vehicles, &state.flags, &state.bots})
            all.wide(part->value);
        if (detail)
            std::fprintf(detail, "%zu\t%llu\t%016llX\t%016llX\t%016llX\t%016llX\t%016llX\t%u\t%u\t%u\t%u\n",
                         hashes.size(), static_cast<unsigned long long>(g_turns.load()),
                         static_cast<unsigned long long>(input.value),
                         static_cast<unsigned long long>(state.players.value),
                         static_cast<unsigned long long>(state.vehicles.value),
                         static_cast<unsigned long long>(state.flags.value),
                         static_cast<unsigned long long>(state.bots.value), state.bot_count, state.soldiers,
                         state.vehicle_count, state.flag_count);
        static const long pages_at = *setting("BF_ROUTE_PAGES") ? std::atol(setting("BF_ROUTE_PAGES")) : -1;
        if (long(hashes.size()) == pages_at)
            write_pages(base, hashes.size());
        if (hashes.empty()) {
            part = std::fopen((std::string(setting("BF_ROUTE_FILE")) + ".part").c_str(), "wb");
            unsigned on;
            uint64_t ours, generated;
            counters(on, ours, generated);
            if (part)
                std::fprintf(part, "# swapped_on %u\n", on);
        }
        if (part) {
            unsigned on;
            uint64_t ours, generated;
            counters(on, ours, generated);
            std::fprintf(part, "%zu\t%016llX\t%llu\t%llu\n", hashes.size(), static_cast<unsigned long long>(all.value),
                         static_cast<unsigned long long>(ours), static_cast<unsigned long long>(generated));
            std::fflush(part);
        }
        hashes.push_back(all.value);
        if (hashes.size() >= wanted)
            end(0);
    }
};

Route &route()
{
    static Route one;
    return one;
}

// The process is a client when its command line has no --server. Only Windows has the client route.
bool is_client()
{
#if defined(_WIN32)
    static const bool client = !std::strstr(GetCommandLineA(), "--server");
    return client;
#else
    return false;
#endif
}

// The turns the server and the client take (BF_ROUTE_LINK): counters in memory both processes share.
struct LinkMemory {
    std::atomic<uint64_t> server_done; // turns of the server done
    std::atomic<uint64_t> client_done; // turns of the client done
    std::atomic<uint64_t> broken;      // a wait took too long: no more turns are taken
    std::atomic<uint64_t> waited_ms;   // real time spent waiting, both processes
};

LinkMemory *link_memory()
{
#if defined(_WIN32)
    static LinkMemory *memory = []() -> LinkMemory * {
        if (!*setting("BF_ROUTE_LINK"))
            return nullptr;
        const std::string name = std::string("Local\\bf_route_") + setting("BF_ROUTE_LINK");
        HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, name.c_str());
        if (!mapping)
            return nullptr;
        return static_cast<LinkMemory *>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 4096));
    }();
    return memory;
#else
    return nullptr;
#endif
}

uint64_t hold_turns()
{
    static const uint64_t hold =
        *setting("BF_ROUTE_HOLD") ? std::strtoull(setting("BF_ROUTE_HOLD"), nullptr, 10) : 600;
    return hold;
}

// Waits until the counter reaches the value. False when the turns are broken off.
bool link_wait(LinkMemory &link, const std::atomic<uint64_t> &counter, uint64_t value)
{
#if defined(_WIN32)
    if (link.broken.load())
        return false;
    if (counter.load() >= value)
        return true;
    const ULONGLONG began = GetTickCount64();
    for (uint32_t spin = 0; counter.load() < value; ++spin) {
        if (link.broken.load())
            return false;
        if (spin < 2000) {
            SwitchToThread();
            continue;
        }
        Sleep(1);
        if (GetTickCount64() - began > 60000) {
            link.broken.store(1);
            std::fprintf(stderr, "bf_route: a wait for the other process took over 60 s; no more turns\n");
            return false;
        }
    }
    link.waited_ms.fetch_add(GetTickCount64() - began);
    return true;
#else
    (void)link, (void)counter, (void)value;
    return false;
#endif
}

void link_before_turn(uint64_t turn)
{
    LinkMemory *link = link_memory();
    if (!link)
        return;
    if (is_client())
        link_wait(*link, link->server_done, hold_turns() + turn);
    else if (turn > hold_turns() + 1)
        link_wait(*link, link->client_done, turn - hold_turns() - 1);
}

void link_after_turn(uint64_t turn)
{
    if (LinkMemory *link = link_memory()) {
        std::atomic<uint64_t> &done = is_client() ? link->client_done : link->server_done;
        if (done.load() < turn)
            done.store(turn);
    }
}

// The PC's time of day, hh:mm:ss.mmm as in the game's log, so that a row of the detail table can be put beside the
// log. Only the detail table has it; no hash reads it.
std::string wall_clock()
{
#if defined(_WIN32)
    SYSTEMTIME now;
    GetLocalTime(&now);
    char text[16];
    std::snprintf(text, sizeof text, "%02u:%02u:%02u.%03u", unsigned(now.wHour), unsigned(now.wMinute),
                  unsigned(now.wSecond), unsigned(now.wMilliseconds));
    return text;
#else
    return "";
#endif
}

// The quiet start of a turn (BF_ROUTE_QUIET=1, the client only). Before each turn of the main loop the main thread
// waits until every other guest thread that takes part is blocked in a wait of the kernel: the work those threads
// were given in the last turn (loading, the online calls, the render thread's frame) has then ended, and its results
// are there when the turn begins, whatever the PC's speed.
//
// What a thread is doing is seen only at its import calls (route.py's bf_route_imports.cpp): it is blocked from the
// call of a waiting import until that call returns. A thread takes part once it has waited so once. A thread first
// seen after an ExCreateThread takes part from its first import call, until it has made 1000 calls without a wait.
// Threads the runtime drives from the PC's side (the interrupt and timer callbacks, the audio) never wait in the
// guest, so they never take part. A thread that ended, or that made no import call for 50 ms (a long computation),
// does not hold the turn back.
struct Threads {
    struct Entry {
        std::atomic<bool> in_wait{false};
        std::atomic<bool> waited{false}; // it has called a waiting import
        std::atomic<bool> main{false};   // the main loop's thread
        bool fresh = false;              // first seen after an ExCreateThread
        std::atomic<uint64_t> calls{0};  // import calls so far
        std::atomic<int> last{-1};       // the import it called last
        std::atomic<uint64_t> deadline{0}; // in a wait with a timeout: the guest time it ends at
        uint64_t clock = 0;              // the guest time its last wait with a timeout ended at
        uint32_t first_lr = 0;           // where its first import call came from: its name in the trace
        uint32_t id = 0;                 // the PC's thread id
        bool ended = false;              // under the lock
#if defined(_WIN32)
        HANDLE handle = nullptr;
#endif
    };
    std::mutex lock;
    std::vector<Entry *> all;
    std::atomic<int> unseen{0}; // threads made that have not called an import yet
    std::atomic<uint64_t> release{0}; // the guest time up to which waits with a timeout may end (quiet sets it)
    std::atomic<uint64_t> quiet_waits{0}, quiet_timeouts{0}, quiet_stale{0}, quiet_ms{0};
    std::vector<uint8_t> waiting; // for each import: whether a call of it can block
    // Where a wait import has its timeout: a pointer to a 64 bit time in a register (100 ns units, below zero from
    // now, else a time of day), milliseconds in a register, or the interval of a delay.
    enum : uint8_t { kNoTimeout, kTimeoutAtR6, kTimeoutAtR7, kTimeoutAtR8, kTimeoutAtR9, kMillisecondsInR6, kDelayAtR5 };
    std::vector<uint8_t> wait_kind;
    std::FILE *trace_threads = nullptr; // BF_ROUTE_TRACE.threads: what the waits of the other threads answered

    Threads()
    {
        for (int i = 0; bf_route_import_names[i]; ++i) {
            const std::string name = bf_route_import_names[i];
            const bool waits = name.find("Wait") != std::string::npos || name.find("Delay") != std::string::npos ||
                               name == "RtlEnterCriticalSection" || name == "NetDll_select" ||
                               name == "NetDll_recv" || name == "NetDll_recvfrom" || name == "NetDll_accept";
            waiting.push_back(waits ? 1 : 0);
            uint8_t kind = kNoTimeout;
            if (name == "KeWaitForSingleObject")
                kind = kTimeoutAtR7;
            else if (name == "NtWaitForSingleObjectEx")
                kind = kTimeoutAtR6;
            else if (name == "KeWaitForMultipleObjects")
                kind = kTimeoutAtR9;
            else if (name == "NtWaitForMultipleObjectsEx")
                kind = kTimeoutAtR8;
            else if (name == "NetDll_WSAWaitForMultipleEvents")
                kind = kMillisecondsInR6;
            else if (name == "KeDelayExecutionThread")
                kind = kDelayAtR5;
            wait_kind.push_back(kind);
        }
        if (on() && *setting("BF_ROUTE_TRACE"))
            trace_threads = std::fopen((std::string(setting("BF_ROUTE_TRACE")) + ".threads").c_str(), "wb");
    }

    static bool on()
    {
        static const bool quiet = is_client() && std::strcmp(setting("BF_ROUTE_QUIET"), "1") == 0;
        return quiet;
    }

    // The calling thread's entry, made at its first import call.
    Entry &self()
    {
        thread_local Entry *entry = nullptr;
        if (!entry) {
            entry = new Entry;
#if defined(_WIN32)
            entry->handle = OpenThread(SYNCHRONIZE, FALSE, GetCurrentThreadId());
            entry->id = GetCurrentThreadId();
#endif
            for (int n = unseen.load(); n > 0;) {
                if (unseen.compare_exchange_weak(n, n - 1)) {
                    entry->fresh = true;
                    break;
                }
            }
            std::lock_guard<std::mutex> held(lock);
            all.push_back(entry);
        }
        return *entry;
    }

    void enter(int id, uint32_t lr)
    {
        if (t_main)
            return;
        Entry &entry = self();
        if (!entry.first_lr)
            entry.first_lr = lr;
        entry.calls.fetch_add(1, std::memory_order_relaxed);
        entry.last.store(id, std::memory_order_relaxed);
        if (waiting[size_t(id)]) {
            entry.waited.store(true);
            entry.in_wait.store(true);
        }
    }

    void leave(int id, const PPCContext &ctx)
    {
        const std::string_view name = bf_route_import_names[id];
        // ExCreateThread(handle, stack, id, startup, start, context, flags): a thread not made suspended starts now.
        if (name == "ExCreateThread" && ctx.r3.u32 == 0 && !(ctx.r9.u32 & 1))
            unseen.fetch_add(1);
        if (name == "NtResumeThread" || name == "KeResumeThread")
            unseen.fetch_add(1);
        if (t_main)
            return;
        Entry &entry = self();
        entry.in_wait.store(false);
        if (waiting[size_t(id)] && trace_threads) {
            std::lock_guard<std::mutex> held(lock);
            std::fprintf(trace_threads, "%llu\t%08X\t%s\t%08X\t%08X\n", static_cast<unsigned long long>(g_turns.load()),
                         entry.first_lr, bf_route_import_names[id], uint32_t(ctx.lr), ctx.r3.u32);
        }
    }

    // Whether the thread holds the turn back now: it runs, or a wait with a timeout it is in has come due. Under the
    // lock.
    bool busy(Entry &entry)
    {
        if (entry.main.load() || entry.ended)
            return false;
        if (entry.in_wait.load()) {
            const uint64_t deadline = entry.deadline.load();
            return deadline && deadline <= release.load();
        }
        if (!entry.waited.load() && !(entry.fresh && entry.calls.load() < 1000))
            return false;
#if defined(_WIN32)
        if (entry.handle && WaitForSingleObject(entry.handle, 0) == WAIT_OBJECT_0) {
            entry.ended = true;
            return false;
        }
#endif
        return true;
    }

    // Whether any other thread holds the turn back now.
    bool any_busy()
    {
        std::lock_guard<std::mutex> held(lock);
        for (Entry *entry : all)
            if (busy(*entry))
                return true;
        return false;
    }

    static uint64_t load64(const uint8_t *base, uint32_t address)
    {
        const uint8_t *at = guest(base, address);
        uint64_t value = 0;
        for (int i = 0; i < 8; ++i)
            value = value << 8 | at[i];
        return value;
    }

    static void store64(uint8_t *base, uint32_t address, uint64_t value)
    {
        for (uint32_t i = 0; i < 8; ++i)
            store8(base, address + i, uint8_t(value >> (56 - 8 * i)));
    }

    // A wait with a timeout, in guest time (from the first turn on). Another thread's wait ends with its object, or
    // with a timeout once a quiet start has let the guest time reach its end: so it ends between two turns, and the
    // next turn begins after it. The main thread's wait ends with its object, or with a timeout when no other thread
    // could still end it. A wait that polls (a timeout of zero) or never times out is not changed. True when the call
    // was made here.
    bool timed(int id, PPCContext &ctx, uint8_t *base)
    {
#if defined(_WIN32)
        const uint8_t kind = wait_kind[size_t(id)];
        if (kind == kNoTimeout || !g_turns.load())
            return false;
        uint32_t pointer = 0;
        int64_t interval = 0; // 100 ns units: below zero from now, else a time of day
        switch (kind) {
        case kTimeoutAtR6:
        case kMillisecondsInR6:
            pointer = ctx.r6.u32;
            break;
        case kTimeoutAtR7:
            pointer = ctx.r7.u32;
            break;
        case kTimeoutAtR8:
            pointer = ctx.r8.u32;
            break;
        case kTimeoutAtR9:
            pointer = ctx.r9.u32;
            break;
        case kDelayAtR5:
            pointer = ctx.r5.u32;
            break;
        default:
            return false;
        }
        if (kind == kMillisecondsInR6) {
            if (pointer == 0 || pointer == 0xFFFFFFFFu)
                return false;
            interval = -int64_t(pointer) * 10000;
        } else {
            if (!pointer)
                return false;
            interval = int64_t(load64(base, pointer));
            if (!interval)
                return false;
        }
        if (t_main && kind == kDelayAtR5)
            return false; // the main thread's own sleep changes nothing another thread sees
        // Guest ticks: 50 MHz against 10 MHz.
        uint64_t ticks = 0;
        if (interval < 0) {
            ticks = uint64_t(-interval) * (kFrequency / 10000000);
        } else {
            const uint64_t at = uint64_t(interval) > kEpoch ? (uint64_t(interval) - kEpoch) * (kFrequency / 10000000) : 0;
            ticks = at > now() ? at - now() : 0;
        }
        constexpr uint32_t kTimeout = 0x102; // STATUS_TIMEOUT, WSA_WAIT_TIMEOUT
        Entry *entry = t_main ? nullptr : &self();
        // Another thread's time goes on from the end of its last timeout: a thread that waits again and again with
        // a short timeout ends one wait at each quiet start, not all of them at once.
        const uint64_t from = entry && entry->clock > now() ? entry->clock : now();
        const uint64_t deadline = from + (ticks ? ticks : 1);
        if (entry)
            entry->deadline.store(deadline);
        PPCContext real = ctx;
        const ULONGLONG began = GetTickCount64();
        for (;;) {
            if (kind == kDelayAtR5) {
                Sleep(1);
                real.r3.u64 = 0;
                if (release.load() >= deadline)
                    break;
                continue;
            }
            // One short wait of 1 ms on the real object.
            real = ctx;
            if (kind == kMillisecondsInR6) {
                real.r6.u64 = 1;
            } else {
                store64(base, pointer, uint64_t(-10000ll));
            }
            bf_route_import_calls[id](real, base);
            if (kind != kMillisecondsInR6)
                store64(base, pointer, uint64_t(interval));
            if (real.r3.u32 != kTimeout)
                break;
            // The main thread: the PC's time of the timeout too, since the PC's side (the GPU, a socket) may still
            // end the wait as it would without the route.
            if (entry ? release.load() >= deadline
                      : GetTickCount64() - began >= ticks / (kFrequency / 1000) && !any_busy())
                break;
        }
        if (entry) {
            entry->deadline.store(0);
            if (real.r3.u32 == kTimeout || kind == kDelayAtR5)
                entry->clock = deadline;
        }
        ctx = real;
        return true;
#else
        (void)id, (void)ctx, (void)base;
        return false;
#endif
    }

    void tell_busy()
    {
        const std::string path = std::string(setting("BF_ROUTE_CLIENT_DETAIL")) + ".quiet";
        std::FILE *file = std::fopen(path.c_str(), "ab");
        if (!file)
            return;
        std::lock_guard<std::mutex> held(lock);
        std::fprintf(file, "turn %llu: unseen %d\n", static_cast<unsigned long long>(g_turns.load()), unseen.load());
        for (Entry *entry : all) {
            if (!busy(*entry))
                continue;
            const int last = entry->last.load();
            std::fprintf(file, "  thread %u calls %llu fresh %d waited %d last %s\n", entry->id,
                         static_cast<unsigned long long>(entry->calls.load()), int(entry->fresh),
                         int(entry->waited.load()), last >= 0 ? bf_route_import_names[last] : "-");
        }
        std::fclose(file);
    }

    // At the start of a turn of the main loop: waits until no other thread holds the turn back, at most 2 s.
    void quiet()
    {
#if defined(_WIN32)
        self().main.store(true);
        // The waits with a timeout that end before this turn's time end now, before the turn.
        const uint64_t time = g_time.load();
        release.store(time ? time + kPeriod : kFirstTurn);
        const ULONGLONG began = GetTickCount64();
        quiet_waits.fetch_add(1);
        std::vector<std::pair<Entry *, uint64_t>> seen; // the busy threads and their calls at the last look
        ULONGLONG looked = began;
        for (uint32_t spin = 0;; ++spin) {
            const ULONGLONG now = GetTickCount64();
            const bool look = now - looked >= 50;
            int count = 0, moved = 0;
            {
                std::lock_guard<std::mutex> held(lock);
                for (Entry *entry : all) {
                    if (!busy(*entry))
                        continue;
                    ++count;
                    if (!look)
                        continue;
                    const uint64_t calls = entry->calls.load();
                    auto at = std::find_if(seen.begin(), seen.end(), [&](const auto &s) { return s.first == entry; });
                    if (at == seen.end())
                        seen.push_back({entry, calls}), ++moved;
                    else if (at->second != calls)
                        at->second = calls, ++moved;
                }
            }
            // A thread made but never seen yet (one the runtime keeps suspended) holds the turn 100 ms at most.
            const bool starting = unseen.load() > 0 && now - began < 100;
            if (!count && !starting)
                break;
            if (look) {
                looked = now;
                if (!moved && !starting && now - began >= 100) {
                    quiet_stale.fetch_add(1);
                    break;
                }
            }
            if (now - began > 2000) {
                // The first timeouts name the threads that held the turn, beside the detail table.
                if (quiet_timeouts.fetch_add(1) < 20)
                    tell_busy();
                break;
            }
            if (spin < 1000)
                SwitchToThread();
            else
                Sleep(0);
        }
        unseen.store(0);
        quiet_ms.fetch_add(GetTickCount64() - began);
#endif
    }
};

Threads &threads()
{
    static Threads one;
    return one;
}

// The network replay (BF_ROUTE_NET_REPLAY=<trace.tsv of an earlier run of the same route>, the client only). The
// backend and the GameManager host answer in real time, so a non blocking recv or select of the main loop finds an
// answer in one turn in one run and in the next turn in another. With the replay each such call of the main loop's
// thread gives what the same call (by its number among the calls of that import) gave in the earlier run: a recv
// waits until that many bytes are there and takes only those, or says that nothing is there; a select waits until
// as many sockets are ready, or says that none is. A wait of over 3 s gives up and takes what is there (a miss,
// counted in the detail table). Calls after the end of the earlier trace are not changed.
struct NetReplay {
    std::vector<uint32_t> recv, select; // r3 of each call in the earlier run, in order
    size_t recv_at = 0, select_at = 0;
    int id_recv = -1, id_select = -1, id_set_error = -1;
    std::atomic<uint64_t> misses{0}, held_ms{0};

    explicit NetReplay(const char *path)
    {
        for (int i = 0; bf_route_import_names[i]; ++i) {
            const std::string_view name = bf_route_import_names[i];
            if (name == "NetDll_recv")
                id_recv = i;
            else if (name == "NetDll_select")
                id_select = i;
            else if (name == "NetDll_WSASetLastError")
                id_set_error = i;
        }
        std::FILE *file = std::fopen(path, "rb");
        if (!file)
            return;
        char line[256];
        while (std::fgets(line, sizeof line, file)) {
            // frame, turn, import, lr, r3
            char name[128];
            unsigned frame, lr, r3;
            unsigned long long turn;
            if (std::sscanf(line, "%u\t%llu\t%127s\t%x\t%x", &frame, &turn, name, &lr, &r3) != 5)
                continue;
            if (std::strcmp(name, "NetDll_recv") == 0)
                recv.push_back(r3);
            else if (std::strcmp(name, "NetDll_select") == 0)
                select.push_back(r3);
        }
        std::fclose(file);
    }

    static void store32(uint8_t *base, uint32_t address, uint32_t value)
    {
        for (uint32_t i = 0; i < 4; ++i)
            store8(base, address + i, uint8_t(value >> (24 - 8 * i)));
    }

    // NetDll_recv(caller, socket, buffer, length, flags).
    void replay_recv(uint32_t want, PPCContext &ctx, uint8_t *base)
    {
        if (want == 0xFFFFFFFFu) { // nothing to read in the earlier run: WSAEWOULDBLOCK
            if (id_set_error >= 0) {
                PPCContext set = ctx;
                set.r3.u64 = 0x2733;
                bf_route_import_calls[id_set_error](set, base);
            }
            ctx.r3.u64 = 0xFFFFFFFFu;
            return;
        }
#if defined(_WIN32)
        const ULONGLONG began = GetTickCount64();
        for (;;) {
            PPCContext peek = ctx;
            peek.r7.u64 = ctx.r7.u32 | 2; // MSG_PEEK
            bf_route_import_calls[id_recv](peek, base);
            const int32_t got = int32_t(peek.r3.u32);
            if (want == 0 ? got == 0 : got >= int32_t(want))
                break;
            if (GetTickCount64() - began > 3000) {
                misses.fetch_add(1);
                break;
            }
            Sleep(1);
        }
        held_ms.fetch_add(GetTickCount64() - began);
#endif
        PPCContext real = ctx;
        if (want && want < ctx.r6.u32)
            real.r6.u64 = want;
        bf_route_import_calls[id_recv](real, base);
        real.r6 = ctx.r6;
        ctx = real;
    }

    // NetDll_select(caller, nfds, read, write, except, timeout): x_fd_set is a count and 64 sockets.
    void replay_select(uint32_t want, PPCContext &ctx, uint8_t *base)
    {
        constexpr uint32_t kSet = 4 + 64 * 4;
        const uint32_t sets[3] = {ctx.r5.u32, ctx.r6.u32, ctx.r7.u32};
        uint8_t saved[3][kSet];
        for (int i = 0; i < 3; ++i)
            if (sets[i])
                std::memcpy(saved[i], guest(base, sets[i]), kSet);
#if defined(_WIN32)
        const ULONGLONG began = GetTickCount64();
#endif
        for (;;) {
            for (int i = 0; i < 3; ++i)
                if (sets[i])
                    for (uint32_t b = 0; b < kSet; ++b)
                        store8(base, sets[i] + b, saved[i][b]);
            PPCContext real = ctx;
            bf_route_import_calls[id_select](real, base);
            const int32_t got = int32_t(real.r3.u32), wanted = int32_t(want);
            if (got == wanted) {
                ctx = real;
                break;
            }
            if (wanted == 0 && got > 0) { // nothing was ready in the earlier run
                for (int i = 0; i < 3; ++i)
                    if (sets[i])
                        store32(base, sets[i], 0);
                ctx = real;
                ctx.r3.u64 = 0;
                break;
            }
#if defined(_WIN32)
            if (got > wanted || got < 0 || GetTickCount64() - began > 3000) {
                misses.fetch_add(1);
                ctx = real;
                break;
            }
            Sleep(1);
#else
            ctx = real;
            break;
#endif
        }
#if defined(_WIN32)
        held_ms.fetch_add(GetTickCount64() - began);
#endif
    }

    // True when the call was made here.
    bool call(int id, PPCContext &ctx, uint8_t *base)
    {
        if (id < 0)
            return false;
        if (id == id_recv && recv_at < recv.size()) {
            replay_recv(recv[recv_at++], ctx, base);
            return true;
        }
        if (id == id_select && select_at < select.size()) {
            replay_select(select[select_at++], ctx, base);
            return true;
        }
        return false;
    }
};

NetReplay *net_replay()
{
    static NetReplay *one = is_client() && *setting("BF_ROUTE_NET_REPLAY") ? new NetReplay(setting("BF_ROUTE_NET_REPLAY"))
                                                                           : nullptr;
    return one;
}

// The client's frames: what the renderer is given from one Present to the next.
struct ClientRoute {
    std::mutex lock;
    bf_route::Hash render; // this frame's draws, clears and viewports, in their order
    bf_route::Hash imports; // what the imports the main loop's thread called in this frame answered
    uint32_t draws = 0, clears = 0, viewports = 0, off_main = 0, import_calls = 0;
    std::FILE *trace = nullptr; // BF_ROUTE_TRACE: each import call of the main loop's thread
    uint32_t trace_frames = 0;
    std::vector<uint64_t> hashes;
    std::FILE *detail = nullptr;
    std::FILE *part = nullptr;
    uint32_t wanted = 0;
    uint32_t skip = 0, skipped = 0; // BF_ROUTE_CLIENT_SKIP: the first frames are not in the route

    ClientRoute()
    {
        wanted = uint32_t(std::atoi(setting("BF_ROUTE_CLIENT_FRAMES")));
        skip = uint32_t(std::atoi(setting("BF_ROUTE_CLIENT_SKIP")));
        if (*setting("BF_ROUTE_CLIENT_DETAIL"))
            detail = std::fopen(setting("BF_ROUTE_CLIENT_DETAIL"), "wb");
        if (detail)
            std::fputs("frame\tturn\trender\tdraws\tclears\tviewports\toff_main\tlink_broken\twaited_ms\tclock\t"
                       "imports\timport_calls\tquiet_ms\tquiet_timeouts\tquiet_stale\tnet_misses\tnet_held_ms\n",
                       detail);
        if (*setting("BF_ROUTE_TRACE")) {
            trace = std::fopen(setting("BF_ROUTE_TRACE"), "wb");
            trace_frames = *setting("BF_ROUTE_TRACE_FRAMES") ? uint32_t(std::atoi(setting("BF_ROUTE_TRACE_FRAMES")))
                                                             : 0xFFFFFFFFu;
            if (trace)
                std::fputs("frame\tturn\timport\tlr\tr3\n", trace);
        }
        part = std::fopen((std::string(setting("BF_ROUTE_CLIENT_FILE")) + ".part").c_str(), "wb");
        unsigned on;
        uint64_t ours, generated;
        Route::counters(on, ours, generated);
        if (part)
            std::fprintf(part, "# swapped_on %u\n", on);
    }

    // size bytes of guest memory at address, as 64 bit words. An address outside guest memory hashes as one word.
    void memory(const uint8_t *base, uint32_t address, uint32_t size)
    {
        if (address < 0x40000 || uint64_t(address) + size > 0xFFFF0000ull) {
            render.word(0xFFFFFFFFu);
            return;
        }
        uint64_t words[64];
        const uint8_t *from = guest(base, address);
        for (uint32_t at = 0; at < size; at += sizeof words) {
            const uint32_t n = size - at < sizeof words ? size - at : uint32_t(sizeof words);
            std::memset(words, 0, sizeof words);
            std::memcpy(words, from + at, n);
            for (uint32_t i = 0; i < (n + 7) / 8; ++i)
                render.value = (render.value ^ words[i]) * 0x100000001B3ull;
        }
    }

    // What each hooked call puts into the frame's hash: its arguments by the renderer's own list (calls.inc of
    // native-x-renderer), one general register slot each from r3, "dev" not hashed. A float argument (a name
    // with a '.') is in f1 and still takes the slot of its general register, so the stencil of ClearF is r8 and
    // r7 is no argument there. A register past the last argument is never hashed: it holds what earlier code
    // left (task T-0186). A pointer is hashed by the bytes behind it, never by its address.
    //   call                 number  arguments                                  hashed
    //   DrawIndexedVertices  0       dev prim baseVertex startIndex indexCount  r4 r5 r6 r7
    //   DrawVertices         1       dev prim startVertex vertexCount           r4 r5 r6
    //   DrawVerticesUP       2       dev prim vertexCount data stride           r4 r5 r7 [r6]
    //   ClearF               9       dev flags rect color .z stencil            r4 f1 r8 [r5] [r6]
    //   SetViewport          16      dev viewport                               [r4]
    // Every draw also hashes the shader constants of the device. [rN]: the bytes behind rN, when it is not 0.
    static constexpr int kDrawVertices = 1; // native_x_renderer::Call::kDrawVertices

    void call(int kind, int call, PPCContext &ctx, const uint8_t *base)
    {
        if (!kind)
            return;
        std::lock_guard<std::mutex> held(lock);
        off_main += !t_main;
        render.word(uint32_t(call));
        const uint32_t device = ctx.r3.u32;
        switch (kind) {
        case 1: // dev prim baseVertex startIndex indexCount, or dev prim startVertex vertexCount
        case 4: // dev prim vertexCount data stride
            ++draws;
            render.word(ctx.r4.u32);
            render.word(ctx.r5.u32);
            if (kind == 1) {
                render.word(ctx.r6.u32);
                if (call != kDrawVertices)
                    render.word(ctx.r7.u32);
            } else {
                render.word(ctx.r7.u32);
                const uint64_t size = uint64_t(ctx.r5.u32) * ctx.r7.u32;
                memory(base, ctx.r6.u32, uint32_t(size < 0x10000 ? size : 0x10000));
            }
            memory(base, device + 1920, 4096); // the vertex shader constants: 256 vectors of 4 floats
            memory(base, device + 6016, 4096); // the pixel shader constants
            break;
        case 2: { // dev flags rect color .z stencil: z in f1 (the slot of r7), stencil in r8
            ++clears;
            render.word(ctx.r4.u32);
            const float z = float(ctx.f1.f64);
            uint32_t bits;
            std::memcpy(&bits, &z, 4);
            render.word(bits);
            render.word(ctx.r8.u32);
            render.word(uint32_t(ctx.r5.u32 != 0) | uint32_t(ctx.r6.u32 != 0) << 1); // which pointers are given
            if (ctx.r5.u32)
                memory(base, ctx.r5.u32, 16); // the rectangle
            if (ctx.r6.u32)
                memory(base, ctx.r6.u32, 16); // the color: four floats
            break;
        }
        case 3: // dev viewport: a D3DVIEWPORT9 of six words
            ++viewports;
            memory(base, ctx.r4.u32, 24);
            break;
        case 5: // dev params: the frame ends
            frame_done();
            break;
        default:
            break;
        }
    }

    // An import the main loop's thread called: its number and what it answered in r3. Not in the frame's hash.
    void import(int id, PPCContext &ctx)
    {
        if (!t_main)
            return;
        std::lock_guard<std::mutex> held(lock);
        ++import_calls;
        imports.word(uint32_t(id));
        imports.word(ctx.r3.u32);
        if (trace && number() < trace_frames)
            std::fprintf(trace, "%zu\t%llu\t%s\t%08X\t%08X\n", number(),
                         static_cast<unsigned long long>(g_turns.load()), bf_route_import_names[id],
                         uint32_t(ctx.lr), ctx.r3.u32);
    }

    // The number of the frame being made, from the client's first Present, the skipped ones included.
    size_t number() const
    {
        return size_t(skipped) + hashes.size();
    }

    // At a Present, with the lock held.
    void frame_done()
    {
        bf_route::Hash all;
        all.wide(render.value);
        all.word(draws);
        all.word(clears);
        all.word(viewports);
        LinkMemory *link = link_memory();
        if (detail) {
            using ull = unsigned long long;
            const NetReplay *replay = net_replay();
            std::fprintf(detail, "%zu\t%llu\t%016llX\t%u\t%u\t%u\t%u\t%llu\t%llu\t%s\t", number(),
                         ull(g_turns.load()), ull(render.value), draws, clears, viewports, off_main,
                         ull(link ? link->broken.load() : 0), ull(link ? link->waited_ms.load() : 0),
                         wall_clock().c_str());
            std::fprintf(detail, "%016llX\t%u\t%llu\t%llu\t%llu\t%llu\t%llu\n", ull(imports.value), import_calls,
                         ull(threads().quiet_ms.load()), ull(threads().quiet_timeouts.load()),
                         ull(threads().quiet_stale.load()), ull(replay ? replay->misses.load() : 0),
                         ull(replay ? replay->held_ms.load() : 0));
        }
        render = bf_route::Hash();
        imports = bf_route::Hash();
        draws = clears = viewports = off_main = import_calls = 0;
        if (skipped < skip) { // a frame before the route's first: in the detail table only
            ++skipped;
            return;
        }
        if (part) {
            unsigned on;
            uint64_t ours, generated;
            Route::counters(on, ours, generated);
            std::fprintf(part, "%zu\t%016llX\t%llu\t%llu\n", hashes.size(), static_cast<unsigned long long>(all.value),
                         static_cast<unsigned long long>(ours), static_cast<unsigned long long>(generated));
            std::fflush(part);
        }
        hashes.push_back(all.value);
        if (hashes.size() >= wanted)
            end();
    }

    [[noreturn]] void end()
    {
        uint64_t ours, generated;
        unsigned on;
        Route::counters(on, ours, generated);
        int code = generated ? 4 : 0; // the generated body of a function that is on ran: the run shows nothing
        if (LinkMemory *link = link_memory())
            link->client_done.store(~0ull); // the server goes on alone
        if (part)
            std::fclose(part);
        if (trace)
            std::fclose(trace);
        if (detail) {
            for (int i = 0; i < bf_swap_count; ++i)
                std::fprintf(detail, "# swap 0x%08X %s %llu\n", bf_swap_addresses[i], bf_swap_active[i] ? "on" : "off",
                             static_cast<unsigned long long>(__atomic_load_n(&bf_swap_ours[i], __ATOMIC_RELAXED)));
            std::fprintf(detail, "# generated_while_ours_on %llu\n", static_cast<unsigned long long>(generated));
            std::fclose(detail);
        }
        if (!code) {
            std::FILE *file = std::fopen(setting("BF_ROUTE_CLIENT_FILE"), "wb");
            if (!file)
                std::_Exit(5);
            std::fprintf(file, "# bf_route 1\n# route %s\n# swapped_on %u\n# ours_calls %llu\n",
                         setting("BF_ROUTE_NAME"), on, static_cast<unsigned long long>(ours));
            for (size_t i = 0; i < hashes.size(); ++i)
                std::fprintf(file, "%zu\t%016llX\n", i, static_cast<unsigned long long>(hashes[i]));
            std::fprintf(file, "# end %zu\n", hashes.size());
            if (std::fclose(file))
                code = 5;
        }
        std::fflush(nullptr);
        std::_Exit(code);
    }
};

ClientRoute *client_route()
{
    static ClientRoute *one = is_client() && *setting("BF_ROUTE_CLIENT_FILE") ? new ClientRoute : nullptr;
    return one;
}

} // namespace

// The bots' clock in the route build's copy of bots.cpp.
int64_t bf_route_nanoseconds()
{
    return int64_t(now() * (1000000000 / kFrequency));
}

extern "C" unsigned long long bf_route_timebase()
{
    return now();
}

REX_EXTERN(bf_route_random)
{
    // NetDll_XNetRandom(caller, buffer, size)
    const uint32_t buffer = ctx.r4.u32, size = ctx.r5.u32;
    for (uint32_t i = 0; i < size; ++i)
        store8(base, buffer + i, uint8_t(mix(0x19430000ull + g_random.fetch_add(1)) >> 32));
    ctx.r3.u64 = 0;
}

REX_EXTERN(bf_route_system_time)
{
    if (!ctx.r3.u32)
        return;
    const uint64_t time = kEpoch + now() / (kFrequency / 10000000);
    for (uint32_t i = 0; i < 8; ++i)
        store8(base, ctx.r3.u32 + i, uint8_t(time >> (56 - 8 * i)));
}

// A call of an import by the generated code (bf_route_imports.cpp of route.py), before the import runs. True when
// the route made the call itself (the network replay).
extern "C" bool bf_route_import_enter(int id, PPCContext &ctx, uint8_t *base)
{
    if (Threads::on())
        threads().enter(id, uint32_t(ctx.lr));
    if (t_main)
        if (NetReplay *replay = net_replay())
            if (replay->call(id, ctx, base))
                return true;
    return Threads::on() && threads().timed(id, ctx, base);
}

// A call of an import by the generated code (bf_route_imports.cpp of route.py), after the import ran.
extern "C" void bf_route_import(int id, PPCContext &ctx)
{
    if (Threads::on())
        threads().leave(id, ctx);
    if (ClientRoute *client = client_route())
        client->import(id, ctx);
}

// A call of an XDK Direct3D entry point the renderer hooks (bf_route_render.h).
void bf_route_render(int kind, int call, PPCContext &ctx, uint8_t *base)
{
    if (ClientRoute *client = client_route())
        client->call(kind, call, ctx, base);
}

REX_EXTERN(sub_82397278)
{
    t_main = true;
    const uint64_t turn = g_turns.load() + 1;
    link_before_turn(turn);
    if (Threads::on())
        threads().quiet();
    if (!g_time.load())
        g_time.store(kFirstTurn);
    else
        g_time.fetch_add(kPeriod);
    g_turns.fetch_add(1);
    __imp__sub_82397278(ctx, base);
    link_after_turn(turn);
}

REX_EXTERN(sub_82651F68)
{
    // A second read by the timer's wait in one turn: the wait spins on a clock that stands still.
    if (t_main && uint32_t(ctx.lr) == kTimerWaitRead) {
        thread_local uint32_t timer = 0;
        thread_local uint64_t turn = 0;
        if (timer == ctx.r3.u32 && turn == g_turns.load())
            g_time.fetch_add(kPeriod / 4);
        timer = ctx.r3.u32;
        turn = g_turns.load();
    }
    __imp__sub_82651F68(ctx, base);
}

REX_EXTERN(sub_827E43E8)
{
    if (t_main) {
        for (uint32_t from : kTimerSleepReturns) {
            if (uint32_t(ctx.lr) != from)
                continue;
            const uint32_t ms = ctx.r3.u32 ? ctx.r3.u32 : 1;
            g_time.fetch_add(uint64_t(ms) * (kFrequency / 1000));
            ctx.r3.u64 = 0;
            return;
        }
    }
    __imp__sub_827E43E8(ctx, base);
}

REX_EXTERN(sub_82412778)
{
    bf_route::Hash input;
    for (double value : {ctx.f1.f64, ctx.f2.f64, ctx.f3.f64}) {
        uint64_t bits;
        std::memcpy(&bits, &value, 8);
        input.wide(bits);
    }
    input.word(ctx.r5.u32);
    __imp__sub_82412778(ctx, base);
    if (!t_main || !*setting("BF_ROUTE_FILE") || is_client())
        return;
    bf_route::State state;
    if (bf_route_game_state(ctx, base, state))
        route().tick(base, state, input);
}
