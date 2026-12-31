// Turns one coded frame of a sound into samples. FFmpeg does it in the program (ffmpeg/ffmpeg_decoder.cpp), a stand in
// in the host tests.
#pragma once

#include <cstdint>

namespace bf::audio::sounds {

constexpr std::uint32_t kFrameSamples = 512;  // of each channel

// A frame is at most 32766 bits long, which lie in 4097 bytes. Before them stands one that says how many bits to leave
// out at both ends, and FFmpeg wants 64 bytes behind them that it may read.
constexpr std::uint32_t kFrameInputBytes = 1 + 4097 + 64;

class FrameDecoder {
public:
    virtual ~FrameDecoder() = default;
    // Where the next frame goes (kFrameInputBytes): the byte with the bits to leave out (3 bits before the frame, 3
    // behind it, 2 free), then the frame.
    virtual std::uint8_t *input() = 0;
    // Decodes the `size` bytes there. A frame overlaps with the one before it, so frames come in their order. The
    // planes, one of kFrameSamples for each channel, stay until the next call. False: this was no frame.
    virtual bool decode(std::uint32_t size, const float *planes[2]) = 0;
};

// Opened decoders wait here between two sounds, since opening one takes about half a millisecond.
class FrameDecoders {
public:
    virtual ~FrameDecoders() = default;
    // One that knows of no frame yet, or null. The rate is 24000, 32000, 44100 or 48000, the channels 1 or 2.
    virtual FrameDecoder *take(int sample_rate, int channels) = 0;
    virtual void give_back(FrameDecoder *decoder) = 0;
};

}  // namespace bf::audio::sounds
