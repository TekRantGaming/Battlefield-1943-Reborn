// See thread_priority.h.
#include "thread_priority.h"

#include <atomic>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace bf::platform::audio {

namespace {

std::atomic<void (*)(const std::string &)> g_log{nullptr};
std::atomic<NiceFallback> g_nice_fallback{nullptr};

constexpr int kAudioNice = -10;

bool switched_off()
{
    // Read once, as the SDK does (a static local there).
    static const bool off = [] {
        const char *v = std::getenv("BF_AB_AUDIO_PRIORITY");
        return v && std::strcmp(v, "0") == 0;
    }();
    return off;
}

}  // namespace

std::string audio_priority_line(const char *what, PriorityResult result, bool off)
{
    const std::string name = what ? what : "";
    if (off)
        return "audio: " + name + " left at normal priority (BF_AB_AUDIO_PRIORITY=0)";
    std::string line = "audio: " + name + " at high priority";
    if (result == PriorityResult::raised_by_fallback)
        line += " (nice " + std::to_string(kAudioNice) + " through RealtimeKit)";
    else if (result != PriorityResult::raised)
        line += ": refused by the system, left at normal";
    return line;
}

void set_thread_nice_fallback(NiceFallback fallback)
{
    g_nice_fallback.store(fallback);
}

void set_audio_priority_log(void (*log)(const std::string &line))
{
    g_log.store(log);
}

PriorityResult raise_audio_thread_priority(const char *what)
{
    const bool off = switched_off();
    PriorityResult result = PriorityResult::left;
    if (!off) {
#if defined(_WIN32)
        // The SDK's SetCurrentThreadPriority(kHighest) on Windows; it does not look at the result.
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        result = PriorityResult::raised;
#elif defined(__linux__)
        // The thread's own nice value (Linux keeps one for each thread), never SCHED_FIFO.
        const long long thread = syscall(SYS_gettid);
        result = PriorityResult::refused;
        if (setpriority(PRIO_PROCESS, static_cast<id_t>(thread), kAudioNice) == 0) {
            result = PriorityResult::raised;
        } else if (const NiceFallback fallback = g_nice_fallback.load()) {
            if (fallback(thread, kAudioNice))
                result = PriorityResult::raised_by_fallback;
        }
#else
        // The SDK says "refused" on a system it has no rule for.
        result = PriorityResult::refused;
#endif
    }
    if (void (*log)(const std::string &) = g_log.load())
        log(audio_priority_line(what, result, off));
    return result;
}

}  // namespace bf::platform::audio
