// A developer's tool: writes down what the game asks of its sound decoder and what it gets, so that
// port/platform/audio/sounds/tests can play the same again without the game and compare every sample.
//
//   BF_DEV_SOUND_CAPTURE=<file>       on, in a developers' build
//   BF_DEV_SOUND_CAPTURE_MB=<number>  where it stops, 600 by default
//
// The file holds sounds of the game: it never goes into the repository. Its layout is in
// port/platform/audio/sounds/tests/capture.h.
#pragma once

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace bf::app
{

class SoundCapture
{
public:
    static SoundCapture *get(); // null while it is off

    void created(std::uint32_t decoder, std::uint32_t channels);
    // `decoder` has given `count` samples into `buffer`, both the game's objects. The chunk was in `slot` of the
    // decoder's queue.
    void decoded(const std::uint8_t *base, std::uint32_t decoder, std::uint32_t slot, std::uint32_t buffer,
                 std::uint32_t count);
    void queued(const std::uint8_t *base, std::uint32_t decoder, std::uint32_t slot, std::uint32_t chunk,
                std::uint32_t end, std::uint32_t goes_on, std::uint32_t start, std::uint32_t seek);

private:
    SoundCapture(std::FILE *file, std::uint64_t most);
    void write(const void *data, std::size_t size);
    void event(std::uint32_t kind, std::uint32_t decoder, std::uint32_t a, std::uint32_t b, std::uint32_t c,
               std::uint32_t d, std::uint32_t e, std::uint32_t bytes);
    std::uint32_t blob(const std::uint8_t *data, std::uint32_t size);

    std::mutex mutex_;
    std::FILE *file_;
    std::uint64_t most_, written_ = 0;
    std::unordered_map<std::uint64_t, std::uint32_t> blobs_;
    std::vector<std::int16_t> samples_;
};

} // namespace bf::app
