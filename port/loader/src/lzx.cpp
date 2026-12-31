// The LZX decoder of the loader (task T-0099). lzx.h says what it decodes. The bit reader keeps libmspack's
// order of reads (16 bit little endian words, read when fewer bits are left than a step needs, two zero bytes
// once past the end of the input), so a stream that ends early fails where ReXGlue's decoder fails.
#include "lzx.h"

#include <cstring>
#include <vector>

namespace bf::loader {
namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u32 kFrameSize = 32768;
constexpr int kMinMatch = 2;
constexpr int kNumChars = 256;
constexpr int kPrimaryLengths = 7;
constexpr int kSecondaryLengths = 249;
constexpr int kBlockVerbatim = 1;
constexpr int kBlockAligned = 2;
constexpr int kBlockUncompressed = 3;
constexpr int kBlockInvalid = 0;
constexpr int kMaxCodeBits = 16;
// Runs of the code length reader may write this far past the end of a table, as in the format's reference
// decoder; the next read of lengths then starts from those values.
constexpr int kLengthSafety = 64;
constexpr int kPretreeSymbols = 20;
constexpr int kMainSymbols = kNumChars + 290 * 8;
constexpr int kLengthSymbols = kSecondaryLengths + 1;
constexpr int kAlignedSymbols = 8;

constexpr u32 kPositionSlots[7] = {30, 32, 34, 36, 38, 42, 50};

int extra_bits(u32 slot)
{
    if (slot < 4)
        return 0;
    if (slot < 36)
        return static_cast<int>(slot / 2) - 1;
    return 17;
}

struct PositionBase {
    u32 base[290];
    PositionBase()
    {
        base[0] = 0;
        for (u32 i = 1; i < 290; ++i)
            base[i] = base[i - 1] + (1u << extra_bits(i - 1));
    }
};

const PositionBase &position_base()
{
    static const PositionBase value;
    return value;
}

// A canonical Huffman code, shortest codes first and symbols in order within a length, read most significant
// bit first. Built only from a complete set of lengths, as the reference decoder requires.
struct Huffman {
    u16 count[kMaxCodeBits + 1] = {};
    std::vector<u16> symbols;

    // false when the lengths do not make a complete code. All zero lengths are not a code either.
    bool build(const u8 *lengths, int n)
    {
        std::memset(count, 0, sizeof(count));
        for (int s = 0; s < n; ++s)
            ++count[lengths[s]];
        count[0] = 0;
        // Kraft sum in units of 2^-16.
        u32 sum = 0;
        for (int len = 1; len <= kMaxCodeBits; ++len)
            sum += u32(count[len]) << (kMaxCodeBits - len);
        if (sum != (1u << kMaxCodeBits))
            return false;
        symbols.clear();
        for (int len = 1; len <= kMaxCodeBits; ++len) {
            for (int s = 0; s < n; ++s) {
                if (lengths[s] == len)
                    symbols.push_back(static_cast<u16>(s));
            }
        }
        return true;
    }

    // bits holds the next 16 bits of the stream, first bit highest. Gives the symbol and its length.
    void decode(u32 bits, int *symbol, int *length) const
    {
        u32 code = 0;
        u32 first = 0;
        u32 index = 0;
        for (int len = 1; len <= kMaxCodeBits; ++len) {
            code |= (bits >> (kMaxCodeBits - len)) & 1;
            const u32 c = count[len];
            if (code - first < c) {
                *symbol = symbols[index + (code - first)];
                *length = len;
                return;
            }
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        // A complete code always ends above.
        *symbol = 0;
        *length = kMaxCodeBits;
    }
};

class Decoder {
public:
    Decoder(const u8 *in, std::size_t in_size, u32 window_size)
        : in_(in), in_size_(in_size), window_(window_size), window_size_(window_size)
    {
    }

    bool run(u8 *out, std::size_t out_size, std::string *error);

private:
    // libmspack's read_input: past the end, two zero bytes once, then a failure.
    bool next_byte(u8 *value)
    {
        if (ip_ < in_size_) {
            *value = in_[ip_++];
            return true;
        }
        if (pad_left_) {
            --pad_left_;
            *value = 0;
            return true;
        }
        if (!input_end_) {
            input_end_ = true;
            pad_left_ = 1;
            *value = 0;
            return true;
        }
        return fail("the stream ended early");
    }

    bool ensure(int n)
    {
        while (bits_left_ < n) {
            u8 b0, b1;
            if (!next_byte(&b0) || !next_byte(&b1))
                return false;
            const u64 word = (u64(b1) << 8) | b0;
            buffer_ |= word << (64 - 16 - bits_left_);
            bits_left_ += 16;
        }
        return true;
    }

    u32 peek(int n) const { return static_cast<u32>(buffer_ >> (64 - n)); }

    void remove(int n)
    {
        buffer_ <<= n;
        bits_left_ -= n;
    }

    bool read_bits(int n, u32 *value)
    {
        if (!ensure(n))
            return false;
        *value = peek(n);
        remove(n);
        return true;
    }

    bool read_symbol(const Huffman &tree, int *symbol)
    {
        if (!ensure(kMaxCodeBits))
            return false;
        int length = 0;
        tree.decode(peek(kMaxCodeBits), symbol, &length);
        remove(length);
        return true;
    }

    bool fail(const char *what)
    {
        if (error_.empty())
            error_ = what;
        return false;
    }

    bool read_lengths(u8 *lengths, u32 first, u32 last);
    bool build(Huffman &tree, const u8 *lengths, int n, const char *name)
    {
        if (!tree.build(lengths, n)) {
            error_ = std::string("the ") + name + " code is not complete";
            return false;
        }
        return true;
    }

    const u8 *in_;
    std::size_t in_size_;
    std::size_t ip_ = 0;
    bool input_end_ = false;
    int pad_left_ = 0;
    u64 buffer_ = 0;
    int bits_left_ = 0;
    std::string error_;

    std::vector<u8> window_;
    u32 window_size_;

    u8 pretree_len_[kPretreeSymbols + kLengthSafety] = {};
    u8 main_len_[kMainSymbols + kLengthSafety] = {};
    u8 length_len_[kLengthSymbols + kLengthSafety] = {};
    u8 aligned_len_[kAlignedSymbols] = {};
    Huffman pretree_;
    Huffman main_;
    Huffman length_;
    bool length_empty_ = false;
    Huffman aligned_;
};

bool Decoder::read_lengths(u8 *lengths, u32 first, u32 last)
{
    for (int x = 0; x < kPretreeSymbols; ++x) {
        u32 y;
        if (!read_bits(4, &y))
            return false;
        pretree_len_[x] = static_cast<u8>(y);
    }
    if (!build(pretree_, pretree_len_, kPretreeSymbols, "pretree"))
        return false;

    for (u32 x = first; x < last;) {
        int z;
        if (!read_symbol(pretree_, &z))
            return false;
        if (z == 17) {
            u32 y;
            if (!read_bits(4, &y))
                return false;
            y += 4;
            while (y--)
                lengths[x++] = 0;
        } else if (z == 18) {
            u32 y;
            if (!read_bits(5, &y))
                return false;
            y += 20;
            while (y--)
                lengths[x++] = 0;
        } else if (z == 19) {
            u32 y;
            if (!read_bits(1, &y))
                return false;
            y += 4;
            if (!read_symbol(pretree_, &z))
                return false;
            z = lengths[x] - z;
            if (z < 0)
                z += 17;
            while (y--)
                lengths[x++] = static_cast<u8>(z);
        } else {
            z = lengths[x] - z;
            if (z < 0)
                z += 17;
            lengths[x++] = static_cast<u8>(z);
        }
    }
    return true;
}

bool Decoder::run(u8 *out, std::size_t out_size, std::string *error)
{
    auto give = [&](bool ok) {
        if (!ok && error)
            *error = error_.empty() ? "the stream is broken" : error_;
        return ok;
    };

    u32 window_bits = 0;
    while ((1u << window_bits) < window_size_)
        ++window_bits;
    if ((1u << window_bits) != window_size_ || window_bits < 15 || window_bits > 21) {
        error_ = "the window size is not a power of two from 32 KB to 2 MB";
        return give(false);
    }
    const u32 num_offsets = kPositionSlots[window_bits - 15] << 3;
    const PositionBase &positions = position_base();

    u32 r0 = 1, r1 = 1, r2 = 1;
    bool header_read = false;
    u32 block_remaining = 0;
    u32 block_length = 0;
    int block_type = kBlockInvalid;
    u32 intel_filesize = 0;
    bool intel_started = false;

    u32 window_posn = 0;
    u32 frame_posn = 0;
    u32 frame = 0;
    std::size_t offset = 0;
    const std::size_t length = out_size;
    std::size_t out_bytes = out_size;
    std::vector<u8> e8(kFrameSize);
    u8 *window = window_.data();

    const u32 end_frame = static_cast<u32>(out_size / kFrameSize) + 1;
    while (frame < end_frame) {
        if (!header_read) {
            u32 i, j = 0;
            if (!read_bits(1, &i))
                return give(false);
            if (i) {
                if (!read_bits(16, &i) || !read_bits(16, &j))
                    return give(false);
            }
            intel_filesize = (i << 16) | j;
            header_read = true;
        }

        u32 frame_size = kFrameSize;
        if (length && length - offset < frame_size)
            frame_size = static_cast<u32>(length - offset);

        int bytes_todo = static_cast<int>(frame_posn + frame_size - window_posn);
        while (bytes_todo > 0) {
            if (block_remaining == 0) {
                // An odd sized stored block is followed by one byte of padding.
                if (block_type == kBlockUncompressed && (block_length & 1)) {
                    u8 skip;
                    if (!next_byte(&skip))
                        return give(false);
                }
                u32 type, hi, lo;
                if (!read_bits(3, &type) || !read_bits(16, &hi) || !read_bits(8, &lo))
                    return give(false);
                block_type = static_cast<int>(type);
                block_remaining = block_length = (hi << 8) | lo;

                switch (block_type) {
                case kBlockAligned:
                    for (int i = 0; i < kAlignedSymbols; ++i) {
                        u32 j;
                        if (!read_bits(3, &j))
                            return give(false);
                        aligned_len_[i] = static_cast<u8>(j);
                    }
                    if (!build(aligned_, aligned_len_, kAlignedSymbols, "aligned"))
                        return give(false);
                    [[fallthrough]];
                case kBlockVerbatim:
                    if (!read_lengths(main_len_, 0, 256) ||
                        !read_lengths(main_len_, 256, kNumChars + num_offsets) ||
                        !build(main_, main_len_, kMainSymbols, "main"))
                        return give(false);
                    if (main_len_[0xE8] != 0)
                        intel_started = true;
                    if (!read_lengths(length_len_, 0, kSecondaryLengths))
                        return give(false);
                    length_empty_ = false;
                    if (!length_.build(length_len_, kLengthSymbols)) {
                        for (int i = 0; i < kLengthSymbols; ++i) {
                            if (length_len_[i] > 0) {
                                error_ = "the length code is not complete";
                                return give(false);
                            }
                        }
                        length_empty_ = true;
                    }
                    break;
                case kBlockUncompressed: {
                    intel_started = true;
                    // Align to the next 16 bits; at a boundary a whole word is skipped.
                    if (bits_left_ == 0 && !ensure(16))
                        return give(false);
                    bits_left_ = 0;
                    buffer_ = 0;
                    u8 buf[12];
                    for (u8 &b : buf) {
                        if (!next_byte(&b))
                            return give(false);
                    }
                    r0 = u32(buf[0]) | (u32(buf[1]) << 8) | (u32(buf[2]) << 16) | (u32(buf[3]) << 24);
                    r1 = u32(buf[4]) | (u32(buf[5]) << 8) | (u32(buf[6]) << 16) | (u32(buf[7]) << 24);
                    r2 = u32(buf[8]) | (u32(buf[9]) << 8) | (u32(buf[10]) << 16) | (u32(buf[11]) << 24);
                    break;
                }
                default:
                    error_ = "a block of an unknown type";
                    return give(false);
                }
            }

            int this_run = static_cast<int>(block_remaining);
            if (this_run > bytes_todo)
                this_run = bytes_todo;
            bytes_todo -= this_run;
            block_remaining -= static_cast<u32>(this_run);

            if (block_type == kBlockVerbatim || block_type == kBlockAligned) {
                while (this_run > 0) {
                    int main_element;
                    if (!read_symbol(main_, &main_element))
                        return give(false);
                    if (main_element < kNumChars) {
                        window[window_posn++] = static_cast<u8>(main_element);
                        --this_run;
                        continue;
                    }
                    main_element -= kNumChars;
                    int match_length = main_element & kPrimaryLengths;
                    if (match_length == kPrimaryLengths) {
                        if (length_empty_) {
                            error_ = "a length symbol with an empty length code";
                            return give(false);
                        }
                        int footer;
                        if (!read_symbol(length_, &footer))
                            return give(false);
                        match_length += footer;
                    }
                    match_length += kMinMatch;

                    u32 match_offset = static_cast<u32>(main_element >> 3);
                    switch (match_offset) {
                    case 0:
                        match_offset = r0;
                        break;
                    case 1:
                        match_offset = r1;
                        r1 = r0;
                        r0 = match_offset;
                        break;
                    case 2:
                        match_offset = r2;
                        r2 = r0;
                        r0 = match_offset;
                        break;
                    default: {
                        const int extra = extra_bits(match_offset);
                        match_offset = positions.base[match_offset] - 2;
                        if (extra >= 3 && block_type == kBlockAligned) {
                            if (extra > 3) {
                                u32 verbatim;
                                if (!read_bits(extra - 3, &verbatim))
                                    return give(false);
                                match_offset += verbatim << 3;
                            }
                            int aligned;
                            if (!read_symbol(aligned_, &aligned))
                                return give(false);
                            match_offset += static_cast<u32>(aligned);
                        } else if (extra) {
                            u32 verbatim;
                            if (!read_bits(extra, &verbatim))
                                return give(false);
                            match_offset += verbatim;
                        }
                        r2 = r1;
                        r1 = r0;
                        r0 = match_offset;
                        break;
                    }
                    }

                    if (window_posn + static_cast<u32>(match_length) > window_size_) {
                        error_ = "a match runs over the end of the window";
                        return give(false);
                    }
                    u8 *dest = window + window_posn;
                    int i = match_length;
                    if (match_offset > window_posn) {
                        if (match_offset > offset) {
                            error_ = "a match before the start of the stream";
                            return give(false);
                        }
                        int j = static_cast<int>(match_offset - window_posn);
                        if (j > static_cast<int>(window_size_)) {
                            error_ = "a match outside the window";
                            return give(false);
                        }
                        const u8 *src = window + window_size_ - j;
                        if (j < i) {
                            i -= j;
                            while (j-- > 0)
                                *dest++ = *src++;
                            src = window;
                        }
                        while (i-- > 0)
                            *dest++ = *src++;
                    } else {
                        const u8 *src = dest - match_offset;
                        while (i-- > 0)
                            *dest++ = *src++;
                    }
                    this_run -= match_length;
                    window_posn += static_cast<u32>(match_length);
                }
            } else if (block_type == kBlockUncompressed) {
                u8 *dest = window + window_posn;
                window_posn += static_cast<u32>(this_run);
                while (this_run > 0) {
                    if (!next_byte(dest++))
                        return give(false);
                    --this_run;
                }
            } else {
                error_ = "a block of an unknown type";
                return give(false);
            }

            if (this_run < 0) {
                if (static_cast<u32>(-this_run) > block_remaining) {
                    error_ = "a match runs past the end of its block";
                    return give(false);
                }
                block_remaining -= static_cast<u32>(-this_run);
            }
        }

        if (window_posn - frame_posn != frame_size) {
            error_ = "a frame decoded to the wrong size";
            return give(false);
        }

        // Each frame starts on a 16 bit boundary of the input.
        if (bits_left_ > 0 && !ensure(16))
            return give(false);
        if (bits_left_ & 15)
            remove(bits_left_ & 15);

        const u8 *frame_bytes = window + frame_posn;
        if (intel_started && intel_filesize && frame < 32768 && frame_size > 10) {
            // Undo the E8 call translation in a copy; the window keeps the translated bytes.
            std::memcpy(e8.data(), frame_bytes, frame_size);
            u8 *data = e8.data();
            u8 *const data_end = e8.data() + frame_size - 10;
            int curpos = static_cast<int>(offset);
            const int filesize = static_cast<int>(intel_filesize);
            while (data < data_end) {
                if (*data++ != 0xE8) {
                    ++curpos;
                    continue;
                }
                const int abs_off = static_cast<int>(u32(data[0]) | (u32(data[1]) << 8) | (u32(data[2]) << 16) |
                                                     (u32(data[3]) << 24));
                if (abs_off >= -curpos && abs_off < filesize) {
                    const int rel_off = abs_off >= 0 ? abs_off - curpos : abs_off + filesize;
                    data[0] = static_cast<u8>(rel_off);
                    data[1] = static_cast<u8>(rel_off >> 8);
                    data[2] = static_cast<u8>(rel_off >> 16);
                    data[3] = static_cast<u8>(rel_off >> 24);
                }
                data += 4;
                curpos += 5;
            }
            frame_bytes = e8.data();
        }

        const std::size_t take = out_bytes < frame_size ? out_bytes : frame_size;
        std::memcpy(out + offset, frame_bytes, take);
        offset += take;
        out_bytes -= take;

        frame_posn += frame_size;
        ++frame;
        if (window_posn == window_size_)
            window_posn = 0;
        if (frame_posn == window_size_)
            frame_posn = 0;
    }

    if (out_bytes) {
        error_ = "the stream gave too few bytes";
        return give(false);
    }
    return give(true);
}

}  // namespace

bool lzx_decompress(const u8 *in, std::size_t in_size, u8 *out, std::size_t out_size, u32 window_size,
                    std::string *error)
{
    Decoder decoder(in, in_size, window_size);
    return decoder.run(out, out_size, error);
}

}  // namespace bf::loader
