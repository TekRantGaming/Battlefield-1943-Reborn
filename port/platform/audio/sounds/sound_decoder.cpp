// Decodes one sound of the game, as its mixer asks for the samples. See sound_decoder.h.
#include "sound_decoder.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace bf::audio::sounds {

namespace {

constexpr std::int32_t kFrame = std::int32_t(kFrameSamples);
constexpr std::int32_t kHeldBack = 192;  // a frame's own samples start this far into what the decoder gives for it
constexpr std::int32_t kLeadIn = 384;    // what the game leaves out where a sound begins

std::int64_t now_ns()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::int32_t first_sample(const Chunk &chunk)
{
    return chunk.start + (chunk.goes_on ? 0 : kLeadIn);
}

}  // namespace

SoundDecoder::SoundDecoder(FrameDecoders &decoders, std::uint32_t channels, FramesAhead *ahead)
    : decoders_(decoders), ahead_(ahead), streams_((channels + 1) / 2)
{
    for (std::uint32_t i = 0; i < streams_.size(); ++i) {
        streams_[i].channels = std::min(channels - 2 * i, 2u);
        streams_[i].job = take_job();
        streams_[i].job->channels = streams_[i].channels;
    }
}

SoundDecoder::~SoundDecoder()
{
    for (Stream &stream : streams_) {
        if (stream.ahead)
            FramesAhead::drop(*stream.job);
        if (stream.decoder)
            decoders_.give_back(stream.decoder);
        give_back(stream.job);
    }
}

SoundDecoder::Faults SoundDecoder::take_faults()
{
    const Faults faults = faults_;
    faults_ = {};
    return faults;
}

void SoundDecoder::decode(const Chunk &chunk, const Chunk &next, std::uint32_t count, std::uint8_t *to,
                          std::uint32_t stride)
{
    if (left_ <= 0)
        begin(chunk);
    const std::uint32_t some = std::min(count, std::uint32_t(std::max(left_, 0)));
    std::uint8_t *plane = to;
    for (Stream &stream : streams_) {
        for (std::uint32_t done = 0; done < some;)
            done += read(stream, next, at_ + std::int32_t(done), some - done, plane + done * 4, stride);
        for (std::uint32_t c = 0; c < stream.channels; ++c, plane += stride)
            std::memset(plane + some * 4, 0, (count - some) * 4);
    }
    if (ahead_)
        for (Stream &stream : streams_)
            begin_next(stream);
    at_ += std::int32_t(some);
    left_ -= std::int32_t(some);
    if (left_ <= 0 && !next.data)
        dry_since_ = now_ns();
}

void SoundDecoder::begin(const Chunk &chunk)
{
    ++chunk_;
    at_ = first_sample(chunk) + kHeldBack;
    left_ = chunk.data ? chunk.end - chunk.start : 0;
    if (left_ <= 0)
        return;
    // The last samples of the chunk before may have sent a stream here already.
    for (Stream &stream : streams_)
        if (stream.chunk != chunk_ || stream.data != chunk.data)
            open(stream, chunk, chunk_);
    if (dry_since_ && chunk.goes_on)
        faults_.gap_ms = std::max(faults_.gap_ms, (now_ns() - dry_since_) / 1000000);
    dry_since_ = 0;
}

void SoundDecoder::open(Stream &stream, const Chunk &chunk, std::uint64_t number)
{
    const std::uint32_t index = std::uint32_t(&stream - streams_.data());
    const std::int32_t first = std::max(first_sample(chunk), 0) / kFrame;
    if (stream.ahead) {  // cannot be: only a frame that will be asked for is handed over
        FramesAhead::finish(*stream.job);
        stream.ahead = false;
    }
    stream.data = chunk.data;
    stream.chunk = number;
    stream.frames_before = stream.frame + 1;
    stream.frame = first - 1;
    stream.reader.open(chunk.data, index, chunk.seek_table, std::uint32_t(first));
    const int rate = FrameReader::sample_rate(chunk.data, index);
    if (rate && rate != stream.sample_rate) {
        if (stream.decoder)
            decoders_.give_back(stream.decoder);
        stream.decoder = decoders_.take(rate, int(stream.channels));
        stream.sample_rate = rate;
    }
}

// Shows the next frame of the chunk the stream reads. False: it has none.
bool SoundDecoder::decode_frame(Stream &stream)
{
    if (stream.ahead) {
        FramesAhead::finish(*stream.job);
        stream.ahead = false;
        show_next(stream);
        return true;
    }
    if (!stream.decoder)
        return false;
    const std::uint32_t size = stream.reader.next(stream.decoder->input());
    if (!size)
        return false;
    stream.job->decoder = stream.decoder;
    stream.job->size = size;
    stream.job->run();
    show_next(stream);
    return true;
}

void SoundDecoder::show_next(Stream &stream)
{
    ++stream.frame;
    stream.job->shown ^= 1;
    faults_.frames += !stream.job->good;
}

// Hands the frame behind the shown one to the thread, if the chunk has one and samples of it will be asked for.
void SoundDecoder::begin_next(Stream &stream)
{
    if (stream.ahead || !stream.decoder || stream.chunk != chunk_ || (stream.frame + 1) * kFrame >= at_ + left_)
        return;
    const std::uint32_t size = stream.reader.next(stream.decoder->input());
    if (!size)
        return;
    stream.job->decoder = stream.decoder;
    stream.job->size = size;
    stream.ahead = true;
    ahead_->hand_over(*stream.job);
}

// Writes up to `count` samples from `at` of the chunk's frames on, and says how many.
std::uint32_t SoundDecoder::read(Stream &stream, const Chunk &next, std::int32_t at, std::uint32_t count,
                                 std::uint8_t *to, std::uint32_t stride)
{
    const std::int32_t frame = at / kFrame, within = at % kFrame;
    std::uint32_t some = std::min(count, std::uint32_t(kFrame - within));

    while (stream.chunk == chunk_ && stream.frame < frame && decode_frame(stream)) {
    }
    bool there = stream.chunk == chunk_ && stream.frame == frame;
    if (!there && within < kHeldBack) {
        // Behind the chunk's last frame: its last samples are the first ones of the next chunk's first frame.
        some = std::min(some, std::uint32_t(kHeldBack - within));
        if (stream.chunk == chunk_ && stream.frame + 1 == frame && next.data) {
            open(stream, next, chunk_ + 1);
            if (!decode_frame(stream))
                for (auto &plane : stream.job->samples[std::size_t(stream.job->shown)])
                    plane.fill(0);
        }
        there = stream.chunk == chunk_ + 1 && stream.frames_before == frame;
    }
    for (std::uint32_t c = 0; c < stream.channels; ++c, to += stride) {
        if (there)
            std::memcpy(to, stream.job->samples[std::size_t(stream.job->shown)][c].data() + within, some * 4);
        else
            std::memset(to, 0, some * 4);
    }
    return some;
}

}  // namespace bf::audio::sounds
