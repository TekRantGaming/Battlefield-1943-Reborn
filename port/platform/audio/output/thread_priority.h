// Platform audio (task T-0246, row K04 of docs/move-0487.md): the threads the sound depends on at high priority.
//
// SDK 0.12 of Reborn 0.4.8.7 (`rex::kernel::bf::RaiseAudioThreadPriority`, kernel/apu.cpp, 0.4.8.6.1, issues 113
// and 126) raises the audio worker that runs the game's render callback and EA's mixer thread (Reborn's
// ea_mixer_ready.cpp calls it there), which decodes the game's sounds too. On the console those had hardware threads of
// their own; on a PC with 4 cores and the frame rate unlimited the mixer missed its 5 ms ticks at normal priority.
//
// Windows: THREAD_PRIORITY_HIGHEST on the calling thread. Linux: the calling thread's nice value -10, where the user
// may lower it (else it stays as it is). BF_AB_AUDIO_PRIORITY=0 leaves every thread as it is. One log line for each
// call, as the SDK writes it.
//
// Reborn 0.4.8.12: a normal user of Linux may not lower the nice value (RLIMIT_NICE is 0), so every log said
// "refused". The program can give a second way, asked only then: Reborn's is SDL's SDL_SetLinuxThreadPriority, which
// asks RealtimeKit (`rex::kernel::bf::SetThreadNiceFallback`, called by its ea_mixer_ready.cpp).
#pragma once

#include <string>

namespace bf::platform::audio {

// What a call did, for the log line and the tests.
enum class PriorityResult {
    raised,   // the thread runs at high priority now
    raised_by_fallback,  // Linux: the system said no, the program's own way did it
    refused,  // the system said no (Linux without the right to lower the nice value)
    left,     // BF_AB_AUDIO_PRIORITY=0, or a system with no rule here
};

// Raises the calling thread. `what` names it in the log line.
PriorityResult raise_audio_thread_priority(const char *what);

// The second way on Linux: gives the thread of that id (gettid) the nice value, true when it did. Null: none. On
// Windows it is kept and never asked.
using NiceFallback = bool (*)(long long thread_id, int nice);
void set_thread_nice_fallback(NiceFallback fallback);

// The SDK's log line of a call: "audio: <what> at high priority", with " (nice -10 through RealtimeKit)" when the
// fallback did it or ": refused by the system, left at normal" when refused, or
// "audio: <what> left at normal priority (BF_AB_AUDIO_PRIORITY=0)" when switched off.
std::string audio_priority_line(const char *what, PriorityResult result, bool switched_off);

// Where the lines go (the binding gives its log); none by default.
void set_audio_priority_log(void (*log)(const std::string &line));

}  // namespace bf::platform::audio
