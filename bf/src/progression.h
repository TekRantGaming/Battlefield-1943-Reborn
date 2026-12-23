// The original game's progression on our dedicated servers: its ranks, stamps, postcards and points (progression.cpp).
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace bf1943 {

// A file the server's game opens: where our copy of a progression file is ("BFPROG:\persistence\mp_awards.dbx"), or ""
// for every other path. `path` as the game asks for it. (level_variants.cpp, the file opens.)
std::string ProgressionFile(const std::string& path, const std::filesystem::path& game, const std::filesystem::path& user);

}  // namespace bf1943
