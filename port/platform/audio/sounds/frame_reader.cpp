// Finds the coded frames of one stream in a chunk of the game's sound data. See frame_reader.h. The game does the same
// for the Xbox's sound chip in 821B0458 (a chunk's part and its first frame) and 821B0670 (over a frame).
#include "frame_reader.h"

#include <algorithm>
#include <cstring>

namespace bf::audio::sounds {

namespace {

constexpr std::uint32_t kLengthBits = 15;
constexpr std::uint32_t kNoLength = (1u << kLengthBits) - 1;
// More than any chunk of the game has: a size beyond it is no size.
constexpr std::uint32_t kMostBytes = 64u << 20;

std::uint32_t word(const std::uint8_t *p)
{
    return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3];
}

// A number of a seek table, and past it.
std::uint32_t frames_of_packet(const std::uint8_t *&at)
{
    const std::uint32_t first = *at;
    if (first < 192) {
        at += 1;
        return first;
    }
    if (first < 240) {
        const std::uint32_t v = (first << 8 | at[1]) & 0x3FFF;
        at += 2;
        return v + 192;
    }
    if (first < 252) {
        const std::uint32_t v = (first << 16 | std::uint32_t(at[1]) << 8 | at[2]) & 0xFFFFF;
        at += 3;
        return v + 12480;
    }
    if (first < 255) {
        const std::uint32_t v = word(at) & 0x3FFFFFF;
        at += 4;
        return v + 786432 + 12480;
    }
    const std::uint32_t v = word(at + 1);
    at += 5;
    return v;
}

}  // namespace

const std::uint8_t *FrameReader::part_of(const std::uint8_t *chunk, std::uint32_t stream)
{
    for (; stream; --stream) {
        const std::uint32_t size = word(chunk) >> 2;
        if (size < kHeadBytes || size > kMostBytes)
            return nullptr;
        chunk += size;
    }
    const std::uint32_t size = word(chunk) >> 2;
    return size < kHeadBytes || size > kMostBytes ? nullptr : chunk;
}

int FrameReader::sample_rate(const std::uint8_t *chunk, std::uint32_t stream)
{
    static constexpr int kRates[4] = {24000, 32000, 44100, 48000};
    const std::uint8_t *part = part_of(chunk, stream);
    return part ? kRates[word(part) & 3] : 0;
}

bool FrameReader::open(const std::uint8_t *chunk, std::uint32_t stream, const std::uint8_t *seek_table,
                       std::uint32_t frame)
{
    bit_ = kNone;
    const std::uint8_t *part = part_of(chunk, stream);
    if (!part)
        return false;
    packets_ = part + kHeadBytes;
    size_ = (word(part) >> 2) - kHeadBytes;

    std::uint32_t packet = 0;
    if (seek_table) {
        const std::uint8_t *at = seek_table + word(seek_table + stream * 4);
        const std::uint32_t packets = (size_ + kPacketBytes - 1) / kPacketBytes;
        while (packet < packets) {
            const std::uint32_t frames = frames_of_packet(at);
            if (frame < frames)
                break;
            frame -= frames;
            ++packet;
        }
    }
    to_packet(packet);
    for (; frame && bit_ != kNone; --frame) {
        const std::uint32_t bits = length(), last = bit_ + bits - 1;
        if (bits)
            step(bits, byte(packet_, last >> 3) >> (7 - (last & 7)) & 1);
        else
            bit_ = kNone;
    }
    return bit_ != kNone;
}

std::uint32_t FrameReader::next(std::uint8_t *to)
{
    if (bit_ == kNone)
        return 0;
    const std::uint32_t bits = length();
    const std::uint32_t before = bit_ & 7;
    const std::uint32_t bytes = (before + bits + 7) >> 3;
    if (!bits) {
        bit_ = kNone;
        return 0;
    }
    // The frame's bytes, that may lie in two packets or three.
    std::uint32_t from = bit_ >> 3, packet = packet_, done = 0;
    while (done < bytes) {
        const std::uint32_t some = std::min(bytes - done, kDataBytes - from);
        const std::uint32_t place = packet * kPacketBytes + kHeadBytes + from;
        if (place + some > size_) {  // the data ends within the frame
            bit_ = kNone;
            return 0;
        }
        std::memcpy(to + 1 + done, packets_ + place, some);
        done += some;
        from = 0;
        ++packet;
    }
    const std::uint32_t behind = bytes * 8 - before - bits;
    to[0] = std::uint8_t(before << 5 | behind << 2);
    step(bits, to[bytes] >> behind & 1);
    return 1 + bytes;
}

// A byte of the frames, counted from the packet's first, also where it is in a later packet. 0 behind the end.
std::uint32_t FrameReader::byte(std::uint32_t packet, std::uint32_t at) const
{
    const std::uint32_t place = (packet + at / kDataBytes) * kPacketBytes + kHeadBytes + at % kDataBytes;
    return place < size_ ? packets_[place] : 0;
}

// The length of the frame at packet_ and bit_, 0 where there is none.
std::uint32_t FrameReader::length() const
{
    const std::uint32_t at = bit_ >> 3;
    const std::uint32_t three = byte(packet_, at) << 16 | byte(packet_, at + 1) << 8 | byte(packet_, at + 2);
    const std::uint32_t bits = three >> (24 - kLengthBits - (bit_ & 7)) & kNoLength;
    return bits <= kLengthBits || bits == kNoLength ? 0 : bits;
}

// To the first frame that begins in this packet or behind it.
void FrameReader::to_packet(std::uint32_t packet)
{
    for (; packet * kPacketBytes + kHeadBytes < size_; ++packet) {
        const std::uint32_t head = word(packets_ + packet * kPacketBytes);
        const std::uint32_t first = head >> 11 & 0x7FFF;
        if (first < kDataBits && (head & 0xFF) != 0xFF) {
            packet_ = packet;
            bit_ = first;
            return;
        }
    }
    bit_ = kNone;
}

void FrameReader::step(std::uint32_t length, bool more)
{
    bit_ += length;
    if (!more || bit_ >= kDataBits)
        to_packet(packet_ + 1);
}

}  // namespace bf::audio::sounds
