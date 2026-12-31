// The program started once more while it runs.
//
// A slow PC shows nothing for a while after a double click, so its player clicks again. Then two games ran from the
// same folder: both made all of the shaders, each took its two gigabytes, both menus played their music, and the one
// that ended last wrote its settings over the other's. SDK 0.12 can keep a program single, but Reborn does not ask for
// it.
//
// Now the second one brings the first one's window to the front and ends. It never leaves the player without a game: a
// first one that is ending is waited for, so the second reads the settings that it saved, and one that has no window or
// does not answer is waited for only so long. Programs with different folders for the player do not know of each other,
// a match's server, which has no window, takes no part in this, and whoever writes options on the command line gets a
// second program as before.
#pragma once

#include <chrono>
#include <filesystem>

namespace bf::reborn
{

// True: a program with this folder for the player runs already, its window is in front now, and this one is not needed.
// False: this one is the program of that folder from now on.
bool runs_already(const std::filesystem::path &player_folder,
                  std::chrono::milliseconds patience = std::chrono::seconds(20));

// This program is about to end, or to start itself again: the next one waits for its end and goes on then.
void give_way_to_the_next_start();

} // namespace bf::reborn
