// What the differential test gives each side, and what each side gives back.
// No type of either runtime is here, so both sides can include it.
#pragma once

#include <cstdint>

struct PPCContext;

namespace bf_test
{

using Function = void(PPCContext &, std::uint8_t *);

// The same answers for both sides, and a trace of what was asked.
struct Host
{
    Function *(*resolve)(std::uint32_t target);
    std::uint64_t (*time_base)();
    bool (*device_load)(std::uint32_t address, std::uint32_t *value);
    bool (*device_store)(std::uint32_t address, std::uint32_t value);
    void (*import)(std::uint32_t index, PPCContext &ctx, std::uint8_t *base);
};

inline constexpr std::uint32_t kCodeBase = 0x82160000;
inline constexpr std::uint32_t kCodeSize = 0x94A1BC;
inline constexpr std::uint32_t kImageBase = 0x82000000;
inline constexpr std::uint32_t kImageSize = 0xDB0000;
inline constexpr std::uint32_t kThunkReserve = 0x10000;
inline constexpr std::uint32_t kTableBase = kImageBase + kImageSize;
inline constexpr std::uint32_t kTableSize = (kCodeSize + kThunkReserve) * 2;

#if defined(_WIN32)
#define BF_TEST_EXPORT extern "C" __declspec(dllexport)
#else
#define BF_TEST_EXPORT extern "C" __attribute__((visibility("default")))
#endif

// Fills the side's table in the guest space given. Returns the size of its context, or 0 on a fault in the
// set up.
using Setup = std::uint32_t (*)(std::uint8_t *base, const Host *host);

} // namespace bf_test
