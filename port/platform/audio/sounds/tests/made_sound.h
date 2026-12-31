// Sound data for the host tests: chunks as the game's are (frame_reader.h), with frames that hold only a number, and a
// frame decoder that turns such a number into samples that can be told apart.
#pragma once

#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

#include "../frame_decoder.h"

namespace bf::audio::sounds::made {

// Bits one after another, from the high bit down.
class Bits {
public:
    void put(std::uint32_t value, std::uint32_t count)
    {
        while (count--)
            bits_.push_back(value >> count & 1);
    }
    std::size_t size() const { return bits_.size(); }
    std::uint8_t operator[](std::size_t i) const { return i < bits_.size() ? bits_[i] : 0; }

private:
    std::vector<std::uint8_t> bits_;
};

constexpr std::uint32_t kDataBits = 16352;
constexpr std::uint32_t kLeast = 15 + 32 + 1;  // a frame's length, its number and its last bit

// A chunk of one or more streams. Stream s holds the frames first, first + 1, ... with the number (s << 24 | frame).
struct MadeChunk {
    std::vector<std::uint8_t> bytes, seek_table;
};

inline void put_word(std::vector<std::uint8_t> &to, std::uint32_t v)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        to.push_back(std::uint8_t(v >> shift));
}

inline MadeChunk make_chunk(std::mt19937 &random, std::uint32_t streams, std::uint32_t first, std::uint32_t frames,
                            std::uint32_t most_bits, std::uint32_t rate = 3)
{
    MadeChunk made;
    std::vector<std::vector<std::uint8_t>> tables;
    for (std::uint32_t s = 0; s < streams; ++s) {
        std::vector<std::uint32_t> lengths, begins;
        std::uint32_t total = 0;
        for (std::uint32_t f = 0; f < frames; ++f) {
            begins.push_back(total);
            lengths.push_back(kLeast + random() % (most_bits - kLeast + 1));
            total += lengths.back();
        }
        Bits data;
        for (std::uint32_t f = 0; f < frames; ++f) {
            data.put(lengths[f], 15);
            data.put(s << 24 | (first + f), 32);
            for (std::uint32_t left = lengths[f] - kLeast; left; --left)
                data.put(random() & 1, 1);
            // The last bit: whether another frame begins in the same packet.
            data.put(f + 1 < frames && begins[f + 1] / kDataBits == begins[f] / kDataBits, 1);
        }
        std::vector<std::uint8_t> part, table;
        const std::uint32_t packets = (total + kDataBits - 1) / kDataBits;
        for (std::uint32_t p = 0; p < packets; ++p) {
            std::uint32_t count = 0, at = 0x7FFF;
            for (std::uint32_t f = 0; f < frames; ++f)
                if (begins[f] / kDataBits == p) {
                    if (!count++)
                        at = begins[f] % kDataBits;
                }
            table.push_back(std::uint8_t(count));
            put_word(part, (count & 0x3F) << 26 | at << 11 | 1u << 8 | (count ? 0 : 0xFF));
            const std::uint32_t bytes = p + 1 < packets ? 2044 : ((total - p * kDataBits + 7) / 8 + 3) / 4 * 4;
            for (std::uint32_t b = 0; b < bytes; ++b) {
                std::uint8_t v = 0;
                for (std::uint32_t i = 0; i < 8; ++i)
                    v = std::uint8_t(v << 1 | data[std::size_t(p) * kDataBits + b * 8 + i]);
                part.push_back(v);
            }
        }
        put_word(made.bytes, std::uint32_t(part.size() + 4) << 2 | rate);
        made.bytes.insert(made.bytes.end(), part.begin(), part.end());
        tables.push_back(table);
    }
    std::uint32_t offset = streams * 4;
    for (const auto &table : tables) {
        put_word(made.seek_table, offset);
        offset += std::uint32_t(table.size());
    }
    for (const auto &table : tables)
        made.seek_table.insert(made.seek_table.end(), table.begin(), table.end());
    return made;
}

// The step (of 32768) of sample i of the frame with this number, in channel c of its stream.
inline std::int32_t made_step(std::uint32_t number, std::uint32_t c, std::uint32_t i)
{
    return std::int32_t((number * 512u + i + (number >> 24) * 7001u + c * 3001u) % 60000u) - 30000;
}

class MadeFrames final : public FrameDecoders {
public:
    struct Decoder final : FrameDecoder {
        int channels = 0, rate = 0;
        std::uint32_t frames = 0;
        std::uint8_t bytes[kFrameInputBytes] = {};
        float samples[2][kFrameSamples];

        std::uint8_t *input() override { return bytes; }
        bool decode(std::uint32_t size, const float *planes[2]) override
        {
            const std::uint32_t before = bytes[0] >> 5, behind = bytes[0] >> 2 & 7;
            const auto read = [this](std::uint32_t at, std::uint32_t count) {
                std::uint32_t v = 0;
                for (; count; --count, ++at)
                    v = v << 1 | (bytes[1 + at / 8] >> (7 - at % 8) & 1);
                return v;
            };
            const std::uint32_t length = read(before, 15);
            if (size * 8 != 8 + before + length + behind || length < kLeast)
                return false;
            const std::uint32_t number = read(before + 15, 32);
            ++frames;
            for (int c = 0; c < channels; ++c) {
                for (std::uint32_t i = 0; i < kFrameSamples; ++i)
                    samples[c][i] = float(made_step(number, std::uint32_t(c), i)) / 32767.0f;
                planes[c] = samples[c];
            }
            return true;
        }
    };

    FrameDecoder *take(int rate, int channels) override
    {
        auto *made = new Decoder;
        made->channels = channels;
        made->rate = rate;
        ++out;
        return made;
    }
    void give_back(FrameDecoder *decoder) override
    {
        --out;
        delete decoder;
    }

    int out = 0;  // taken and not given back
};

}  // namespace bf::audio::sounds::made
