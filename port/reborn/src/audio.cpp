// The two places where Reborn's code talks to the sound.

#include <bf/reborn/audio.h>
#include <bf/reborn/log.h>

#include <atomic>
#include <string>

#include "platform/audio/output/thread_priority.h"

namespace
{
std::atomic<rex::audio::RenderReadyCheck> g_ready{nullptr};
std::atomic<void (*)()> g_mixer_tick{nullptr};

const bool g_priority_log = [] {
    bf::platform::audio::set_audio_priority_log(
        [](const std::string &line) { bf::reborn::log_line(bf::reborn::LogLevel::info, "apu", line); });
    return true;
}();
} // namespace

void rex::audio::NotifyGameMixerTick()
{
    if (const auto notify = g_mixer_tick.load(std::memory_order_acquire))
        notify();
}

void rex::audio::RaiseAudioThreadPriority(const char *what)
{
    bf::platform::audio::raise_audio_thread_priority(what);
}

void rex::kernel::bf::SetThreadNiceFallback(NiceFallback fallback)
{
    ::bf::platform::audio::set_thread_nice_fallback(fallback);
}

void rex::audio::SetRenderReadyCheck(RenderReadyCheck check)
{
    g_ready.store(check, std::memory_order_release);
}

rex::audio::RenderReadyCheck bf::reborn::render_ready_check()
{
    return g_ready.load(std::memory_order_acquire);
}

void bf::reborn::set_mixer_tick(void (*notify)())
{
    g_mixer_tick.store(notify, std::memory_order_release);
}
