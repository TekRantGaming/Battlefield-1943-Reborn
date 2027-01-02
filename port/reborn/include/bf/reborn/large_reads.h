// A file that is read from its front in large calls, and by turns on a disk that seeks (disk_turn.h).
//
// std::ifstream of Microsoft's library asks Windows for 4 KB at a time, however much it was asked for, and Windows
// brings 128 KB at a time from the disk then. With calls of 1 to 8 MB it brings one to two megabytes at a time. Four
// files at once, 239 MB, in the middle of four rounds on the PC of these tests: from its SSD 215 ms with streams and
// 105 with large calls, out of Windows' memory 84 and 16, and 195 and 55 ms of a processor. A hard disk seeks for each
// piece when several threads read.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <vector>

namespace bf::reborn
{

class LargeReads
{
  public:
    // `turns`: false for a thread that is behind the game (cache_keeper.h). Its reads wait for all others at Windows, and
    // whoever waits for its turn would wait with it.
    explicit LargeReads(const std::filesystem::path &file, bool turns = true);
    std::size_t size() const { return size_; } // of the whole file, 0 when it cannot be read
    // Whoever reads as far as it needs asks for so much at least.
    std::size_t piece() const;
    // The next bytes of the file. False: it has fewer, or it cannot be read.
    bool read(void *to, std::size_t bytes);

  private:
    struct Close
    {
        void operator()(std::FILE *file) const { std::fclose(file); }
    };
    std::unique_ptr<std::FILE, Close> file_;
    std::shared_ptr<const std::vector<std::uint8_t>> kept_; // a level that the disk did not take (level_making.h)
    std::size_t at_ = 0;                                    // in it
    std::filesystem::path name_;
    std::size_t size_ = 0;
    bool by_turns_ = false, small_calls_ = false;
};

} // namespace bf::reborn
