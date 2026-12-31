// The two places where Reborn's code talks to the sound. Both may be called before the platform's audio starts.
#pragma once

namespace rex::audio
{

// True when the game's mixer has its next packet ready. The output group's worker reads it (render_ready_check).
using RenderReadyCheck = bool (*)();
void SetRenderReadyCheck(RenderReadyCheck check);

// SDK 0.12's two calls of Reborn 0.4.8.7 (rex/kernel/bf_audio.h there, K04 of docs/move-0487.md).
// The game's mixer finished a tick: a render callback waiting for it goes on. It calls what the output's worker
// gave set_mixer_tick, and does nothing before that.
void NotifyGameMixerTick();
// The calling thread to high priority, said in the log (platform/audio/output/thread_priority.h).
void RaiseAudioThreadPriority(const char *what);

} // namespace rex::audio

// SDK 0.12's own namespace of Reborn's calls. Code inside rex::kernel must write ::bf for ours.
namespace rex::kernel::bf
{
// Linux: how a thread gets its nice value when the system refuses it. Reborn 0.4.8.12 gives SDL's way, RealtimeKit.
using NiceFallback = bool (*)(long long tid, int nice);
void SetThreadNiceFallback(NiceFallback fallback);
} // namespace rex::kernel::bf

namespace bf::reborn
{
rex::audio::RenderReadyCheck render_ready_check();
// What NotifyGameMixerTick calls: the output's worker wakes a render callback that waits for the mixer.
void set_mixer_tick(void (*notify)());
} // namespace bf::reborn
