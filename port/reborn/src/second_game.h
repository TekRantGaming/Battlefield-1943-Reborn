// What a second game of ours on this PC is started with: the first one's words, and a folder with the first one's cache.
// Split screen (split_screen.cpp) and the main menu's scene (menu_scene.cpp) both use it.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bf::reborn::second_game
{

std::string variable(const char *name); // of the environment, empty when there is none
std::string utf8(const std::filesystem::path &path);

// This program's own words, without those that are for this window and this folder alone.
std::vector<std::string> words();
// The words that a hidden game with this folder begins with, after the ones above.
std::vector<std::string> hidden_words(const std::filesystem::path &folder);
// The variables of ours that both games take. All others of ours are for one program.
bool drops(const std::string &name);
// What a test names for the second game alone: <prefix><name> of this program's variables becomes BF_<name> there.
std::vector<std::pair<std::string, std::string>> told_by_test(std::string_view prefix);

// Whether the first game's unpacked files are whole, so that they can be lent.
bool unpacked(const std::filesystem::path &cache);
void lend_cache(const std::filesystem::path &from, const std::filesystem::path &to);

using Lines = std::map<std::string, std::string>;
Lines read_lines(const std::filesystem::path &file); // a settings file
void write_lines(const std::filesystem::path &file, const Lines &lines);
bool who_line(std::string_view key); // the player's name, account and career

} // namespace bf::reborn::second_game
