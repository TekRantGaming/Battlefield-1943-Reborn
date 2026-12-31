// What newer_test.cpp asks of each side. No type of either runtime is here.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bf_newer
{

// Each takes up to three vectors and gives one. A yes or no is a vector of four times 1 or 0.
enum Operation
{
    kLog2,
    kUnsignedToFloat,
    kSignedSaturate,
    kUnsignedSaturate,
    kSignedClamps,
    kUnsignedClamps,
    kPack522, // and what PackD3D returns, added to the first word
    kPack530,
    kPack313,
    kAverageS16,
    kGreaterU16,
    kShiftLeft16,
    kAverageS8,
    kShiftLeft8,
    kAddsU32,
    kAddClamps,
    kPackClamps,
    kShiftRight,
    kPermuteBytes,
    kAndNot,
    kLessOrEqual,
    kOperationCount,
};

enum Store
{
    kLeft,
    kRight,
    kPair,
    kStoreCount,
};

struct Functions
{
    void (*vector)(Operation op, const std::uint32_t *a, const std::uint32_t *b, const std::uint32_t *c,
                   std::uint32_t *out, std::size_t vectors);
    // base is the host place of the guest address 0. right is only for kPair.
    void (*store)(Store op, std::uint8_t *base, std::uint32_t left, std::uint32_t right, const std::uint32_t *value);
    std::uint32_t (*fpscr)(int op, std::uint32_t cached, std::uint32_t value, std::uint32_t *cached_after);
    std::uint32_t (*compare)(int op, std::uint64_t a, std::uint64_t b, std::uint8_t so);
    void (*tables)(std::uint8_t *out);
    std::size_t (*layout)(std::uint32_t *out);
};

inline constexpr int kFpscrOperations = 9;
inline constexpr int kCompareOperations = 8;

} // namespace bf_newer
