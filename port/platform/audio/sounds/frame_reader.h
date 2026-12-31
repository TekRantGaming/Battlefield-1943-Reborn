// Finds the coded frames of one stream in a chunk of the game's sound data.
//
// A chunk ("EXm0" to EA's mixer) holds a part for each two channels of the sound, one behind the other. A part is
//   4 bytes    its size with this head in the upper 30 bits, the sample rate in the lower 2 (24, 32, 44.1, 48 kHz)
//   packets    of 2048 bytes; the last one ends with its last frame, on 4 bytes
// and a packet (XMA2, all numbers from the high bit down)
//   6 bits     how many frames begin in it
//   15 bits    the bit after this head where the first of them begins; 16352 and more: none does
//   3 bits     1
//   8 bits     packets of other streams that follow, 0 here; 255: no frame begins in this packet
//   16352 bits of frames, that run on from packet to packet
// and a frame its length in 15 bits (these and the last bit counted), its 512 samples, and one bit that is 0 behind
// the last frame that begins in a packet.
//
// A seek table tells how many frames begin in each packet: an offset of 32 bits for each stream, from the table's
// start, then a number of 1 to 5 bytes for each packet.
#pragma once

#include <cstdint>

namespace bf::audio::sounds {

class FrameReader {
public:
    // Goes to a frame of a chunk's stream, counted from the chunk's first. `seek_table` may be null. False: the chunk
    // has no such frame.
    bool open(const std::uint8_t *chunk, std::uint32_t stream, const std::uint8_t *seek_table, std::uint32_t frame);
    // Writes the next frame as FrameDecoder::input wants it and gives its size. 0: no frame is left.
    std::uint32_t next(std::uint8_t *to);

    // The sample rate the chunk's part names.
    static int sample_rate(const std::uint8_t *chunk, std::uint32_t stream);

private:
    static constexpr std::uint32_t kPacketBytes = 2048, kHeadBytes = 4;
    static constexpr std::uint32_t kDataBytes = kPacketBytes - kHeadBytes, kDataBits = kDataBytes * 8;
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;

    static const std::uint8_t *part_of(const std::uint8_t *chunk, std::uint32_t stream);
    std::uint32_t byte(std::uint32_t packet, std::uint32_t at) const;
    std::uint32_t length() const;
    void to_packet(std::uint32_t packet);
    void step(std::uint32_t length, bool more);

    const std::uint8_t *packets_ = nullptr;
    std::uint32_t size_ = 0;     // of all packets, in bytes
    std::uint32_t packet_ = 0;   // where the next frame begins
    std::uint32_t bit_ = kNone;  // and its bit behind the packet's head
};

}  // namespace bf::audio::sounds
