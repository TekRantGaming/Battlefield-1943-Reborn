// The vector helpers that the game's code calls when SDK 0.12's generator wrote it, and that vector.h has not.
//
// Each gives the bits SDK 0.12's helper of the same name gives (tests/newer_helpers_test.cpp compares the two). Only
// the kinds the game uses are here: another kind stops the build.
#pragma once

#include <cstring>

#include "context.h"
#include "simd.h"

namespace bf::runtime::vector
{

BF_RUNTIME_SSE41 inline bool any_bit(__m128i value) { return _mm_testz_si128(value, value) == 0; }

// ---- stores of a part of a register ----

// The bytes in the order of the guest's memory.
BF_RUNTIME_SSE41 inline __m128i guest_order(__m128i value)
{
    return _mm_shuffle_epi8(value, _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15));
}

// Writes count bytes and touches no other: another thread may own the bytes beside them. Below 16 it writes two
// pieces of one size, and they overlap where the count is no power of two.
inline void store_count(u8 *to, const u8 *from, u32 count)
{
    const auto two_pieces = [&]<typename T>(T) {
        T first, last;
        std::memcpy(&first, from, sizeof(T));
        std::memcpy(&last, from + count - sizeof(T), sizeof(T));
        std::memcpy(to, &first, sizeof(T));
        std::memcpy(to + count - sizeof(T), &last, sizeof(T));
    };
    if (count == 16)
        _mm_storeu_si128(reinterpret_cast<__m128i *>(to), _mm_loadu_si128(reinterpret_cast<const __m128i *>(from)));
    else if (count >= 8)
        two_pieces(u64{});
    else if (count >= 4)
        two_pieces(u32{});
    else if (count >= 2)
        two_pieces(u16{});
    else if (count == 1)
        to[0] = from[0];
}

// stvlx: the first bytes of the register, from the address to the end of its block of 16.
BF_RUNTIME_SSE41 inline void store_left(u8 *to, u32 address, __m128i value)
{
    alignas(16) u8 bytes[16];
    _mm_store_si128(reinterpret_cast<__m128i *>(bytes), guest_order(value));
    store_count(to, bytes, 16 - (address & 15));
}

// stvrx: the last bytes of the register, from the start of the block (which is `to`) up to the address. None when the
// address begins a block.
BF_RUNTIME_SSE41 inline void store_right(u8 *to, u32 address, __m128i value)
{
    alignas(16) u8 bytes[16];
    _mm_store_si128(reinterpret_cast<__m128i *>(bytes), guest_order(value));
    const u32 count = address & 15;
    store_count(to, bytes + 16 - count, count);
}

// The two together, as the game stores a register at any address: one store when they are the two halves of it.
BF_RUNTIME_SSE41 inline void store_pair(u8 *left_to, u32 left, u8 *right_to, u32 right, __m128i value)
{
    if (right == left + 16 && right_to == left_to + (16 - (left & 15)))
    {
        _mm_storeu_si128(reinterpret_cast<__m128i *>(left_to), guest_order(value));
        return;
    }
    store_left(left_to, left, value);
    store_right(right_to, right, value);
}

// ---- whether an operation clamps a lane (VSCR[SAT]) ----

// A float to a signed or an unsigned word. A NaN clamps nothing.
template <bool Signed>
inline bool conversion_clamps(__m128 value)
{
    const __m128 high = _mm_cmpge_ps(value, _mm_set1_ps(Signed ? 2147483648.0f : 4294967296.0f));
    const __m128 low =
        Signed ? _mm_cmplt_ps(value, _mm_set1_ps(-2147483648.0f)) : _mm_cmple_ps(value, _mm_set1_ps(-1.0f));
    return _mm_movemask_ps(_mm_or_ps(high, low)) != 0;
}

// Signed words to signed halfwords: a word that is one has nothing left above its low half after 0x8000 is added.
BF_RUNTIME_SSE41 inline bool pack_words_clamps(__m128i a, __m128i b)
{
    const __m128i half = _mm_set1_epi32(0x8000);
    return any_bit(_mm_srli_epi32(_mm_or_si128(_mm_add_epi32(a, half), _mm_add_epi32(b, half)), 16));
}

// Unsigned words: the sum went over the top when it is below what went in.
BF_RUNTIME_SSE41 inline bool add_words_clamps(__m128i a, __m128i b)
{
    const __m128i sum = _mm_add_epi32(a, b);
    return _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_min_epu32(a, sum), a)) != 0xFFFF;
}

// ---- vpkd3d128 to halves ----

// Each float as a 16 bit float in the low half of its lane: the mantissa cut off, what is too small for a normal half
// gives a zero of its sign, and what is too large (a NaN too) gives every bit but the sign.
BF_RUNTIME_SSE41 inline __m128i halves(__m128i value)
{
    const __m128i magnitude = _mm_and_si128(value, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i sign = _mm_and_si128(_mm_srli_epi32(value, 16), _mm_set1_epi32(0x8000));
    const __m128i moved = _mm_sub_epi32(_mm_srli_epi32(magnitude, 13), _mm_set1_epi32(0x70 << 10));
    const __m128i too_large = _mm_cmpgt_epi32(magnitude, _mm_set1_epi32(0x477FE000));
    const __m128i too_small = _mm_cmpgt_epi32(_mm_set1_epi32(0x71 << 23), magnitude);
    const __m128i half = _mm_blendv_epi8(moved, _mm_set1_epi32(0x7FFF), too_large);
    return _mm_or_si128(_mm_andnot_si128(too_small, half), sign);
}

// Kind 3 packs the first two elements of the register, kind 5 all four. Neither clamps, so the answer is 0.
template <u32 Kind, u32 Mask, u32 Shift>
BF_RUNTIME_SSE41 inline u8 pack_d3d(VRegister &to, const VRegister &from)
{
    static_assert(Kind == 3 || Kind == 5, "the game packs to halves only");
    const __m128i lanes = halves(_mm_load_si128(reinterpret_cast<const __m128i *>(from.u8)));
    u64 packed = static_cast<u64>(_mm_cvtsi128_si64(_mm_packus_epi32(lanes, lanes)));
    if constexpr (Kind == 3)
        packed >>= 32; // elements 0 and 1 are the lanes 3 and 2
    if constexpr (Mask == 3 && Shift == 3)
        to.u32[0] = static_cast<u32>(packed >> 32);
    else if constexpr (Mask >= 2 && Shift < 3)
        std::memcpy(&to.u32[Shift], &packed, sizeof(packed));
    else
        to.u32[Shift] = static_cast<u32>(packed);
    return 0;
}

// ---- vlogefp ----

// What the console's estimate is made of: a start and a slope for each sixteenth of the mantissa, in 1/16384.
inline constexpr i32 kLogStart[16] = {0,    1536, 2816,  4096,  5248,  6400,  7552,  8576,
                                      9600, 10623, 11519, 12415, 13310, 14078, 14846, 15614};
inline constexpr i32 kLogSlope[16] = {12, 10, 10, 9, 9, 9, 8, 8, 8, 7, 7, 7, 6, 6, 6, 6};

struct LogTable
{
    alignas(16) u8 low[16], high[16], slope[16];
};

inline constexpr LogTable kLogTable = [] {
    LogTable t{};
    for (int i = 0; i < 16; ++i)
    {
        t.low[i] = static_cast<u8>(kLogStart[i]);
        t.high[i] = static_cast<u8>(kLogStart[i] >> 8);
        t.slope[i] = static_cast<u8>(kLogSlope[i]);
    }
    return t;
}();

BF_RUNTIME_SSE41 inline __m128i of_table(const u8 *table, __m128i index)
{
    return _mm_shuffle_epi8(_mm_load_si128(reinterpret_cast<const __m128i *>(table)), index);
}

// The estimate of log2 with denormals taken as zero (VSCR[NJ] set, which it always is in this game).
BF_RUNTIME_SSE41 inline __m128 log2_estimate(__m128 value)
{
    const __m128i bits = _mm_castps_si128(value);
    // The top four bits of the mantissa choose the line, the next seven the place on it.
    const __m128i line = _mm_or_si128(_mm_and_si128(_mm_srli_epi32(bits, 19), _mm_set1_epi32(15)),
                                      _mm_set1_epi32(static_cast<int>(0x80808000u)));
    const __m128i place = _mm_and_si128(_mm_srli_epi32(bits, 12), _mm_set1_epi32(0x7F));
    const __m128i start = _mm_or_si128(of_table(kLogTable.low, line), _mm_slli_epi32(of_table(kLogTable.high, line), 8));
    const __m128i on_line = _mm_add_epi32(start, _mm_madd_epi16(of_table(kLogTable.slope, line), place));
    const __m128i exponent = _mm_sub_epi32(_mm_and_si128(_mm_srli_epi32(bits, 12), _mm_set1_epi32(0xFF << 11)),
                                           _mm_set1_epi32(127 << 11));
    const __m128i fixed = _mm_add_epi32(exponent, _mm_srli_epi32(on_line, 3)); // 1/2048
    __m128i result = _mm_castps_si128(_mm_mul_ps(_mm_cvtepi32_ps(fixed), _mm_set1_ps(1.0f / 2048.0f)));

    // Every positive normal float is done. The rest: a negative one gives the plain NaN, zero and denormals of either
    // sign give minus infinity, infinity stays, a NaN comes back quiet.
    const __m128i infinity = _mm_set1_epi32(0x7F800000);
    const __m128i normal = _mm_and_si128(_mm_cmpgt_epi32(bits, _mm_set1_epi32(0x007FFFFF)), _mm_cmpgt_epi32(infinity, bits));
    if (_mm_movemask_epi8(normal) == 0xFFFF) [[likely]]
        return _mm_castsi128_ps(result);
    const __m128i magnitude = _mm_and_si128(bits, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i plain_nan = _mm_set1_epi32(0x7FC00000);
    result = _mm_blendv_epi8(result, plain_nan, _mm_srai_epi32(bits, 31));
    result = _mm_blendv_epi8(result, infinity, _mm_cmpeq_epi32(bits, infinity));
    result = _mm_blendv_epi8(result, _mm_or_si128(bits, _mm_set1_epi32(0x00400000)), _mm_cmpgt_epi32(magnitude, infinity));
    result = _mm_blendv_epi8(result, _mm_set1_epi32(static_cast<int>(0xFF800000u)),
                             _mm_cmpgt_epi32(_mm_set1_epi32(0x00800000), magnitude));
    return _mm_castsi128_ps(result);
}

} // namespace bf::runtime::vector
