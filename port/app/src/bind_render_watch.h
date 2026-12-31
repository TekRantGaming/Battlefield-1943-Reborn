// The watch over long stops (bind_render_watch.cpp).
#pragma once

#include <cstdint>
#include <string>

namespace bf::app::render
{

struct PhaseClock;

enum class Watched : std::uint32_t
{
    kOurs, // the thread that plays the game's calls into the session
    kGame, // the game's thread that swaps
    kShow, // the thread that shows the pictures
    kTick, // a server's thread that runs its ticks
    kCount
};

// The calling thread ended a frame and begins the next. `phases`: where it says which part of a frame it is in.
void watch_frame(Watched who, std::uint64_t number, const PhaseClock *phases);
// The driver has the picture of the frame of this number from now on, or none any more: 0.
void watch_picture(std::uint64_t number);

// A server's tick begins, or it is over with all that Reborn does in it. Called by Reborn's code (patches/0040).
void watch_server_tick(bool begins);

// The function at an address of this program or of one of its libraries, from the .pdb beside the program. Any thread, slow.
std::string place_name(std::uint64_t address);

// The name of a part of a frame on that thread (bind_render_times.cpp).
const char *phase_name(Watched who, std::uint32_t phase);

} // namespace bf::app::render
