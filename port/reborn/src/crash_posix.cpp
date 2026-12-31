// The fatal signal hook of Reborn 0.4.8.7's crash reports on Linux and macOS (bf/reborn/crash.h). Task T-0243.

#if !defined(_WIN32)

#include <bf/reborn/crash.h>
#include <bf/reborn/log_sink.h>

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>

#include <pthread.h>
#include <unistd.h>

namespace
{

constexpr std::array kReporterSignals = {SIGSEGV, SIGILL, SIGBUS, SIGFPE, SIGABRT};
constexpr unsigned kWatchdogSeconds = 15; // SDK 0.12: its report's 10 s and 5 more
constexpr auto kDrainTime = std::chrono::milliseconds(500);

std::atomic<rex::platform::FatalSignalHook> g_hook{nullptr};
std::once_flag g_installed;

[[noreturn]] void die_by_default(int signal_number)
{
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    sigaction(signal_number, &action, nullptr);
    sigset_t unblock;
    sigemptyset(&unblock);
    sigaddset(&unblock, signal_number);
    pthread_sigmask(SIG_UNBLOCK, &unblock, nullptr);
    raise(signal_number);
    _exit(128 + signal_number);
}

void reporter(int signal_number, siginfo_t *info, void *signal_context)
{
    rex::platform::ReportFatalSignal(signal_number, info, signal_context);
    die_by_default(signal_number);
}

void install()
{
    for (const int signal_number : kReporterSignals)
    {
        struct sigaction current{};
        if (sigaction(signal_number, nullptr, &current) != 0 || current.sa_handler != SIG_DFL)
            continue; // someone else's: left alone, as SDK 0.12 does
        struct sigaction action{};
        action.sa_sigaction = reporter;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&action.sa_mask);
        sigaction(signal_number, &action, nullptr);
    }
}

} // namespace

void rex::platform::SetFatalSignalHook(FatalSignalHook hook)
{
    g_hook.store(hook);
    std::call_once(g_installed, install);
}

void rex::platform::ReportFatalSignal(int signal_number, siginfo_t *info, void *signal_context)
{
    // The watchdog first, so a hook or the drain that waits on a lock the crashed thread held cannot keep the process
    // alive (a dedicated server would never end and never be started again).
    struct sigaction watchdog{};
    watchdog.sa_handler = SIG_DFL;
    sigemptyset(&watchdog.sa_mask);
    sigaction(SIGALRM, &watchdog, nullptr);
    alarm(kWatchdogSeconds);
    if (FatalSignalHook hook = g_hook.exchange(nullptr))
    {
        hook(signal_number, info, signal_context);
        rex::DrainLogFile(kDrainTime);
    }
}

#endif
