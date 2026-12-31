// The vector names the recompiled code writes, on the host's own intrinsics.
//
// The generated code was compiled against simde with SSE4.1 and without AVX. There simde gives the host
// intrinsic of the same name for all of these but two, permute_ps and sllv_epi32, which are written out below.
// A name that is missing here stops the build.
#pragma once

#include <immintrin.h>

#include "platform.h"

#define BF_RUNTIME_SSE41 __attribute__((target("sse4.1")))

using simde__m128 = __m128;
using simde__m128i = __m128i;
using simde__m128d = __m128d;

#define SIMDE_MM_FROUND_NO_EXC _MM_FROUND_NO_EXC
#define SIMDE_MM_FROUND_TO_NEAREST_INT _MM_FROUND_TO_NEAREST_INT
#define SIMDE_MM_FROUND_TO_NEG_INF _MM_FROUND_TO_NEG_INF
#define SIMDE_MM_FROUND_TO_ZERO _MM_FROUND_TO_ZERO

// Float lanes.
#define simde_mm_add_ps _mm_add_ps
#define simde_mm_sub_ps _mm_sub_ps
#define simde_mm_mul_ps _mm_mul_ps
#define simde_mm_div_ps _mm_div_ps
#define simde_mm_sqrt_ps _mm_sqrt_ps
#define simde_mm_min_ps _mm_min_ps
#define simde_mm_max_ps _mm_max_ps
#define simde_mm_dp_ps(a, b, mask) _mm_dp_ps((a), (b), (mask))
#define simde_mm_round_ps(a, mode) _mm_round_ps((a), (mode))
#define simde_mm_and_ps _mm_and_ps
#define simde_mm_andnot_ps _mm_andnot_ps
#define simde_mm_or_ps _mm_or_ps
#define simde_mm_xor_ps _mm_xor_ps
#define simde_mm_cmpeq_ps _mm_cmpeq_ps
#define simde_mm_cmpge_ps _mm_cmpge_ps
#define simde_mm_cmpgt_ps _mm_cmpgt_ps
#define simde_mm_cmple_ps _mm_cmple_ps
#define simde_mm_cmplt_ps _mm_cmplt_ps
#define simde_mm_blend_ps(a, b, mask) _mm_blend_ps((a), (b), (mask))
#define simde_mm_set1_ps _mm_set1_ps
#define simde_mm_load_ps _mm_load_ps
#define simde_mm_store_ps _mm_store_ps
#define simde_mm_cvtss_f32 _mm_cvtss_f32 // the Level 1 harness

// Integer lanes.
#define simde_mm_add_epi8 _mm_add_epi8
#define simde_mm_add_epi16 _mm_add_epi16
#define simde_mm_add_epi32 _mm_add_epi32
#define simde_mm_sub_epi16 _mm_sub_epi16
#define simde_mm_max_epi32 _mm_max_epi32
#define simde_mm_packs_epi32 _mm_packs_epi32
#define simde_mm_and_si128 _mm_and_si128
#define simde_mm_andnot_si128 _mm_andnot_si128
#define simde_mm_or_si128 _mm_or_si128
#define simde_mm_xor_si128 _mm_xor_si128
#define simde_mm_cmpeq_epi32 _mm_cmpeq_epi32
#define simde_mm_cmpgt_epi32 _mm_cmpgt_epi32
#define simde_mm_alignr_epi8(a, b, count) _mm_alignr_epi8((a), (b), (count))
#define simde_mm_shuffle_epi8 _mm_shuffle_epi8
#define simde_mm_shuffle_epi32(a, order) _mm_shuffle_epi32((a), (order))
#define simde_mm_slli_epi32(a, count) _mm_slli_epi32((a), (count))
#define simde_mm_unpackhi_epi8 _mm_unpackhi_epi8
#define simde_mm_unpackhi_epi16 _mm_unpackhi_epi16
#define simde_mm_unpackhi_epi32 _mm_unpackhi_epi32
#define simde_mm_unpackhi_epi64 _mm_unpackhi_epi64
#define simde_mm_unpacklo_epi8 _mm_unpacklo_epi8
#define simde_mm_unpacklo_epi16 _mm_unpacklo_epi16
#define simde_mm_unpacklo_epi32 _mm_unpacklo_epi32
#define simde_mm_set1_epi8 _mm_set1_epi8
#define simde_mm_set1_epi16 _mm_set1_epi16
#define simde_mm_set1_epi32 _mm_set1_epi32
#define simde_mm_setzero_si128 _mm_setzero_si128
#define simde_mm_load_si128 _mm_load_si128
#define simde_mm_store_si128 _mm_store_si128

// Conversions.
#define simde_mm_castsi128_ps _mm_castsi128_ps
#define simde_mm_cvtepi8_epi16 _mm_cvtepi8_epi16
#define simde_mm_cvtepi16_epi32 _mm_cvtepi16_epi32
#define simde_mm_cvtepi32_ps _mm_cvtepi32_ps
#define simde_mm_cvttps_epi32 _mm_cvttps_epi32
#define simde_mm_load_sd _mm_load_sd
#define simde_mm_cvtsd_si64 _mm_cvtsd_si64
#define simde_mm_cvttsd_si32 _mm_cvttsd_si32
#define simde_mm_cvttsd_si64 _mm_cvttsd_si64

namespace bf::runtime
{

// The two that are not one SSE instruction keep the shape simde gives them: lane by lane for the first and a
// masked vector shift for the second. Another shape with the same bits moves the compiler to swap operands of
// float instructions around it, and on x86 the first operand decides which NaN comes out.
typedef float FloatLanes __attribute__((vector_size(16)));
typedef u32 WordLanes __attribute__((vector_size(16)));

__attribute__((always_inline)) inline __m128 permute_lanes(__m128 value, const int order)
{
    const FloatLanes in = (FloatLanes)value;
    FloatLanes out;
#pragma clang loop vectorize(enable)
    for (std::size_t i = 0; i < 4; ++i)
        out[i] = in[(order >> ((i << 1) & 7)) & 3];
    return (__m128)out;
}

// AVX2 vpsllvd: a count of 32 or more gives zero in that lane.
__attribute__((always_inline)) inline __m128i shift_left_each_u32(__m128i value, __m128i count)
{
    const WordLanes v = (WordLanes)value;
    const WordLanes c = (WordLanes)count;
    return (__m128i)((WordLanes)(c < 32u) & (v << (c & 31u)));
}

} // namespace bf::runtime

#define simde_mm_permute_ps(a, order) ::bf::runtime::permute_lanes((a), (order))
#define simde_mm_sllv_epi32(a, b) ::bf::runtime::shift_left_each_u32((a), (b))
