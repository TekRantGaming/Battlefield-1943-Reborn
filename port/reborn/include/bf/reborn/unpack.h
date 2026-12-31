// Gzip data unpacked, as the game's archives have it (docs/r2d/platform.md, "Loading").
//
// Reborn unpacked an archive whole, by miniz, to take one picture or one height out of it: 101 MB for the 0.6 MB of a
// minimap. Here a file is read and unpacked only as far as somebody needs it, straight into its place, and by an unpacker
// that takes three quarters of miniz's time.
//
// Reborn's code calls it by patches/0060-archives-as-far-as-needed.patch. Any thread may.
#pragma once

#include <bf/reborn/large_reads.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace bf::reborn
{

// Raw deflate data (RFC 1951) from `in` into `out`, which has room for `room` bytes. How many bytes it is unpacked, or
// -1 when the data is broken, or kNoRoom when it was good until `out` was full. Ends early once `needed` bytes are there.
// Reads nothing outside of `in` and writes nothing outside of `out`, whatever the data is.
inline constexpr std::int64_t kNoRoom = -2;
std::int64_t unpack_deflate(const std::uint8_t *in, std::size_t size, std::uint8_t *out, std::size_t room,
                            std::size_t needed = SIZE_MAX);

// All that a gzip member holds.
bool unpack_gzip(const std::uint8_t *data, std::size_t size, std::vector<std::uint8_t> &out);

// A file that is read from its beginning, as far as it is needed.
class FileFront
{
  public:
    explicit FileFront(const std::filesystem::path &file);
    std::size_t size() const { return size_; } // of the whole file, 0 when it cannot be read
    // The first bytes of the file: those that were asked for, and perhaps more.
    const std::uint8_t *data() const { return data_.get(); }
    std::size_t there() const { return there_; }
    // Reads on until the first `count` bytes are there. False: the file is shorter, or it cannot be read.
    bool have(std::size_t count);

  private:
    LargeReads file_;
    std::unique_ptr<std::uint8_t[]> data_; // of the whole file's size: a page that nothing was read into costs nothing
    std::size_t size_ = 0, there_ = 0;
};

// The first `needed` bytes of what a gzip member holds, `size` bytes from byte `at` of the file on. The file is read as
// far as the unpacking goes. `out` may get a few bytes more, and has fewer when the member does not hold so many.
bool unpack_gzip(FileFront &file, std::size_t at, std::size_t size, std::vector<std::uint8_t> &out, std::size_t needed);

} // namespace bf::reborn
