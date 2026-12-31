// What helpers_test.cpp asks of each side. No type of either runtime is here.
#pragma once

#include <cstddef>
#include <cstdint>

struct PPCContext;

namespace bf_test
{

enum Operation
{
    kSignedSaturate,
    kUnsignedSaturate,
    kUnsignedToFloat,
    kAddsU32,
    kAverageS8,
    kAverageS16,
    kGreaterU16,
    kShiftLeft8,
    kShiftLeft16,
    kShiftLeft32,
    kShiftRight,
    kPermuteBytes,
    kOperationCount,
};

enum FpscrOperation
{
    kLoadFromHost,
    kStoreFromGuest,
    kEnable,
    kDisable,
    kEnableAlways,
    kDisableAlways,
    kRestore,
    kInitHost,
    kFpscrOperationCount,
};

enum Compare
{
    kCompareS32,
    kCompareU32,
    kCompareS64,
    kCompareU64,
    kCompareFloat,
    kRawRoundTrip,
    kMaskFloat,
    kMaskInteger,
    kCompareCount,
};

struct Functions
{
    void (*vector)(Operation op, const std::uint32_t *a, const std::uint32_t *b, const std::uint32_t *c,
                   std::uint32_t *out, std::size_t vectors);
    // Every order, 256 vectors out.
    void (*permute)(const std::uint32_t *a, std::uint32_t *out);
    std::uint32_t (*fpscr)(FpscrOperation op, std::uint32_t cached, std::uint32_t value, std::uint32_t *cached_after);
    std::uint32_t (*compare)(Compare op, std::uint64_t a, std::uint64_t b, std::uint8_t so);
    void (*tables)(std::uint8_t *out);
    std::size_t (*layout)(std::uint32_t *out);
    void (*hook)(int signature, PPCContext &ctx, std::uint8_t *base);
};

inline constexpr int kHookSignatures = 8;

// The host functions the typed hooks of both sides wrap. They keep what they got.
extern std::uint64_t g_hook_got[16];
std::uint32_t hook_many(std::uint32_t a, std::int32_t b, std::uint16_t c, std::int8_t d, std::uint32_t e,
                        std::uint32_t f, std::uint32_t g, std::uint32_t h, std::uint32_t i, std::uint32_t j);
float hook_floats(float a, double b, std::uint32_t c, float d, double e);
double hook_float_tail(float a, float b, float c, float d, float e, float f, float g, float h, float i, float j,
                       float k, float l, float m, float n);
std::uint8_t *hook_pointer(std::uint8_t *a, std::uint32_t offset);
std::int32_t hook_negative(std::int32_t a);
void hook_nothing();
bool hook_bool(bool a, std::uint64_t b);
std::int64_t hook_wide(std::int64_t a);

} // namespace bf_test
