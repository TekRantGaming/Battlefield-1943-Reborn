// A developer's tool: writes down what the game asks of its sound decoder and what it gets. See sound_capture.h.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv and fopen
#endif

#include "sound_capture.h"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

#include "platform/audio/sounds/tests/capture.h"
#include "reborn_net.h"

namespace
{

namespace cap = bf::audio::sounds::capture;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

// A small number for each thread that calls, in the upper half of an event's first word.
uint32_t this_thread()
{
    static std::atomic<uint32_t> threads{0};
    thread_local const uint32_t number = threads++;
    return number << 16;
}

uint32_t word(const uint8_t *base, uint32_t address)
{
    const uint8_t *p = base + address;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

} // namespace

namespace bf::app
{

SoundCapture *SoundCapture::get()
{
    static SoundCapture *one = [] {
        const char *path = std::getenv("BF_DEV_SOUND_CAPTURE");
        std::FILE *file = path && *path && reborn_net().developer ? std::fopen(path, "wb") : nullptr;
        if (!file)
            return static_cast<SoundCapture *>(nullptr);
        const char *most = std::getenv("BF_DEV_SOUND_CAPTURE_MB");
        bf::runtime::write_log(bf::runtime::LogLevel::info, "BF dev: the sound decoder's work goes to {}", path);
        return new SoundCapture(file, uint64_t(most ? std::atoi(most) : 600) << 20);
    }();
    return one;
}

SoundCapture::SoundCapture(std::FILE *file, uint64_t most) : file_(file), most_(most)
{
    std::setvbuf(file, nullptr, _IOFBF, 4 << 20);
}

void SoundCapture::write(const void *data, std::size_t size)
{
    if (!file_)
        return;
    std::fwrite(data, 1, size, file_);
    written_ += size;
}

void SoundCapture::event(uint32_t kind, uint32_t decoder, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e,
                         uint32_t bytes)
{
    if (file_ && written_ > most_)
    {
        std::fclose(file_);
        file_ = nullptr;
        bf::runtime::write_log(bf::runtime::LogLevel::info, "BF dev: the sound capture is full");
    }
    const cap::Event event{kind, decoder, a, b, c, d, e, bytes};
    write(&event, sizeof event);
    if (kind == cap::kCreate && file_)
        std::fflush(file_);
}

// The number of a piece of the game's sound data, written at its first use. The same bytes have one number.
uint32_t SoundCapture::blob(const uint8_t *data, uint32_t size)
{
    uint64_t hash = 14695981039346656037ull ^ size;
    for (uint32_t i = 0; i < size; ++i)
        hash = (hash ^ data[i]) * 1099511628211ull;
    const auto [at, fresh] = blobs_.try_emplace(hash, uint32_t(blobs_.size() + 1));
    if (fresh)
    {
        event(cap::kBlob, 0, at->second, 0, 0, 0, 0, size);
        write(data, size);
    }
    return at->second;
}

void SoundCapture::created(uint32_t decoder, uint32_t channels)
{
    std::lock_guard<std::mutex> lock(mutex_);
    event(cap::kCreate, decoder, channels | this_thread(), 0, 0, 0, 0, 0);
}

void SoundCapture::queued(const uint8_t *base, uint32_t decoder, uint32_t slot, uint32_t chunk, uint32_t end,
                          uint32_t goes_on, uint32_t start, uint32_t seek)
{
    const uint32_t streams = (base[decoder + 46] + 1u) / 2;
    uint32_t size = 0, packets = 0;
    for (uint32_t i = 0; i < streams; ++i)
    {
        const uint32_t part = word(base, chunk + size) >> 2;
        size += part;
        packets += (part + 2047) / 2048;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const uint32_t data = blob(base + chunk, size);
    // A seek table: an offset per stream, then a number of 1 to 5 bytes per packet. Its size is not written down
    // anywhere, so all it can take goes along.
    const uint32_t table = seek ? blob(base + seek, streams * 4 + packets * 5) : 0;
    event(cap::kQueue, decoder, slot | (goes_on ? 256 : 0) | this_thread(), start, end, data, table, 0);
}

void SoundCapture::decoded(const uint8_t *base, uint32_t decoder, uint32_t slot, uint32_t buffer, uint32_t count)
{
    const uint32_t channels = base[decoder + 46];
    const uint32_t floats = word(base, buffer + 4), stride = word(base, buffer + 12) & 0xFFFF;
    std::lock_guard<std::mutex> lock(mutex_);
    samples_.resize(std::size_t(channels) * count);
    for (uint32_t c = 0; c < channels; ++c)
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t bits = word(base, floats + (stride * c + i) * 4);
            float value;
            std::memcpy(&value, &bits, sizeof value);
            samples_[std::size_t(c) * count + i] = std::int16_t(std::lrint(value * 32768.0f));
        }
    event(cap::kDecode, decoder, slot | this_thread(), count, count, 0, channels, uint32_t(samples_.size() * 2));
    write(samples_.data(), samples_.size() * 2);
}

} // namespace bf::app

// A chunk goes into a decoder's queue: (decoder, chunk, end, goes on, start, seek table, a byte, the chunk's size).
REX_EXTERN(__imp__sub_82183A28);
REX_HOOK_RAW(sub_82183A28)
{
    bf::app::SoundCapture *to = bf::app::SoundCapture::get();
    constexpr uint32_t kDecode = 0x821B0F08; // the decoder of the game's XMA sounds; it has others
    if (to && word(base, ctx.r3.u32 + 20) == kDecode)
    {
        const uint32_t decoder = ctx.r3.u32, slot = base[decoder + 47];
        if (word(base, decoder + word(base, decoder + 36) + slot * 24 + 12) == 0) // else the queue is full
            to->queued(base, decoder, slot, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32 & 0xFF, ctx.r7.u32, ctx.r8.u32);
    }
    __imp__sub_82183A28(ctx, base);
}
