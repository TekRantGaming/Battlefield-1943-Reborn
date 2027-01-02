// Files that the program makes itself out of the game's, and that the game's own code then reads: a map that is built, a
// server's ranks and medals. That code believes what it reads. A map whose archive is broken ends the game while it loads,
// and at each later start again, for its name and its size are right.
//
// So whoever makes such files writes down what they are, and whoever is about to give them to the game looks whether they
// still are that. What broke them does not matter: a power cut, a full disk, a cleaning program, an older version.
#pragma once

#include <filesystem>
#include <optional>
#include <vector>

namespace bf::reborn
{

// Reads the files again and writes the size and the checksum of each into `note`, which lies in their folder or above it.
// False: one of them, or the note, could not be had. Then there is no note.
bool note_whole(const std::filesystem::path &note, const std::vector<std::filesystem::path> &files);

// The same for a map: every archive in the folder of this one, and what else was made with it, its picture for the pause
// menu. The note is `archive`.whole.
bool note_level(const std::filesystem::path &archive, const std::vector<std::filesystem::path> &others = {});

// Whether there is a note and every file that it names is as it was. Reads them all: some 15 ms for a map, and the game
// finds them in memory after it.
bool still_whole(const std::filesystem::path &note);
bool level_whole(const std::filesystem::path &archive);

// The same, for whoever mends only what is broken: the files that are not as they were. Nothing: there is no note.
struct Looked
{
    std::vector<std::filesystem::path> named;  // all that the note has
    std::vector<std::filesystem::path> broken; // of them
};
std::optional<Looked> look_at_level(const std::filesystem::path &archive);

} // namespace bf::reborn
