// The cache of a player, <user>/cache: the menu's fonts and pictures, music, the maps that are built out of the game's, the
// shaders. All of it is made once, and what is there is taken as it is. The system writes a file to the disk seconds after a
// program did, so a PC whose power goes in between keeps names whose files are full of zeros, and no later start would
// make them again: letters missing in the menu for good, a map that does not load.
//
// So a thread brings what is new to the disk every half minute, and a note in the cache lists what is there, with the size
// and the time of each file. When the PC has started anew since a run that did not come to its end, what the note does not
// know as it is now goes away and is made again. Nobody looks into a file, and nobody's clock
// counts. After a program that only crashed nothing is lost: Windows and Linux write its files all the same.
//
// What a version before this one left may be broken already, and no note says so. So the first start with this makes the
// letters, pictures and sounds anew, once. The old ones only step aside, into cache/bf1943-before, and what could not be
// made comes back from there in the same start, or in the next one when this one ends early.
//
// All of this holds for the files that cache_list.h names, and for no other. Where the cache lies is a setting, and anybody
// may lay a file into it: whatever is not on the list is not read, not written and never taken away. The shaders, the maps
// that are built and a server's ranks have checksums and look after themselves. One of these goes here all the same: the
// store of the shaders when it begins with zeros, for its reader takes that for an empty one. The player's own files are not here
// (player_file.h).
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace bf::reborn
{

// Before anything reads the cache. `busy`: asked before each look, the look waits while it says yes.
void keep_cache(const std::filesystem::path &cache, bool (*busy)());

// Before the program makes what is missing in the cache out of the installed game: takes aside what a version without this
// left there. Nothing is touched when the game cannot be read or the disk has no room for both, then the next start asks again.
void renew_cache(const std::filesystem::path &game);
// Everything is made that can be: the old files that have no new one come back, the others go for good.
void cache_renewed();

// At the program's end, when nothing writes into the cache any more. Waits for the last look, but no longer than this.
void leave_cache(std::chrono::milliseconds patience);

// Whether the run before this one had no end of its own, as keep_cache found it: the program fell, or the PC did.
bool program_fell();
// Whether it left a report of a crash in this folder, too: not when somebody ended it from outside, or the PC went off.
bool program_crashed(const std::filesystem::path &reports);

// For a cache whose files came whole from another one of this version (split_screen.cpp), before a program uses it: a note, where
// there is none, so that nobody takes them for an earlier version's.
void note_lent_cache(const std::filesystem::path &cache);
// Whether a file or folder at the top of a cache is the keeper's own, and stays out of what is lent.
bool keepers_own(const std::filesystem::path &name);

// This thread's work waits for the game's, at the processors, and on Windows at the disk too. False: no longer (Windows).
void behind_the_game(bool behind);

namespace testing
{
extern std::string pc_start; // which start of the PC this is, instead of asking the system
// A look now. False: something could not be brought to the disk, or no look came in this time.
bool look_at_cache(std::chrono::milliseconds patience = std::chrono::seconds(20));
void fall_with_cache();      // the program ends here, without a last look
std::size_t taken_away();    // files, by the last keep_cache
std::size_t left_alone();    // files beside them that are not ours, by the last keep_cache that looked for broken ones
std::string this_pc_start(); // as the system says it
extern std::uint64_t cache_room; // what the disk has left, instead of asking the system. 0: ask it
bool same_pc_start(const std::string &a, const std::string &b);
}

} // namespace bf::reborn
