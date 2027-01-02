// Gzip data unpacked (bf/reborn/unpack.h). Written after RFC 1951 and RFC 1952.
//
// How it is fast, as today's unpackers are: 64 bits of the data are at hand, a table answers for a whole code with what
// it means and how many bits it takes, extra bits included, and a copy goes by words and may write past its end while
// there is room. The last bytes of the input and of the output go through a careful loop.
#include <bf/reborn/unpack.h>

#include <algorithm>
#include <cstring>
#include <functional>

namespace bf::reborn
{
namespace
{

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using std::ptrdiff_t;
using std::size_t;

// An entry of a table:
//   bits 0 to 7: how many bits to take, those of the code in this table and its extra bits;
//   bits 8 to 12: how many of them are the code's, or for a second table how many bits choose in it;
//   bits 13 to 15: what else it may be;
//   bits 16 to 30: the byte, the least length or distance, or where the second table begins.
constexpr u32 kByte = 0x80000000, kOther = 0x8000, kSecond = 0x4000, kEnd = 0x2000;
constexpr u32 kInvalid = kOther;

constexpr u32 kCodeBits = 11, kDistanceBits = 8, kOrderBits = 7, kLongest = 15;
constexpr u32 kCodes = 288, kDistances = 32, kOrders = 19;

// What a symbol means: its entry without the lengths.
struct Meaning
{
    u32 codes[kCodes], distances[kDistances], orders[kOrders];
    constexpr Meaning() : codes(), distances(), orders()
    {
        for (u32 i = 0; i < 256; ++i)
            codes[i] = kByte | i << 16;
        codes[256] = kOther | kEnd;
        u32 base = 3;
        for (u32 i = 257; i < 285; ++i)
        {
            const u32 extra = i < 265 ? 0 : (i - 261) / 4;
            codes[i] = base << 16 | extra;
            base += 1u << extra;
        }
        codes[285] = 258u << 16;
        codes[286] = codes[287] = kInvalid;
        base = 1;
        for (u32 i = 0; i < 30; ++i)
        {
            const u32 extra = i < 4 ? 0 : (i - 2) / 2;
            distances[i] = base << 16 | extra;
            base += 1u << extra;
        }
        distances[30] = distances[31] = kInvalid;
        for (u32 i = 0; i < kOrders; ++i)
            orders[i] = i << 16;
    }
};
constexpr Meaning kMeaning;

template <u32 kBits, u32 kRoom> struct Table
{
    static constexpr u32 kMask = (1u << kBits) - 1;
    u32 at[kRoom];

    // From the lengths of the codes. False when there can be no such codes, or when they leave bits without a meaning.
    // (A single code of one bit may, and none at all: the distances of a block without a copy.)
    bool make(const u8 *lengths, u32 count, const u32 *meaning)
    {
        u32 of[kLongest + 1] = {};
        for (u32 i = 0; i < count; ++i)
            ++of[lengths[i]];
        const u32 used = count - of[0];
        u32 from[kLongest + 2] = {}, next[kLongest + 1] = {}, left = 1;
        for (u32 n = 1, code = 0; n <= kLongest; ++n)
        {
            left <<= 1;
            if (of[n] > left)
                return false;
            left -= of[n];
            next[n] = code;
            code = (code + of[n]) << 1;
            from[n + 1] = from[n] + of[n];
        }
        if (left && (used > 1 || (used == 1 && !of[1])))
            return false;
        if (left)
            std::fill_n(at, size_t(1) << kBits, kInvalid);
        // The codes in their order: the short ones first, and those that share a second table beside each other. The data
        // has them with their first bit lowest.
        u32 symbols[kCodes], codes[kCodes];
        for (u32 i = 0; i < count; ++i)
        {
            if (lengths[i])
                symbols[from[lengths[i]]++] = i;
        }
        for (u32 i = 0; i < used; ++i)
        {
            const u32 n = lengths[symbols[i]];
            u32 code = next[n]++, turned = 0;
            for (u32 b = 0; b < n; ++b, code >>= 1)
                turned = turned << 1 | (code & 1);
            codes[i] = turned;
        }
        u32 room = 1u << kBits, second = 0, second_bits = 0, second_of = ~0u;
        for (u32 i = 0; i < used; ++i)
        {
            const u32 n = lengths[symbols[i]], code = codes[i], what = meaning[symbols[i]];
            const auto entry = [&](u32 bits) {
                return what & (kByte | kOther) ? what | bits
                                               : (what & 0xFFFF0000) | bits << 8 | ((what & 0xFF) + bits);
            };
            if (n <= kBits)
            {
                for (u32 j = code; j <= kMask; j += 1u << n)
                    at[j] = entry(n);
                continue;
            }
            if ((code & kMask) != second_of)
            {
                second_of = code & kMask, second = room;
                u32 last = i;
                while (last + 1 < used && (codes[last + 1] & kMask) == second_of)
                    ++last;
                second_bits = lengths[symbols[last]] - kBits;
                room += 1u << second_bits;
                if (room > kRoom)
                    return false;
                at[second_of] = kOther | kSecond | second << 16 | second_bits << 8 | kBits;
            }
            for (u32 j = code >> kBits; j < 1u << second_bits; j += 1u << (n - kBits))
                at[second + j] = entry(n - kBits);
        }
        return true;
    }
};

// The input as bits, the first one lowest.
struct Bits
{
    const u8 *at, *end;
    std::function<const u8 *()> next_end; // reads on: a later end, null when there is no more
    u64 bits = 0;
    u32 have = 0;   // so many of `bits` count; those above are right too, or zero
    u32 beyond = 0; // bytes that were taken after the end, as zeros

    bool more()
    {
        const u8 *const later = next_end ? next_end() : nullptr;
        if (later)
            end = later;
        return later != nullptr;
    }
    // At least 56 bits, where 8 bytes can be read.
    void fill_fast()
    {
        u64 next;
        std::memcpy(&next, at, 8);
        bits |= next << have;
        at += (63 - have) >> 3;
        have |= 56;
    }
    void fill()
    {
        while (end - at < 8 && more())
        {
        }
        if (end - at >= 8)
            return fill_fast();
        for (; have <= 56; have += 8)
        {
            if (at < end)
                bits |= u64(*at++) << have;
            else
                ++beyond;
        }
    }
    void take(u32 count) { bits >>= count, have -= count; }
    u32 get(u32 count)
    {
        const u32 value = u32(bits & ((u64(1) << count) - 1));
        take(count);
        return value;
    }
    bool broken() const { return beyond * 8 > have; } // bits were taken that are not there
    // To the next whole byte of the input, which `at` stands on then.
    bool align()
    {
        if (broken())
            return false;
        at -= (have >> 3) - beyond;
        bits = 0, have = 0, beyond = 0;
        return true;
    }
};

u32 taken(u32 entry)
{
    return entry & 0xFF;
}
// The value of a length or a distance: `bits` begins with its code.
u32 value_of(u32 entry, u64 bits)
{
    return (entry >> 16) + u32((bits & ((u64(1) << taken(entry)) - 1)) >> (entry >> 8 & 31));
}
u32 in_second(u32 entry, u64 bits)
{
    return (entry >> 16) + u32(bits & ((1u << (entry >> 8 & 31)) - 1));
}

// A copy that may write up to 16 bytes after its end.
u8 *copy(u8 *out, u32 distance, u32 length)
{
    const u8 *from = out - distance;
    u8 *const to = out + length;
    if (distance >= 16)
    {
        do
        {
            std::memcpy(out, from, 16);
            out += 16, from += 16;
        } while (out < to);
    }
    else if (distance == 1)
    {
        std::memset(out, *from, length);
    }
    else
    {
        // The first `distance` of the 8 bytes are right each time, and the next round writes over the others.
        const u32 step = std::min(distance, 8u);
        do
        {
            u64 some;
            std::memcpy(&some, from, 8);
            std::memcpy(out, &some, 8);
            out += step, from += step;
        } while (out < to);
    }
    return to;
}

using Codes = Table<kCodeBits, 2560>;
using Distances = Table<kDistanceBits, 512>;
using Orders = Table<kOrderBits, 128>;

struct Unpacker
{
    Bits in;
    u8 *const begin;
    u8 *out;
    u8 *const end;
    const size_t needed;
    Codes codes;
    Distances distances;
    bool full = false; // the data was good until there was no more room

    bool enough() const { return size_t(out - begin) >= needed; }
    bool no_room() { return !(full = true); }

    bool stored()
    {
        const auto wait_for = [&](size_t count) {
            while (size_t(in.end - in.at) < count && in.more())
            {
            }
            return size_t(in.end - in.at) >= count;
        };
        if (!in.align() || !wait_for(4))
            return false;
        const u32 size = in.at[0] | in.at[1] << 8, inverse = in.at[2] | in.at[3] << 8;
        in.at += 4;
        const size_t some = std::min(size_t(size), size_t(end - out)); // of what is needed there may be no more
        if ((size ^ inverse) != 0xFFFF || !wait_for(some))
            return false;
        if (some < size && size_t(out - begin) + some < needed)
            return no_room();
        if (some)
            std::memcpy(out, in.at, some);
        in.at += some, out += some;
        return true;
    }

    bool fixed_tables()
    {
        u8 lengths[kCodes];
        std::fill_n(lengths, 144, u8(8)), std::fill_n(lengths + 144, 112, u8(9));
        std::fill_n(lengths + 256, 24, u8(7)), std::fill_n(lengths + 280, 8, u8(8));
        if (!codes.make(lengths, kCodes, kMeaning.codes))
            return false;
        std::fill_n(lengths, kDistances, u8(5));
        return distances.make(lengths, kDistances, kMeaning.distances);
    }

    bool own_tables()
    {
        static constexpr u8 kOrder[kOrders] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const u32 code_count = in.get(5) + 257, distance_count = in.get(5) + 1, order_count = in.get(4) + 4;
        u8 lengths[kCodes + kDistances + 138] = {};
        for (u32 i = 0; i < order_count; ++i)
        {
            if (in.have < 3)
                in.fill();
            lengths[kOrder[i]] = u8(in.get(3));
        }
        Orders orders;
        if (!orders.make(lengths, kOrders, kMeaning.orders))
            return false;
        std::fill_n(lengths, kOrders, u8(0));
        const u32 count = code_count + distance_count;
        for (u32 i = 0; i < count;)
        {
            if (in.have < 14)
                in.fill();
            const u32 entry = orders.at[in.bits & Orders::kMask];
            if (entry & kOther)
                return false;
            in.take(taken(entry));
            const u32 what = entry >> 16;
            if (what < 16)
            {
                lengths[i++] = u8(what);
                continue;
            }
            if (what == 16 && !i)
                return false;
            const u8 same = what == 16 ? lengths[i - 1] : u8(0);
            const u32 times = what == 16 ? 3 + in.get(2) : what == 17 ? 3 + in.get(3) : 11 + in.get(7);
            std::fill_n(lengths + i, times, same);
            i += times;
            if (i > count)
                return false;
        }
        if (in.broken() || !lengths[256])
            return false;
        return codes.make(lengths, code_count, kMeaning.codes) &&
               distances.make(lengths + code_count, distance_count, kMeaning.distances);
    }

    // The codes of a block until its end, or until there is enough.
    bool block()
    {
        constexpr ptrdiff_t kInput = 24, kOutput = 3 + 258 + 16; // what one round of the fast loop may use of either
        while (end - out >= kOutput && (in.end - in.at >= kInput || in.more()))
        {
            if (in.end - in.at < kInput)
                continue;
            in.fill_fast();
            u32 entry = codes.at[in.bits & Codes::kMask];
            if (entry & kByte)
            {
                in.take(taken(entry));
                *out++ = u8(entry >> 16);
                entry = codes.at[in.bits & Codes::kMask];
                if (entry & kByte)
                {
                    in.take(taken(entry));
                    *out++ = u8(entry >> 16);
                    entry = codes.at[in.bits & Codes::kMask];
                    if (entry & kByte)
                    {
                        in.take(taken(entry));
                        *out++ = u8(entry >> 16);
                        continue;
                    }
                }
            }
            // Of the 56 bits the two bytes took 22 at most. A length takes 20 at most, with its extra bits.
            if (entry & kSecond)
            {
                in.take(taken(entry));
                entry = codes.at[in_second(entry, in.bits)];
                if (entry & kByte)
                {
                    in.take(taken(entry));
                    *out++ = u8(entry >> 16);
                    continue;
                }
            }
            if (entry & kOther)
            {
                in.take(taken(entry));
                return entry & kEnd;
            }
            const u32 length = value_of(entry, in.bits);
            in.take(taken(entry));
            in.fill_fast();
            entry = distances.at[in.bits & Distances::kMask];
            if (entry & kSecond)
            {
                in.take(taken(entry));
                entry = distances.at[in_second(entry, in.bits)];
            }
            if (entry & kOther)
                return false;
            const u32 distance = value_of(entry, in.bits);
            in.take(taken(entry));
            if (size_t(out - begin) < distance)
                return false;
            out = copy(out, distance, length);
        }
        while (!enough())
        {
            in.fill();
            if (in.broken())
                return false;
            u32 entry = codes.at[in.bits & Codes::kMask];
            if (entry & kSecond)
            {
                in.take(taken(entry));
                entry = codes.at[in_second(entry, in.bits)];
            }
            if (entry & kByte)
            {
                if (out == end)
                    return no_room();
                in.take(taken(entry));
                *out++ = u8(entry >> 16);
                continue;
            }
            if (entry & kOther)
            {
                in.take(taken(entry));
                return (entry & kEnd) && !in.broken();
            }
            const u32 length = value_of(entry, in.bits);
            in.take(taken(entry));
            in.fill();
            entry = distances.at[in.bits & Distances::kMask];
            if (entry & kSecond)
            {
                in.take(taken(entry));
                entry = distances.at[in_second(entry, in.bits)];
            }
            if (entry & kOther)
                return false;
            const u32 distance = value_of(entry, in.bits);
            in.take(taken(entry));
            if (in.broken() || size_t(out - begin) < distance)
                return false;
            if (size_t(end - out) < length)
                return no_room();
            for (u32 i = 0; i < length; ++i, ++out)
                *out = *(out - distance);
        }
        return true;
    }

    std::int64_t all()
    {
        for (bool last = false; !last && !enough();)
        {
            in.fill();
            last = in.get(1) != 0;
            const u32 kind = in.get(2);
            const bool ok = kind == 0   ? stored()
                            : kind == 1 ? fixed_tables() && block()
                            : kind == 2 ? own_tables() && block()
                                        : false;
            if (!ok)
                return full ? kNoRoom : -1;
        }
        return in.broken() ? -1 : out - begin;
    }
};

// Where the deflate data of a gzip member begins. 0: it is none.
size_t after_head(const u8 *d, size_t size)
{
    if (size < 18 || d[0] != 0x1F || d[1] != 0x8B || d[2] != 8)
        return 0;
    const u8 flags = d[3];
    size_t at = 10;
    const auto text = [&] {
        while (at < size && d[at++])
        {
        }
    };
    if (flags & 4)
        at += 2 + (d[at] | d[at + 1] << 8); // more fields
    if (flags & 8)
        text(); // a name
    if (flags & 16)
        text(); // a comment
    if (flags & 2)
        at += 2; // the head's own sum
    return at < size ? at : 0;
}

constexpr size_t kSpare = 512;       // room behind what is needed, so that the fast loop goes on until it is there
constexpr size_t kMostTimes = 1032;  // deflate packs no byte better than that
constexpr size_t kLargest = size_t(256) << 20;

} // namespace

std::int64_t unpack_deflate(const u8 *in, size_t size, u8 *out, size_t room, size_t needed)
{
    Unpacker unpacker{{in, in + size, {}}, out, out, out + room, needed, {}, {}, false};
    return unpacker.all();
}

bool unpack_gzip(const u8 *data, size_t size, std::vector<u8> &out)
{
    const size_t from = after_head(data, size);
    if (!from)
        return false;
    // Its last word is the size of what it holds. In the game's archives a head may have zeros behind it: then there is
    // more and more room, as long as that is what it lacks. The end of a file that was cut is any word: with that as its
    // size the half of a level took 4 GB. The largest archive of the game unpacks to 120 MB.
    const u8 *const last = data + size - 4;
    size_t room = last[0] | last[1] << 8 | last[2] << 16 | size_t(last[3]) << 24;
    if (!room || room > size * kMostTimes || room > kLargest)
        room = size * 8;
    std::int64_t got = kNoRoom;
    for (; got == kNoRoom && room <= size * kMostTimes; room += room / 4 + 1024)
    {
        std::vector<u8>().swap(out); // what was too small goes first
        out.resize(room);
        got = unpack_deflate(data + from, size - from, out.data(), room);
    }
    out.resize(got < 0 ? 0 : size_t(got));
    return got >= 0;
}

FileFront::FileFront(const std::filesystem::path &file) : file_(file), size_(file_.size())
{
    if (size_)
        data_.reset(new u8[size_]);
}

bool FileFront::have(size_t count)
{
    if (count > size_)
        return false;
    if (count <= there_)
        return true;
    const size_t bytes = std::min(size_ - there_, std::max(count - there_, file_.piece()));
    if (!file_.read(data_.get() + there_, bytes))
        return false;
    there_ += bytes;
    return true;
}

bool unpack_gzip(FileFront &file, size_t at, size_t size, std::vector<u8> &out, size_t needed)
{
    constexpr size_t kHead = 4096;
    out.clear();
    if (at > file.size() || size > file.size() - at || !file.have(at + std::min(size, kHead)))
        return false;
    const u8 *const data = file.data() + at;
    const size_t from = after_head(data, std::min(size, kHead));
    if (!from)
        return false;
    const auto end = [&] { return data + std::min(size, file.there() - at); };
    needed = std::min(needed, size * kMostTimes);
    out.resize(needed + kSpare);
    Unpacker unpacker{{data + from, end(),
                       [&]() -> const u8 * {
                           const size_t before = file.there();
                           return before < at + size && file.have(before + 1) ? end() : nullptr;
                       }},
                      out.data(),
                      out.data(),
                      out.data() + out.size(),
                      needed,
                      {},
                      {},
                      false};
    const std::int64_t got = unpacker.all();
    out.resize(got < 0 ? 0 : size_t(got));
    return got >= 0;
}

} // namespace bf::reborn
