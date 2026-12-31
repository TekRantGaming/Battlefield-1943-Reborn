// Decodes one sound of the game, as its mixer asks for the samples.
//
// The game's mixer plays a sound in chunks: it queues one or more, then asks for some samples at a time (256 at most),
// always of the chunk that is first in its queue. On the Xbox 360 a sound chip decoded beside the processor into rings
// of memory, and the game's class for it (821AFC70 to 821B0F08) fed those rings and watched them. Here a chunk's frames are
// decoded when their samples are due, or one frame before that by a thread beside the mixer (frames_ahead.h).
//
// How samples lie in the frames: a frame's own 512 samples start 192 into what the decoder gives for it, and end 192 into
// what it gives for the next one. The chunks are cut between a frame's own samples. So sample 0 of a chunk that goes on is
// sample 192 of what its frames give, and the last 192 of a chunk come with the first frame of the one behind it. A sound
// leads in with 384 samples that are not played: sample 0 of a chunk that begins one is sample 576.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "frame_decoder.h"
#include "frame_reader.h"
#include "frames_ahead.h"

namespace bf::audio::sounds {

// A chunk in the queue of the game's mixer.
struct Chunk {
    const std::uint8_t *data = nullptr;        // null: there is none
    const std::uint8_t *seek_table = nullptr;  // or null
    std::int32_t start = 0, end = 0;           // the samples to play
    bool goes_on = false;                      // it goes on with the chunk before it; false: a sound begins
};

class SoundDecoder {
public:
    // `ahead` decodes the frames that come next; null: every frame when it is due.
    SoundDecoder(FrameDecoders &decoders, std::uint32_t channels, FramesAhead *ahead = nullptr);
    ~SoundDecoder();
    SoundDecoder(const SoundDecoder &) = delete;
    SoundDecoder &operator=(const SoundDecoder &) = delete;

    // The next `count` samples of `chunk`, never more than it has left, as floats in the game's byte order: channel c at
    // `to` + c * `stride` bytes. `next` is the chunk queued behind it, if it is there yet. What cannot be read is silent.
    void decode(const Chunk &chunk, const Chunk &next, std::uint32_t count, std::uint8_t *to, std::uint32_t stride);

    // What went wrong since the last call.
    struct Faults {
        std::uint32_t frames = 0;   // that could not be decoded
        std::int64_t gap_ms = 0;    // a chunk that goes on came so long after the end of the one before it
    };
    Faults take_faults();

private:
    // One or two channels, coded together.
    struct Stream {
        FrameReader reader;
        FrameDecoder *decoder = nullptr;
        int sample_rate = 0;
        std::uint32_t channels = 0;
        const std::uint8_t *data = nullptr;  // the chunk that is read
        std::uint64_t chunk = 0;             // its number, as chunk_
        std::int32_t frame = 0;              // the frame that is shown, counted from its chunk's first
        std::int32_t frames_before = 0;      // how many the chunk before it had
        FrameJob *job = nullptr;             // its samples, and the next frame
        bool ahead = false;                  // the next frame is with the thread
    };

    void begin(const Chunk &chunk);
    void open(Stream &stream, const Chunk &chunk, std::uint64_t number);
    bool decode_frame(Stream &stream);
    void begin_next(Stream &stream);
    void show_next(Stream &stream);
    std::uint32_t read(Stream &stream, const Chunk &next, std::int32_t at, std::uint32_t count, std::uint8_t *to,
                       std::uint32_t stride);

    FrameDecoders &decoders_;
    FramesAhead *ahead_;
    std::vector<Stream> streams_;
    std::uint64_t chunk_ = 0;    // the number of the chunk that is played, from 1
    std::int32_t at_ = 0;        // the next sample, counted in the chunk's frames
    std::int32_t left_ = 0;      // of the chunk
    std::int64_t dry_since_ = 0; // when the last chunk ended with none behind it, in ns; 0: it did not
    Faults faults_;
};

}  // namespace bf::audio::sounds
