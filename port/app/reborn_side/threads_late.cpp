// Threads that get their first turn late, as on a PC that is full, in the developers' build and in tests alone.
//
//   BF_DEV_THREADS_LATE=<ms>          every thread of ours and of Reborn sleeps that long before it does anything
//   BF_DEV_THREADS_LATE=<ms>,<name>   the threads of that name alone ("50,BF Receive"), at the moment when they say it
//   BF_DEV_THREADS_LATE=<ms>,game     the game's own threads alone
//   BF_DEV_THREADS_LATE=<ms>,all      both, the game's own too
//   BF_DEV_THREADS_LATE_LOG=<file>    each thread that was held, added to the file: the process, ms since its first one, how
//                                     many so far, and the thread's name when it was held by that. A game and its server
//                                     may share one file. A run without lines there proves nothing
//
// On a quiet PC a thread runs some hundredths of a millisecond after it was made. Code that counts on that works for years
// and ends the program on a full one: the thread that receives for a socket looked itself up in a list, and by then the
// socket could be closed (docs/r2d/pause.md, "A fourth suspect").
//
// Nothing where a thread is made or named knows of this. Windows: std::thread asks the C library, and that asks CreateThread
// through its import table, which leads here. The game's threads (port/loader/start) ask from the program itself. A task of
// std::async runs in a pool of Windows' own and counts as one of ours. Linux: the program's own pthread_create stands before
// the C library's, and the game's threads come through the same door: they alone say how large their stack is.
//
// A test program has it by being linked with this file: port/runtime/build/late_threads.py, which the tests of the layer, the host
// and the sockets use for a second run each time.
#if defined(BF_REBORN_LAYER) && defined(BF_DEV_TOOLS)

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__linux__)
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#endif

namespace
{

struct Late
{
    std::chrono::milliseconds by{0};
    bool ours = false, games = false;
    std::string name; // these alone
};

// Read once, by whoever comes first: a thread can be made before this file's own statics are.
const Late &late()
{
    static const Late *const read = [] {
        auto *l = new Late;
        const char *const text = std::getenv("BF_DEV_THREADS_LATE");
        if (!text)
            return l;
        char *rest = nullptr;
        l->by = std::chrono::milliseconds(std::strtol(text, &rest, 10));
        const std::string who = rest && *rest == ',' ? rest + 1 : "";
        l->games = who == "all" || who == "game";
        l->ours = who.empty() || who == "all";
        if (!l->games && !l->ours)
            l->name = who;
        return l;
    }();
    return *read;
}

std::atomic<unsigned> g_held{0};

unsigned long process()
{
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<unsigned long>(getpid());
#endif
}

// Each line is written at once: a program that ends in the middle is what this is for.
void hold(const char *what)
{
    using Clock = std::chrono::steady_clock;
    static const Clock::time_point first = Clock::now();
    static std::FILE *const log = [] {
        const char *const name = std::getenv("BF_DEV_THREADS_LATE_LOG");
        return name && *name ? std::fopen(name, "a") : nullptr;
    }();
    const unsigned held = g_held.fetch_add(1, std::memory_order_relaxed) + 1;
    if (log)
    {
        std::fprintf(log, "%lu\t%.1f\t%u\t%s\n", process(), std::chrono::duration<double, std::milli>(Clock::now() - first).count(), held, what);
        std::fflush(log);
    }
    std::this_thread::sleep_for(late().by);
}

// How many it held, or a run in which it held nobody would count as a proof.
void tell()
{
    std::fprintf(stderr, "BF_DEV_THREADS_LATE: %u threads came %lld ms late\n", g_held.load(),
                 static_cast<long long>(late().by.count()));
    std::fflush(stderr);
}

} // namespace

#if defined(_WIN32)

namespace
{

decltype(&CreateThread) g_create = nullptr;

struct Begin
{
    LPTHREAD_START_ROUTINE start;
    void *argument;
};

DWORD WINAPI begin_late(void *self)
{
    const Begin begin = *static_cast<Begin *>(self);
    delete static_cast<Begin *>(self);
    hold("a thread");
    return begin.start(begin.argument);
}

HANDLE WINAPI create_late(SECURITY_ATTRIBUTES *security, SIZE_T stack, LPTHREAD_START_ROUTINE start, void *argument,
                          DWORD flags, DWORD *id)
{
    Begin *const begin = new Begin{start, argument};
    const HANDLE thread = g_create(security, stack, begin_late, begin, flags, id);
    if (!thread)
        delete begin;
    return thread;
}

// The task of a std::async (msvcp140.dll).
decltype(&CreateThreadpoolWork) g_work = nullptr;

struct Task
{
    PTP_WORK_CALLBACK run;
    void *argument;
};

void CALLBACK work_late(PTP_CALLBACK_INSTANCE instance, void *self, PTP_WORK work)
{
    const Task task = *static_cast<Task *>(self); // it stays: the pool may be asked for the same work again
    hold("a task");
    task.run(instance, task.argument, work);
}

PTP_WORK WINAPI create_work_late(PTP_WORK_CALLBACK run, void *argument, PTP_CALLBACK_ENVIRON environment)
{
    return g_work(work_late, new Task{run, argument}, environment);
}

// A thread that says its own name (port/platform/core/thread_name.h).
decltype(&SetThreadDescription) g_describe = nullptr;

HRESULT WINAPI describe_late(HANDLE thread, const wchar_t *name)
{
    const HRESULT result = g_describe(thread, name);
    const std::string &wanted = late().name;
    size_t same = 0;
    while (same < wanted.size() && name[same] == wchar_t(static_cast<unsigned char>(wanted[same])))
        ++same;
    if (GetThreadId(thread) == GetCurrentThreadId() && same == wanted.size() && !name[same])
        hold(wanted.c_str());
    return result;
}

// Every import of that name in a module calls `to` from now on.
int turn(HMODULE module, const char *name, void *to)
{
    if (!module)
        return 0;
    int turned = 0;
    auto *const base = reinterpret_cast<unsigned char *>(module);
    const auto *const nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY &where = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!where.VirtualAddress)
        return 0;
    for (auto *from = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + where.VirtualAddress); from->Name; ++from)
    {
        if (!from->OriginalFirstThunk)
            continue;
        const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(base + from->OriginalFirstThunk);
        auto *calls = reinterpret_cast<IMAGE_THUNK_DATA *>(base + from->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++calls)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) ||
                std::strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData)->Name,
                            name) != 0)
                continue;
            DWORD before = 0;
            if (!VirtualProtect(calls, sizeof(*calls), PAGE_READWRITE, &before))
                continue;
            calls->u1.Function = reinterpret_cast<ULONG_PTR>(to);
            VirtualProtect(calls, sizeof(*calls), before, &before);
            ++turned;
        }
    }
    return turned;
}

struct Install
{
    Install()
    {
        const Late &l = late();
        if (l.by.count() <= 0)
            return;
        // By name: a plain `= CreateThread` is read from the import table, and that leads here.
        const HMODULE system = GetModuleHandleW(L"kernel32.dll");
        g_create = reinterpret_cast<decltype(g_create)>(reinterpret_cast<void *>(GetProcAddress(system, "CreateThread")));
        g_describe = reinterpret_cast<decltype(g_describe)>(
            reinterpret_cast<void *>(GetProcAddress(system, "SetThreadDescription")));
        g_work = reinterpret_cast<decltype(g_work)>(
            reinterpret_cast<void *>(GetProcAddress(system, "CreateThreadpoolWork")));
        int turned = 0;
        if (l.ours)
            turned += turn(GetModuleHandleW(L"msvcp140.dll"), "CreateThreadpoolWork", reinterpret_cast<void *>(create_work_late));
        if (l.ours)
            for (const wchar_t *const module : {L"ucrtbase.dll", L"SDL3.dll"})
                turned += turn(GetModuleHandleW(module), "CreateThread", reinterpret_cast<void *>(create_late));
        if (l.games || (l.ours && !turned)) // a test program may have the C library in itself
            turned += turn(GetModuleHandleW(nullptr), "CreateThread", reinterpret_cast<void *>(create_late));
        if (!l.name.empty())
            turned += turn(GetModuleHandleW(nullptr), "SetThreadDescription", reinterpret_cast<void *>(describe_late));
        std::fprintf(stderr, "BF_DEV_THREADS_LATE: %d doors turned\n", turned);
        std::atexit(tell);
    }
};
const Install g_install;

} // namespace

#elif defined(__linux__)

namespace
{

struct Begin
{
    void *(*start)(void *);
    void *argument;
};

void *begin_late(void *self)
{
    const Begin begin = *static_cast<Begin *>(self);
    delete static_cast<Begin *>(self);
    hold("a thread");
    return begin.start(begin.argument);
}

struct Install
{
    Install()
    {
        if (late().by.count() > 0)
            std::atexit(tell);
    }
};
const Install g_install;

} // namespace

extern "C" int pthread_create(pthread_t *thread, const pthread_attr_t *wishes, void *(*start)(void *), void *argument) noexcept
{
    static const auto real =
        reinterpret_cast<int (*)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *)>(dlsym(RTLD_NEXT, "pthread_create"));
    const Late &l = late();
    if (l.by.count() <= 0 || !(wishes ? l.games : l.ours))
        return real(thread, wishes, start, argument);
    Begin *const begin = new Begin{start, argument};
    const int result = real(thread, wishes, begin_late, begin);
    if (result)
        delete begin;
    return result;
}

// A thread that says its own name (port/platform/core/thread_name.h). The kernel keeps 15 letters.
extern "C" int pthread_setname_np(pthread_t thread, const char *name) noexcept
{
    static const auto real = reinterpret_cast<int (*)(pthread_t, const char *)>(dlsym(RTLD_NEXT, "pthread_setname_np"));
    const int result = real(thread, name);
    const Late &l = late();
    if (l.by.count() > 0 && !l.name.empty() && pthread_equal(thread, pthread_self()) && l.name.substr(0, 15) == name)
        hold(name);
    return result;
}

#endif

#endif
