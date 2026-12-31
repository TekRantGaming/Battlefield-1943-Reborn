// The vector helpers and tables of the recompiled code that no single host instruction gives.
//
// Each gives the result the generated code was proven with, also where that is not what a processor does:
// the tests compare them bit for bit with the old runtime (tests/helpers_test.cpp). The order of the host
// instructions follows ReXGlue's (BSD 3 clause, port/runtime/NOTICE.md). It has to: with another order the
// compiler swaps operands of float instructions in the caller, and that changes which NaN comes out.
#pragma once

#include "simd.h"

namespace bf::runtime::vector
{

struct alignas(16) Table
{
    u8 bytes[256];
};

// Sixteen shuffle masks, one for each offset of an unaligned load or store.
// FF in a mask gives a zero byte.
constexpr Table make_mask_left()
{
    Table t{};
    for (int s = 0; s < 16; ++s)
        for (int j = 0; j < 16; ++j)
            t.bytes[s * 16 + j] = j < s ? 0xFF : static_cast<u8>(15 + s - j);
    return t;
}

constexpr Table make_mask_right()
{
    Table t{};
    for (int s = 0; s < 16; ++s)
        for (int j = 0; j < 16; ++j)
            t.bytes[s * 16 + j] = j < s ? static_cast<u8>(s - 1 - j) : 0xFF;
    return t;
}

// The permute controls of lvsl and lvsr.
constexpr Table make_shift_left()
{
    Table t{};
    for (int s = 0; s < 16; ++s)
        for (int j = 0; j < 16; ++j)
            t.bytes[s * 16 + j] = static_cast<u8>(15 + s - j);
    return t;
}

constexpr Table make_shift_right()
{
    Table t{};
    for (int s = 0; s < 16; ++s)
        for (int j = 0; j < 16; ++j)
            t.bytes[s * 16 + j] = static_cast<u8>(31 - s - j);
    return t;
}

// Constants, as in SDK 0.12, so that the compiler can work a shuffle by one of them into the next.
inline constexpr Table mask_left = make_mask_left();
inline constexpr Table mask_right = make_mask_right();
inline constexpr Table shift_left = make_shift_left();
inline constexpr Table shift_right = make_shift_right();

// vadduws, without the saturation flag.
BF_RUNTIME_SSE41 inline __m128i simde_mm_adds_epu32(__m128i a, __m128i b)
{
    const __m128i room = _mm_xor_si128(a, _mm_cmpeq_epi32(a, a));
    return _mm_add_epi32(a, _mm_min_epu32(room, b));
}

// vavgsb and vavgsh: half goes up.
inline __m128i simde_mm_avg_epi8(__m128i a, __m128i b)
{
    const __m128i sign = _mm_set1_epi8(static_cast<char>(0x80));
    return _mm_xor_si128(sign, _mm_avg_epu8(_mm_xor_si128(sign, a), _mm_xor_si128(sign, b)));
}

inline __m128i simde_mm_avg_epi16(__m128i a, __m128i b)
{
    const __m128i sign = _mm_set1_epi16(static_cast<short>(0x8000));
    return _mm_xor_si128(sign, _mm_avg_epu16(_mm_xor_si128(sign, a), _mm_xor_si128(sign, b)));
}

inline __m128i simde_mm_cmpgt_epu16(__m128i a, __m128i b)
{
    const __m128i sign = _mm_set1_epi16(static_cast<short>(0x8000));
    return _mm_cmpgt_epi16(_mm_xor_si128(a, sign), _mm_xor_si128(b, sign));
}

// vcfux. Below 2^31 the host rounds in its own mode. From 2^31 the result is always the nearest, the even
// one at a tie, whatever the mode is.
BF_RUNTIME_SSE41 inline __m128 simde_mm_cvtepu32_ps_(__m128i value)
{
    const __m128i biased = _mm_add_epi32(value, _mm_set1_epi32(127));
    __m128i high = _mm_slli_epi32(value, 23);
    high = _mm_srli_epi32(high, 31);
    high = _mm_add_epi32(high, biased);
    high = _mm_srai_epi32(high, 8);
    high = _mm_add_epi32(high, _mm_set1_epi32(0x4F800000));
    const __m128 low = _mm_cvtepi32_ps(value);
    return _mm_blendv_ps(low, _mm_castsi128_ps(high), _mm_castsi128_ps(value));
}

// vperm on registers kept in reversed byte order.
BF_RUNTIME_SSE41 inline __m128i simde_mm_perm_epi8_(__m128i a, __m128i b, __m128i control)
{
    const __m128i fifteen = _mm_set1_epi8(15);
    const __m128i index = _mm_sub_epi8(fifteen, _mm_and_si128(control, fifteen));
    return _mm_blendv_epi8(_mm_shuffle_epi8(a, index), _mm_shuffle_epi8(b, index), _mm_slli_epi32(control, 3));
}

// vctsxs, scale 0: saturates, a NaN gives zero.
BF_RUNTIME_SSE41 inline __m128i simde_mm_vctsxs(__m128 value)
{
    const __m128 nan = _mm_cmpunord_ps(value, value);
    const __m128i truncated = _mm_cvttps_epi32(value);
    __m128i too_big = _mm_cmpeq_epi32(truncated, _mm_set1_epi32(static_cast<int>(0x80000000u)));
    too_big = _mm_andnot_si128(_mm_castps_si128(value), too_big);
    const __m128 saturated = _mm_blendv_ps(_mm_castsi128_ps(truncated),
                                           _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)), _mm_castsi128_ps(too_big));
    return _mm_andnot_si128(_mm_castps_si128(nan), _mm_castps_si128(saturated));
}

// vctuxs, scale 0: saturates, a NaN gives zero.
inline __m128i simde_mm_vctuxs(__m128 value)
{
    const __m128 nan = _mm_cmpunord_ps(value, value);
    const __m128 negative = _mm_cmplt_ps(value, _mm_setzero_ps());
    const __m128 limit = _mm_set1_ps(4294967296.0f);
    const __m128 too_big = _mm_cmpge_ps(value, limit);
    const __m128 clamped = _mm_min_ps(_mm_max_ps(value, _mm_setzero_ps()), limit);

    // The host converts below 2^31 only: take the top bit off first and put it back after.
    const __m128 two31 = _mm_set1_ps(2147483648.0f);
    const __m128 upper_half = _mm_cmpge_ps(clamped, two31);
    const __m128i low = _mm_cvttps_epi32(_mm_sub_ps(clamped, _mm_and_ps(upper_half, two31)));
    const __m128i top =
        _mm_and_si128(_mm_castps_si128(upper_half), _mm_set1_epi32(static_cast<int>(0x80000000u)));

    __m128i result = _mm_or_si128(low, top);
    result = _mm_andnot_si128(_mm_castps_si128(nan), result);
    result = _mm_andnot_si128(_mm_castps_si128(negative), result);
    return _mm_or_si128(_mm_andnot_si128(_mm_castps_si128(too_big), result),
                        _mm_and_si128(_mm_castps_si128(too_big), _mm_set1_epi32(-1)));
}

// vsr: the whole register right by the low three bits of guest byte 15. The second lane takes its bits from
// a shift that began a word higher, so the carry between the halves comes with it.
BF_RUNTIME_SSE41 inline __m128i simde_mm_vsr(__m128i a, __m128i b)
{
    const __m128i count = _mm_srli_epi64(_mm_slli_epi64(b, 61), 61);
    return _mm_castps_si128(_mm_insert_ps(_mm_castsi128_ps(_mm_srl_epi64(a, count)),
                                          _mm_castsi128_ps(_mm_srl_epi64(_mm_srli_si128(a, 4), count)), 0x10));
}

// The shifts for each lane: a count as wide as the lane or wider gives zero.
BF_RUNTIME_SSE41 inline __m128i simde_mm_sllv_epi16(__m128i a, __m128i count)
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i a_low = _mm_unpacklo_epi16(a, zero);
    const __m128i a_high = _mm_unpackhi_epi16(a, zero);
    const __m128i count_low = _mm_unpacklo_epi16(count, zero);
    const __m128i count_high = _mm_unpackhi_epi16(count, zero);
    __m128i low = shift_left_each_u32(a_low, count_low);
    __m128i high = shift_left_each_u32(a_high, count_high);
    const __m128i keep = _mm_set1_epi32(0xFFFF);
    low = _mm_and_si128(low, keep);
    high = _mm_and_si128(high, keep);
    return _mm_packus_epi32(low, high);
}

BF_RUNTIME_SSE41 inline __m128i simde_mm_sllv_epi8(__m128i a, __m128i count)
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i a_low = _mm_unpacklo_epi8(a, zero);
    const __m128i a_high = _mm_unpackhi_epi8(a, zero);
    const __m128i count_low = _mm_unpacklo_epi8(count, zero);
    const __m128i count_high = _mm_unpackhi_epi8(count, zero);
    __m128i low = simde_mm_sllv_epi16(a_low, count_low);
    __m128i high = simde_mm_sllv_epi16(a_high, count_high);
    const __m128i keep = _mm_set1_epi16(0xFF);
    low = _mm_and_si128(low, keep);
    high = _mm_and_si128(high, keep);
    return _mm_packus_epi16(low, high);
}

} // namespace bf::runtime::vector
