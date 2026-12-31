// Which part of a start took the time (src/start_parts.cpp).
//
// The window's thread names the part that begins. One that takes longer than its patience is told in the log while it
// still stands, and again when it is over, with what was going on meanwhile. A quick start leaves one line.
#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <string>

namespace bf::reborn
{

// The next part begins and the one before it is over. `name` stays as it is, a text of the program. Patience 0: a part
// that takes what it takes, as the player's own time in the menus does.
void start_part(const char *name, std::chrono::milliseconds patience = std::chrono::milliseconds(2000));
// Whose disk is looked at, asked once: the game's files and the player's own.
void start_disks(const std::filesystem::path &game, const std::filesystem::path &player);
// The last part is over. The parts of the whole start stand in one line of the log, and nothing is watched any more.
void start_through();

// Held around a read of a large piece. A part that stands names the one that has been under way for longest, and one
// that is over the one that took longest. Costs nothing behind the start.
class ReadUnderWay
{
  public:
    ReadUnderWay(const std::filesystem::path &file, std::size_t bytes);
    ~ReadUnderWay();
    ReadUnderWay(const ReadUnderWay &) = delete;
    ReadUnderWay &operator=(const ReadUnderWay &) = delete;

  private:
    int place_ = -1;
};

// For the tests: the last text that was told of a part, and how many were.
struct StartTold
{
    int slow = 0;
    std::string last;
};
StartTold start_told();

} // namespace bf::reborn
