// One side of helpers_test.cpp. helpers_ours.cpp and helpers_sdk.cpp each include it after their runtime, with
// BF_SIDE as the name of the side.
#pragma once

#include <cstddef>
#include <cstring>
#include <utility>

#include "helpers_side.h"

namespace BF_SIDE
{
namespace
{

using namespace rex::ppc;
using namespace bf_test;

inline simde__m128i load_int(const std::uint32_t *at)
{
    simde__m128i value;
    std::memcpy(&value, at, 16);
    return value;
}

inline simde__m128 load_float(const std::uint32_t *at)
{
    simde__m128 value;
    std::memcpy(&value, at, 16);
    return value;
}

template <typename T>
inline void store(std::uint32_t *at, T value)
{
    std::memcpy(at, &value, 16);
}

void vector_operation(Operation op, const std::uint32_t *a, const std::uint32_t *b, const std::uint32_t *c,
                      std::uint32_t *out, std::size_t vectors)
{
#define BF_EACH(expression)                          \
    for (std::size_t i = 0; i < vectors * 4; i += 4) \
        store(out + i, expression);                  \
    break

    switch (op)
    {
    case kSignedSaturate: BF_EACH(simde_mm_vctsxs(load_float(a + i)));
    case kUnsignedSaturate: BF_EACH(simde_mm_vctuxs(load_float(a + i)));
    case kUnsignedToFloat: BF_EACH(simde_mm_cvtepu32_ps_(load_int(a + i)));
    case kAddsU32: BF_EACH(simde_mm_adds_epu32(load_int(a + i), load_int(b + i)));
    case kAverageS8: BF_EACH(simde_mm_avg_epi8(load_int(a + i), load_int(b + i)));
    case kAverageS16: BF_EACH(simde_mm_avg_epi16(load_int(a + i), load_int(b + i)));
    case kGreaterU16: BF_EACH(simde_mm_cmpgt_epu16(load_int(a + i), load_int(b + i)));
    case kShiftLeft8: BF_EACH(simde_mm_sllv_epi8(load_int(a + i), load_int(b + i)));
    case kShiftLeft16: BF_EACH(simde_mm_sllv_epi16(load_int(a + i), load_int(b + i)));
    case kShiftLeft32: BF_EACH(simde_mm_sllv_epi32(load_int(a + i), load_int(b + i)));
    case kShiftRight: BF_EACH(simde_mm_vsr(load_int(a + i), load_int(b + i)));
    case kPermuteBytes: BF_EACH(simde_mm_perm_epi8_(load_int(a + i), load_int(b + i), load_int(c + i)));
    case kOperationCount: break;
    }
#undef BF_EACH
}

template <int Order>
void permute_one(const std::uint32_t *a, std::uint32_t *out)
{
    store(out, simde_mm_permute_ps(load_float(a), Order));
}

template <int... Order>
void permute_all(const std::uint32_t *a, std::uint32_t *out, std::integer_sequence<int, Order...>)
{
    (permute_one<Order>(a, out + Order * 4), ...);
}

void permute(const std::uint32_t *a, std::uint32_t *out)
{
    permute_all(a, out, std::make_integer_sequence<int, 256>{});
}

std::uint32_t fpscr(FpscrOperation op, std::uint32_t cached, std::uint32_t value, std::uint32_t *cached_after)
{
    PPCFPSCRRegister state;
    state.csr = cached;
    std::uint32_t result = 0;
    switch (op)
    {
    case kLoadFromHost: result = state.loadFromHost(); break;
    case kStoreFromGuest: state.storeFromGuest(value); break;
    case kEnable: state.enableFlushMode(); break;
    case kDisable: state.disableFlushMode(); break;
    case kEnableAlways: state.enableFlushModeUnconditional(); break;
    case kDisableAlways: state.disableFlushModeUnconditional(); break;
    case kRestore: state.restoreGuestBits(value); break;
    case kInitHost: state.InitHost(); break;
    case kFpscrOperationCount: break;
    }
    *cached_after = state.csr;
    return result;
}

std::uint32_t as_word(const PPCCRRegister &cr)
{
    std::uint32_t out;
    static_assert(sizeof(cr) == sizeof(out));
    std::memcpy(&out, &cr, sizeof(out));
    return out;
}

std::uint32_t compare(Compare op, std::uint64_t a, std::uint64_t b, std::uint8_t so)
{
    PPCCRRegister cr{};
    PPCXERRegister xer{};
    xer.so = so;
    switch (op)
    {
    case kCompareS32: cr.compare<std::int32_t>(static_cast<std::int32_t>(a), static_cast<std::int32_t>(b), xer); break;
    case kCompareU32:
        cr.compare<std::uint32_t>(static_cast<std::uint32_t>(a), static_cast<std::uint32_t>(b), xer);
        break;
    case kCompareS64: cr.compare<std::int64_t>(static_cast<std::int64_t>(a), static_cast<std::int64_t>(b), xer); break;
    case kCompareU64: cr.compare<std::uint64_t>(a, b, xer); break;
    case kCompareFloat:
    {
        double x, y;
        std::memcpy(&x, &a, 8);
        std::memcpy(&y, &b, 8);
        cr.compare(x, y);
        break;
    }
    case kRawRoundTrip:
        cr.set_raw(static_cast<std::uint32_t>(a));
        return as_word(cr) ^ cr.raw() * 0x9E3779B9u;
    case kMaskFloat:
    case kMaskInteger:
    {
        std::uint32_t lanes[4];
        for (int i = 0; i < 4; ++i)
            lanes[i] = static_cast<std::uint32_t>(a >> (i * 16) & 0xFFFF) * 0x10001u;
        if (op == kMaskFloat)
            cr.setFromMask(load_float(lanes), static_cast<int>(b));
        else
            cr.setFromMask(load_int(lanes), static_cast<int>(b));
        break;
    }
    case kCompareCount: break;
    }
    return as_word(cr);
}

void tables(std::uint8_t *out)
{
    std::memcpy(out, VectorMaskL, 256);
    std::memcpy(out + 256, VectorMaskR, 256);
    std::memcpy(out + 512, VectorShiftTableL, 256);
    std::memcpy(out + 768, VectorShiftTableR, 256);
}

std::size_t layout(std::uint32_t *out)
{
    std::size_t n = 0;
#define BF_FIELD(name)                                                  \
    out[n++] = static_cast<std::uint32_t>(offsetof(PPCContext, name)); \
    out[n++] = static_cast<std::uint32_t>(sizeof(PPCContext::name));
#define BF_TEN(prefix, tens)                                                                            \
    BF_FIELD(prefix##tens##0) BF_FIELD(prefix##tens##1) BF_FIELD(prefix##tens##2) BF_FIELD(prefix##tens##3) \
    BF_FIELD(prefix##tens##4) BF_FIELD(prefix##tens##5) BF_FIELD(prefix##tens##6) BF_FIELD(prefix##tens##7) \
    BF_FIELD(prefix##tens##8) BF_FIELD(prefix##tens##9)
    BF_TEN(r, ) BF_TEN(r, 1) BF_TEN(r, 2) BF_FIELD(r30) BF_FIELD(r31)
    BF_FIELD(lr) BF_FIELD(ctr) BF_FIELD(xer) BF_FIELD(reserved) BF_FIELD(msr)
    BF_FIELD(cr0) BF_FIELD(cr1) BF_FIELD(cr2) BF_FIELD(cr3) BF_FIELD(cr4) BF_FIELD(cr5) BF_FIELD(cr6) BF_FIELD(cr7)
    BF_FIELD(fpscr) BF_FIELD(vscr_sat) BF_FIELD(last_indirect_target)
    BF_TEN(f, ) BF_TEN(f, 1) BF_TEN(f, 2) BF_FIELD(f30) BF_FIELD(f31)
    BF_TEN(v, ) BF_TEN(v, 1) BF_TEN(v, 2) BF_TEN(v, 3) BF_TEN(v, 4) BF_TEN(v, 5) BF_TEN(v, 6) BF_TEN(v, 7)
    BF_TEN(v, 8) BF_TEN(v, 9) BF_TEN(v, 10) BF_TEN(v, 11)
    BF_FIELD(v120) BF_FIELD(v121) BF_FIELD(v122) BF_FIELD(v123) BF_FIELD(v124) BF_FIELD(v125) BF_FIELD(v126)
    BF_FIELD(v127)
#undef BF_TEN
#undef BF_FIELD
    out[n++] = sizeof(PPCContext);
    out[n++] = alignof(PPCContext);
    // rex::PPCImageInfo is left out: ours has the fields of SDK 0.12's too, and only our own code reads it.
    out[n++] = sizeof(PPCFuncMapping);
    const PPCContext fresh{};
    out[n++] = fresh.msr;
    out[n++] = fresh.vscr_sat;
    out[n++] = fresh.last_indirect_target;
    return n;
}

} // namespace

const Functions &functions();

const Functions &functions()
{
    static const Functions table{vector_operation, permute, fpscr, compare, tables, layout, hook};
    return table;
}

} // namespace BF_SIDE
