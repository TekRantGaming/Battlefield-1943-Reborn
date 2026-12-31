// How busy the PC was in a long frame, and what the game's threads did, for the line of it in the log (bind_render_times.h).
// A thread of the game that stands still for a tenth of a second waited for another one, or Windows gave it no processor
// because other programs had them all. Without these numbers the line cannot say which. The thread that swaps is one of the
// job scheduler's and waits for the main thread, so both are needed.
//
// The PC's numbers cost 20 millionths of a second to ask for. So they are noted every 60 ms only, by the thread that shows
// the pictures, and a long frame is compared with the last note before it. It is then a little longer than the frame.
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "renderer/sync/src/stood.h"

namespace bf::app::render
{

// All of the PC's processors, since a note that is at least as old as asked.
struct Load
{
    double ms = 0.0;                // 0: not known
    double busy = 0.0, ours = 0.0;  // parts of all processors, 0 to 1. `ours`: of this program
    std::uint32_t processors = 0;
};
void note_load();
Load load_since(double ms);
std::string load_text(const Load &load);

// The game's main thread and those of its job scheduler. The calling thread is one of them from now on, by its name.
void add_game_thread(const std::string &name);
constexpr std::uint32_t kGameThreads = 8;
// What each of them did since the call before, in milliseconds.
struct GameThread
{
    bool known = false; // there is one, and it has not ended
    float ran = 0.0f; // it had a processor
    float stood[std::uint32_t(bf::sync::StoodFor::kCount)] = {};
    // Its longest wait that ended: for what, how long after the end it ran again, and the system's number of the thread that
    // ended it (0: its time was up).
    float longest = 0.0f, late = 0.0f;
    std::uint32_t longest_for = 0, by = 0;
};
using GameThreads = std::array<GameThread, kGameThreads>;
// From one thread at a time, once in each frame of the game.
GameThreads game_threads();
// Of a frame of `ms`. `swaps`: the one that ended the frame, and `code_ms`: the part of it that the line has as the game's
// code. "without a processor" is the time in which a thread neither ran nor stood for anything of these.
std::string game_threads_text(const GameThreads &threads, double ms, std::uint32_t swaps, double code_ms);
// That time of all of them together.
double without_processor(const GameThreads &threads, double ms, std::uint32_t swaps, double code_ms);
// Which of them the calling thread is, kGameThreads for none.
std::uint32_t game_thread_number();

// The name of a thread of this program by the system's number of it, without the game's number behind it.
std::string name_of_thread(std::uint32_t number);

} // namespace bf::app::render
