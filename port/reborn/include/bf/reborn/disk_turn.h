// One reader after the other, for the game's files on a disk that seeks (src/disk_turn.cpp).
#pragma once

#include <cstddef>
#include <filesystem>

namespace bf::reborn
{

// Whether the files of this folder are read by turns: its disk seeks. Asks the system, so keep the answer.
bool reads_by_turns(const std::filesystem::path &folder);

// What one turn reads at most. The way of the arm to it takes an eighth of the time for this much.
inline constexpr std::size_t kDiskTurn = std::size_t(8) << 20;

// Held around a read. It waits until the readers that asked before are through. With `by_turns` false it does nothing.
// Nothing else may be waited for while it is held.
class DiskTurn
{
  public:
    explicit DiskTurn(bool by_turns);
    ~DiskTurn();
    DiskTurn(const DiskTurn &) = delete;
    DiskTurn &operator=(const DiskTurn &) = delete;

  private:
    const bool held_;
};

// How many hold a turn now or wait for one.
std::size_t disk_readers();

} // namespace bf::reborn
