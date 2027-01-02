// The words for a player whose installed game is broken (docs/r2d/pc.md, "Files that a power cut would break").
//
// An archive of the game that a dead PC or a bad disk left full of zeros has no error of its own: the game waits for it
// behind a black or a loading picture without an end, or falls on a map. The setup would mend it, but nobody tells the player.
//
// Here the archives' own checksums are looked at when something is wrong already: the run before fell, or for 20 s the game
// neither drew a picture nor opened a file, or it stands in a load as long. Then the player gets the words that Reborn has for
// a disc that cannot be read, with the folder to rename. A slow disk alone never brings them, and a common start reads nothing.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace bf::reborn
{

// The first of the game's archives that is not as it was made, below this folder, or that nobody can read. Empty: all are
// good. They unpack to 771 MB, in about 3 s when they are in memory. `stop` ends it early, with no name.
std::string broken_game_file(const std::filesystem::path &game, const std::function<bool()> &stop = {});

// One of the archives, for whoever could not make something out of it: whether it is there and as it was made. Some 0.1 s.
bool whole_game_file(const std::filesystem::path &archive);

// The app: how the player is told, from any thread. Null at the app's end; then nobody is told any more.
void on_broken_game(std::function<void()> tell);
// Once the game is there, after keep_cache, which knows whether the run before fell.
void watch_game_files(const std::filesystem::path &game);
// A server has nobody to tell. When its run before crashed, its log says whether one of them is broken, and it goes on. One
// that was ended from outside, as a match's own server is each time, does not look: it costs 2 s, and 10 on a hard disk.
void look_after_a_crash(const std::filesystem::path &game, const std::filesystem::path &reports);

// The game drew a picture, or opened a file, or a map is made for it just now (level_making.h) and it opens none meanwhile.
// Any thread.
struct GameSigns
{
    std::atomic<std::uint32_t> pictures{0}, files{0}, makings{0};
};
inline GameSigns g_game_signs;
inline void note_game_picture() { g_game_signs.pictures.fetch_add(1, std::memory_order_relaxed); }
inline void note_game_file() { g_game_signs.files.fetch_add(1, std::memory_order_relaxed); }
inline void note_making() { g_game_signs.makings.fetch_add(1, std::memory_order_relaxed); }

namespace testing
{
// How the watch decides, without its thread and its clock. `ask` each 2 s.
class GameStands
{
  public:
    bool ask(std::chrono::milliseconds now, std::uint32_t pictures, std::uint32_t files, bool loads, std::uint32_t makings = 0);

  private:
    std::uint32_t pictures_ = 0, files_ = 0, makings_ = 0;
    std::chrono::milliseconds picture_{0}, file_{0};
};
} // namespace testing

} // namespace bf::reborn
