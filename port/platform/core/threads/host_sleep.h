// Platform core, threads group (task T-0251): a host sleep as SDK 0.12 of Reborn 0.4.8.7 sleeps
// (rex::platform::SleepFor and AlertableSleep of threading_win.cpp and threading_posix.cpp).
//
// Windows: a high resolution waitable timer of the calling thread, with no spin at the end (Reborn's patch of
// 29 Nov 2026). When the timer cannot be made, set or waited on, a plain Sleep or SleepEx of whole milliseconds,
// as SDK 0.12 falls back. Linux: nanosleep again after a signal until the time is over. An alertable sleep on
// Linux needs the runtime's own wake of a thread, so it is not here: the runtime gives it.

#pragma once

#include <cstdint>

namespace bf::platform::threads {

// Sleeps us microseconds. 0 is a yield (SwitchToThread or sched_yield), as SDK 0.12's SleepFor.
void host_sleep_for_us(std::uint64_t us);

#if defined(_WIN32)
// Sleeps us microseconds, alertable: true when a host APC (QueueUserAPC) ended it, as SDK 0.12's
// AlertableSleep on Windows. 0 is SleepEx(0, TRUE).
bool host_alertable_sleep_for_us(std::uint64_t us);
#endif

// How many sleeps fell back to the plain Sleep since the start (SDK 0.12's SleepTimerFallbackCount). Always 0
// on Linux.
std::uint64_t host_sleep_timer_fallbacks();

}  // namespace bf::platform::threads
