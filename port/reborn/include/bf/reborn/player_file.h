// The player's own files: the settings, with their name, the key of their career and the code that brings their protected
// name back, and the achievements. What is lost there is gone for good, so
// - a file is written beside its place, to the disk, and put there whole. A full disk, a program that ends or a PC that
//   loses its power leaves the file as it was;
// - nobody waits for the disk. A slider in the menu saves the settings at each step, and a hard disk takes 50 ms for one,
//   a busy one seconds. While a file goes to the disk, NTFS lets a rename over it wait too;
// - a file that is there and cannot be read now, because another program holds it, is not taken for a missing one. Who
//   takes it for one writes a new player over the old one;
// - a file that is there and holds no text, as a version before this one could leave it when the PC lost its power, is not a
//   new player either. Each start keeps a copy of what it read, <file>.before, and that one counts then.
//
// Reborn's settings come here by patches/0050-settings-file-whole.patch, the achievements from achievements.cpp.
#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace bf::reborn
{

enum class PlayerFile
{
    read,
    missing,
    held, // there, and it could not be read
};

// What was saved last, also when it is not on the disk yet. Waits up to two seconds for a program that holds the file,
// once in a run: a file that is held for longer does not hold up every read of the start.
PlayerFile read_player_file(const std::filesystem::path &file, std::string &text);

// Keeps the text and returns. A thread writes it as write_player_file does. Of several texts for one file that come while
// the disk is busy it writes the last.
void save_player_file(const std::filesystem::path &file, std::string_view text);

// Waits until everything that was saved is written: before the program ends, and before it starts another one that reads
// these files. False when that took longer.
bool finish_player_files(std::chrono::milliseconds patience);

// Here and now. The text takes this system's line ends, as a text file of the C library does. False: the file is as it
// was, and the log says why (the first time).
bool write_player_file(const std::filesystem::path &file, std::string_view text);

// A finished file takes the place of another one, or of none, in one step. A scanner looks at what was just written, and nobody
// can put it anywhere meanwhile: so it is tried for up to two seconds. False: `fresh` is still there, and `error` says why.
bool put_in_place(const std::filesystem::path &fresh, const std::filesystem::path &file, std::error_code &error);
// This program's number, for the name of such a file: two programs that use one folder write beside each other then.
unsigned own_process();

// The system writes what a file holds seconds later. A PC that loses its power in between keeps a file of the right size
// that is full of zeros. Waits until the bytes are on the disk. False: the file could not be opened for that, as one that a
// running program is made of, or the disk said no.
bool to_the_disk(const std::filesystem::path &file);

// The same for the name that a file has got by a rename: on Linux the folder holds it, on Windows the file's own flush
// brings the disk's journal with it, and in that every rename before.
void name_to_the_disk(const std::filesystem::path &file);

namespace testing
{
extern std::size_t disk_room;                // so many bytes fit on the disk
extern std::chrono::milliseconds disk_takes; // so long it takes for a file
extern std::vector<std::filesystem::path> *on_disk; // what was brought there, in its order
}

} // namespace bf::reborn
