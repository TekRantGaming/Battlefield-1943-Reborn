// The Christmas event's own files, in data/christmas beside the program. The game may stand in a folder of any name, so
// a path is never made into a string of the PC's code page: that throws for a letter the page does not have, which on a
// thread ends the game. (The program asks Windows for UTF-8; Windows 10 knows that since 1903.)
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bf::render::event {

std::filesystem::path event_folder();
// All of a file, nothing when it cannot be read.
std::vector<uint8_t> read_file(const std::filesystem::path& path);
// A path for the log, in UTF-8.
std::string path_text(const std::filesystem::path& path);

}  // namespace bf::render::event
