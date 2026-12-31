// What asks the program from outside to end (bf/reborn/stop_signals.h).
#include "bf/reborn/stop_signals.h"

#include "platform/core/thread_name.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace bf::reborn
{
namespace
{

std::atomic<void (*)()> g_ask{nullptr};
std::atomic<std::uint32_t> g_done{0}; // 4 bytes: see port/app/src/waited_number.h

#if defined(_WIN32)

BOOL WINAPI on_console(DWORD what) // on a thread that Windows makes for it
{
    if (what != CTRL_C_EVENT && what != CTRL_BREAK_EVENT && what != CTRL_CLOSE_EVENT)
        return FALSE;
    bf::name_this_thread("BF Console");
    if (void (*const ask)() = g_ask.load())
        ask();
    if (what == CTRL_CLOSE_EVENT)
        g_done.wait(0);
    return TRUE;
}

#else

int g_pipe[2] = {-1, -1};

void on_signal(int)
{
    const int before = errno;
    [[maybe_unused]] const auto written = write(g_pipe[1], "", 1); // full: it is asked already
    errno = before;
}

void listen()
{
    bf::name_this_thread("BF Stop signal");
    for (char one;;)
    {
        const auto got = read(g_pipe[0], &one, 1);
        if (got == 1)
            g_ask.load()();
        else if (got == 0 || errno != EINTR)
            return;
    }
}

#endif

} // namespace

void hear_stop_signals(void (*ask)())
{
    if (g_ask.exchange(ask))
        return;
#if defined(_WIN32)
    SetConsoleCtrlHandler(on_console, TRUE);
#else
    if (pipe(g_pipe) != 0)
        return;
    for (const int end : g_pipe)
        fcntl(end, F_SETFD, FD_CLOEXEC); // not for the programs that this one starts
    fcntl(g_pipe[1], F_SETFL, O_NONBLOCK);
    std::thread(listen).detach();
    struct sigaction action = {};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_ONSTACK | SA_RESTART;
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
#endif
}

void stop_signals_done()
{
    g_done.store(1);
    g_done.notify_all();
}

} // namespace bf::reborn
