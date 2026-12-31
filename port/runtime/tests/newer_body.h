// One side of newer_test.cpp: SDK 0.12's names, as the game's code of its generator uses them. newer_ours.cpp and
// newer_sdk.cpp each include it after their runtime, with BF_SIDE as the name of the side.
#pragma once

#include <cstddef>
#include <cstring>

#include "newer_side.h"

namespace BF_SIDE
{
namespace
{

using namespace rex::ppc;
using namespace bf_newer;

template <typename T>
inline T load(const std::uint32_t *at)
{
    T value;
    std::memcpy(&value, at, 16);
    return value;
}

template <typename T>
inline void store(std::uint32_t *at, T value)
{
    std::memcpy(at, &value, 16);
}

inline void store_flag(std::uint32_t *at, bool value)
{
    at[0] = at[1] = at[2] = at[3] = value;
}

template <std::uint32_t Kind, std::uint32_t Mask, std::uint32_t Shift>
inline void pack(const std::uint32_t *from, const std::uint32_t *before, std::uint32_t *out)
{
    VRegister to, source;
    std::memcpy(&to, before, 16);
    std::memcpy(&source, from, 16);
    const auto clamped = simd::PackD3D<Kind, Mask, Shift>(to, source);
    std::memcpy(out, &to, 16);
    out[0] += clamped;
}

void vector_operation(Operation op, const std::uint32_t *a, const std::uint32_t *b, const std::uint32_t *c,
                      std::uint32_t *out, std::size_t vectors)
{
    using I = simde__m128i;
    using F = simde__m128;
#define BF_EACH(statement)                           \
    for (std::size_t i = 0; i < vectors * 4; i += 4) \
        statement;                                   \
    break
    switch (op)
    {
    case kLog2: BF_EACH(store(out + i, simd::Log2Estimate(load<F>(a + i), true)));
    case kUnsignedToFloat: BF_EACH(store(out + i, (simd::Convert<f32, u32>(load<I>(a + i)))));
    case kSignedSaturate: BF_EACH(store(out + i, (simd::ConvertSaturate<i32, f32>(load<F>(a + i)))));
    case kUnsignedSaturate: BF_EACH(store(out + i, (simd::ConvertSaturate<u32, f32>(load<F>(a + i)))));
    case kSignedClamps: BF_EACH(store_flag(out + i, simd::IsConvertSaturating<true>(load<F>(a + i))));
    case kUnsignedClamps: BF_EACH(store_flag(out + i, simd::IsConvertSaturating<false>(load<F>(a + i))));
    case kPack522: BF_EACH((pack<5, 2, 2>(a + i, b + i, out + i)));
    case kPack530: BF_EACH((pack<5, 3, 0>(a + i, b + i, out + i)));
    case kPack313: BF_EACH((pack<3, 1, 3>(a + i, b + i, out + i)));
    case kAverageS16: BF_EACH(store(out + i, simd::Average<i16>(load<I>(a + i), load<I>(b + i))));
    case kGreaterU16: BF_EACH(store(out + i, simd::CompareGreater<u16>(load<I>(a + i), load<I>(b + i))));
    case kShiftLeft16: BF_EACH(store(out + i, simd::ShiftLeftLanes<u16>(load<I>(a + i), load<I>(b + i))));
    case kAverageS8: BF_EACH(store(out + i, simd::Average<i8>(load<I>(a + i), load<I>(b + i))));
    case kShiftLeft8: BF_EACH(store(out + i, simd::ShiftLeftLanes<::u8>(load<I>(a + i), load<I>(b + i))));
    case kAddsU32: BF_EACH(store(out + i, simd::AddSaturate<u32>(load<I>(a + i), load<I>(b + i))));
    case kAddClamps: BF_EACH(store_flag(out + i, (simd::IsAddSaturating<32, false>(load<I>(a + i), load<I>(b + i)))));
    case kPackClamps: BF_EACH(store_flag(out + i, (simd::IsPackSaturating<32, true>(load<I>(a + i), load<I>(b + i)))));
    case kShiftRight: BF_EACH(store(out + i, simd::ShiftRightBits(load<I>(a + i), load<I>(b + i))));
    case kPermuteBytes:
        BF_EACH(store(out + i, simd::PermuteBytes(load<I>(a + i), load<I>(b + i), load<I>(c + i))));
    case kAndNot: BF_EACH(store(out + i, simde_mm_andnot_ps(load<F>(a + i), load<F>(b + i))));
    case kLessOrEqual: BF_EACH(store(out + i, simde_mm_cmple_ps(load<F>(a + i), load<F>(b + i))));
    case kOperationCount: break;
    }
#undef BF_EACH
}

void store_operation(Store op, std::uint8_t *base, std::uint32_t left, std::uint32_t right, const std::uint32_t *value)
{
    const auto v = load<simde__m128i>(value);
    switch (op)
    {
    case kLeft: simd::StoreVectorLeft(base + left, left, v); break;
    case kRight: simd::StoreVectorRight(base + (left & ~15u), left, v); break;
    case kPair: simd::StoreVectorPair(base + left, left, base + (right & ~15u), right, v); break;
    case kStoreCount: break;
    }
}

std::uint32_t fpscr(int op, std::uint32_t cached, std::uint32_t value, std::uint32_t *cached_after)
{
    PPCContext ctx{};
    auto &state = ctx.fpscr;
    std::uint32_t result = state.csr;
    state.csr = cached;
    switch (op)
    {
    case 0: result = state.LoadFromHost(); break;
    case 1: state.StoreToHost(value); break;
    case 2: state.EnableFlushMode(); break;
    case 3: state.DisableFlushMode(); break;
    case 4: state.EnableFlushModeUnconditional(); break;
    case 5: state.DisableFlushModeUnconditional(); break;
    case 6: state.SetFlushMode((value & 1) != 0); break;
    case 7: state.InitHost(); break;
    case 8: break; // what a new register holds
    }
    *cached_after = state.csr;
    return result;
}

std::uint32_t compare(int op, std::uint64_t a, std::uint64_t b, std::uint8_t so)
{
    PPCCRRegister cr{};
    PPCXERRegister xer{};
    xer.so = so;
    std::uint32_t lanes[4];
    for (int i = 0; i < 4; ++i)
        lanes[i] = static_cast<std::uint32_t>(a >> (i * 16) & 0xFFFF) * 0x10001u;
    switch (op)
    {
    case 0: cr.Compare<i32>(static_cast<i32>(a), static_cast<i32>(b), xer); break;
    case 1: cr.Compare<u32>(static_cast<u32>(a), static_cast<u32>(b), xer); break;
    case 2: cr.Compare<i64>(static_cast<i64>(a), static_cast<i64>(b), xer); break;
    case 3: cr.Compare<u64>(a, b, xer); break;
    case 4:
    {
        double x, y;
        std::memcpy(&x, &a, 8);
        std::memcpy(&y, &b, 8);
        cr.Compare(x, y);
        break;
    }
    case 5: cr.SetRaw(static_cast<std::uint32_t>(a)); break;
    case 6: cr.SetFromMask(load<simde__m128>(lanes), static_cast<int>(b)); break;
    case 7: cr.SetFromMask(load<simde__m128i>(lanes), static_cast<int>(b)); break;
    }
    std::uint32_t out;
    static_assert(sizeof(cr) == sizeof(out));
    std::memcpy(&out, &cr, sizeof(out));
    return out ^ cr.GetRaw() * 0x9E3779B9u;
}

void tables(std::uint8_t *out)
{
    std::memcpy(out, kVectorMaskL, 256);
    std::memcpy(out + 256, kVectorMaskR, 256);
    std::memcpy(out + 512, kVectorShiftTableL, 256);
    std::memcpy(out + 768, kVectorShiftTableR, 256);
}

std::size_t layout(std::uint32_t *out)
{
    std::size_t n = 0;
#define BF_FIELD(name)                                                 \
    out[n++] = static_cast<std::uint32_t>(offsetof(PPCContext, name)); \
    out[n++] = static_cast<std::uint32_t>(sizeof(PPCContext::name));
#define BF_TEN(prefix, tens)                                                                                \
    BF_FIELD(prefix##tens##0) BF_FIELD(prefix##tens##1) BF_FIELD(prefix##tens##2) BF_FIELD(prefix##tens##3) \
    BF_FIELD(prefix##tens##4) BF_FIELD(prefix##tens##5) BF_FIELD(prefix##tens##6) BF_FIELD(prefix##tens##7) \
    BF_FIELD(prefix##tens##8) BF_FIELD(prefix##tens##9)
    BF_TEN(r, ) BF_TEN(r, 1) BF_TEN(r, 2) BF_FIELD(r30) BF_FIELD(r31)
    BF_FIELD(lr) BF_FIELD(ctr) BF_FIELD(xer) BF_FIELD(reserved) BF_FIELD(msr)
    BF_FIELD(cr0) BF_FIELD(cr1) BF_FIELD(cr2) BF_FIELD(cr3) BF_FIELD(cr4) BF_FIELD(cr5) BF_FIELD(cr6) BF_FIELD(cr7)
    BF_FIELD(fpscr) BF_FIELD(last_indirect_target)
    BF_TEN(f, ) BF_TEN(f, 1) BF_TEN(f, 2) BF_FIELD(f30) BF_FIELD(f31)
    BF_TEN(v, ) BF_TEN(v, 1) BF_TEN(v, 2) BF_TEN(v, 3) BF_TEN(v, 4) BF_TEN(v, 5) BF_TEN(v, 6) BF_TEN(v, 7)
    BF_TEN(v, 8) BF_TEN(v, 9) BF_TEN(v, 10) BF_TEN(v, 11)
    BF_FIELD(v120) BF_FIELD(v121) BF_FIELD(v122) BF_FIELD(v123) BF_FIELD(v124) BF_FIELD(v125) BF_FIELD(v126)
    BF_FIELD(v127)
#undef BF_TEN
#undef BF_FIELD
    out[n++] = static_cast<std::uint32_t>(offsetof(PPCContext, vscr) + offsetof(PPCVSCRRegister, sat));
    out[n++] = sizeof(PPCContext);
    out[n++] = alignof(PPCContext);
    out[n++] = sizeof(PPCFuncMapping);
    PPCContext fresh{};
    out[n++] = fresh.msr;
    out[n++] = fresh.last_indirect_target;
    out[n++] = fresh.fpscr.csr;
    out[n++] = fresh.vscr.sat;
    return n;
}

} // namespace

const Functions &functions();

const Functions &functions()
{
    static const Functions table{vector_operation, store_operation, fpscr, compare, tables, layout};
    return table;
}

} // namespace BF_SIDE
