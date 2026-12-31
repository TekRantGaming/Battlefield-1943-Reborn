// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

#include "../../bf/runtime/vector.h"
#include "../../bf/runtime/vmx.h"
#include "context.h"

// SDK 0.12's names of the vector helpers, for the kinds the game's code uses. A kind that is missing stops the build.
namespace rex::ppc::simd
{

namespace ours = bf::runtime::vector;

template <typename Lane>
simde__m128i AddSaturate(simde__m128i a, simde__m128i b) = delete;
template <>
inline simde__m128i AddSaturate<u32>(simde__m128i a, simde__m128i b)
{
    return ours::simde_mm_adds_epu32(a, b);
}

template <typename Lane>
simde__m128i Average(simde__m128i a, simde__m128i b) = delete;
template <>
inline simde__m128i Average<i8>(simde__m128i a, simde__m128i b)
{
    return ours::simde_mm_avg_epi8(a, b);
}
template <>
inline simde__m128i Average<i16>(simde__m128i a, simde__m128i b)
{
    return ours::simde_mm_avg_epi16(a, b);
}

template <typename Lane>
simde__m128i CompareGreater(simde__m128i a, simde__m128i b) = delete;
template <>
inline simde__m128i CompareGreater<u16>(simde__m128i a, simde__m128i b)
{
    return ours::simde_mm_cmpgt_epu16(a, b);
}

template <typename Lane>
simde__m128i ShiftLeftLanes(simde__m128i a, simde__m128i count) = delete;
template <>
inline simde__m128i ShiftLeftLanes<u16>(simde__m128i a, simde__m128i count)
{
    return ours::simde_mm_sllv_epi16(a, count);
}
template <>
inline simde__m128i ShiftLeftLanes<u8>(simde__m128i a, simde__m128i count)
{
    return ours::simde_mm_sllv_epi8(a, count);
}

template <typename To, typename From>
simde__m128 Convert(simde__m128i value) = delete;
template <>
inline simde__m128 Convert<f32, u32>(simde__m128i value)
{
    return ours::simde_mm_cvtepu32_ps_(value);
}

template <typename To, typename From>
simde__m128i ConvertSaturate(simde__m128 value) = delete;
template <>
inline simde__m128i ConvertSaturate<i32, f32>(simde__m128 value)
{
    return ours::simde_mm_vctsxs(value);
}
template <>
inline simde__m128i ConvertSaturate<u32, f32>(simde__m128 value)
{
    return ours::simde_mm_vctuxs(value);
}

inline simde__m128i PermuteBytes(simde__m128i a, simde__m128i b, simde__m128i control)
{
    return ours::simde_mm_perm_epi8_(a, b, control);
}
inline simde__m128i ShiftRightBits(simde__m128i a, simde__m128i b)
{
    return ours::simde_mm_vsr(a, b);
}

template <bool Signed>
bool IsConvertSaturating(simde__m128 value)
{
    return ours::conversion_clamps<Signed>(value);
}
template <u32 Bits, bool Signed>
bool IsAddSaturating(simde__m128i a, simde__m128i b)
{
    static_assert(Bits == 32 && !Signed, "the game asks for unsigned words only");
    return ours::add_words_clamps(a, b);
}
template <u32 Bits, bool Signed>
bool IsPackSaturating(simde__m128i a, simde__m128i b)
{
    static_assert(Bits == 32 && Signed, "the game asks for signed words to signed halfwords only");
    return ours::pack_words_clamps(a, b);
}

template <u32 Kind, u32 Mask, u32 Shift>
u8 PackD3D(VRegister &to, const VRegister &from)
{
    return ours::pack_d3d<Kind, Mask, Shift>(to, from);
}

inline void StoreVectorLeft(u8 *to, u32 address, simde__m128i value)
{
    ours::store_left(to, address, value);
}
inline void StoreVectorRight(u8 *to, u32 address, simde__m128i value)
{
    ours::store_right(to, address, value);
}
inline void StoreVectorPair(u8 *left_to, u32 left, u8 *right_to, u32 right, simde__m128i value)
{
    ours::store_pair(left_to, left, right_to, right, value);
}

} // namespace rex::ppc::simd

// The generated code takes the tables at global scope.
inline constexpr const u8 (&kVectorMaskL)[256] = bf::runtime::vector::mask_left.bytes;
inline constexpr const u8 (&kVectorMaskR)[256] = bf::runtime::vector::mask_right.bytes;
inline constexpr const u8 (&kVectorShiftTableL)[256] = bf::runtime::vector::shift_left.bytes;
inline constexpr const u8 (&kVectorShiftTableR)[256] = bf::runtime::vector::shift_right.bytes;
