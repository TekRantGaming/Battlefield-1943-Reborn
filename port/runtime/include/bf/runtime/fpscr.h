// The floating point control state of a guest thread, kept in the host's MXCSR.
//
// csr is a cache of MXCSR. The generated code changes the flush mode only when the cache says it must, so a
// stale cache changes results: code outside that writes MXCSR has to refresh csr.
#pragma once

#include <immintrin.h>

#include "platform.h"

namespace bf::runtime
{

// PowerPC FPSCR[RN].
enum GuestRound : u32
{
    kGuestNearest = 0,
    kGuestTowardZero = 1,
    kGuestUp = 2,
    kGuestDown = 3,
    kGuestRoundMask = 3,
};

inline constexpr u32 kHostRoundShift = 13;
inline constexpr u32 kHostRoundMask = 3u << kHostRoundShift;
inline constexpr u32 kHostFlushToZero = 0x8000;
inline constexpr u32 kHostDenormalsAreZero = 0x0040;
inline constexpr u32 kHostFlushMask = kHostFlushToZero | kHostDenormalsAreZero;
inline constexpr u32 kHostExceptionMasks = 0x1F80;
inline constexpr u32 kGuestOwnedBits = kHostRoundMask | kHostFlushMask;

// MXCSR counts nearest, down, up, toward zero.
inline constexpr u64 kHostToGuestRound[4] = {kGuestNearest, kGuestDown, kGuestUp, kGuestTowardZero};
inline constexpr u64 kGuestToHostRound[4] = {0u << kHostRoundShift, 3u << kHostRoundShift, 2u << kHostRoundShift,
                                             1u << kHostRoundShift};

// The host's MXCSR with no guest register. The Level 1 harness saves and sets it under this name.
struct HostControlWord
{
    static u32 getcsr() noexcept { return _mm_getcsr(); }
    static void setcsr(u32 value) noexcept { _mm_setcsr(value); }
};

struct FPSCRRegister
{
    using Platform = HostControlWord;

    // Every exception masked, as SDK 0.12 has it: a register that a host built must not unmask them when the guest
    // first changes the flush mode.
    u32 csr = kHostExceptionMasks;

    u32 getcsr() noexcept { return Platform::getcsr(); }
    void setcsr(u32 value) noexcept { Platform::setcsr(value); }

    // mffs: the guest's rounding mode.
    u32 loadFromHost() noexcept
    {
        csr = getcsr();
        return (u32)kHostToGuestRound[(csr & kHostRoundMask) >> kHostRoundShift];
    }

    // mtfsf: only the rounding mode comes from the guest.
    void storeFromGuest(u32 value) noexcept
    {
        csr = (csr & ~kHostRoundMask) | kGuestToHostRound[value & kGuestRoundMask];
        setcsr(csr);
    }

    void enableFlushModeUnconditional() noexcept
    {
        csr |= kHostFlushMask;
        setcsr(csr);
    }

    void disableFlushModeUnconditional() noexcept
    {
        csr &= ~kHostFlushMask;
        setcsr(csr);
    }

    void enableFlushMode() noexcept
    {
        if ((csr & kHostFlushMask) != kHostFlushMask) [[unlikely]]
        {
            csr |= kHostFlushMask;
            setcsr(csr);
        }
    }

    void disableFlushMode() noexcept
    {
        if ((csr & kHostFlushMask) != 0) [[unlikely]]
        {
            csr &= ~kHostFlushMask;
            setcsr(csr);
        }
    }

    // The names of SDK 0.12, which its generated code writes. The same work.
    u32 LoadFromHost() noexcept { return loadFromHost(); }
    void StoreToHost(u32 value) noexcept { storeFromGuest(value); }
    void EnableFlushModeUnconditional() noexcept { enableFlushModeUnconditional(); }
    void DisableFlushModeUnconditional() noexcept { disableFlushModeUnconditional(); }
    void EnableFlushMode() noexcept { enableFlushMode(); }
    void DisableFlushMode() noexcept { disableFlushMode(); }
    void SetFlushMode(bool enable) noexcept
    {
        if (enable)
            enableFlushMode();
        else
            disableFlushMode();
    }

    // Puts a saved guest state back and leaves the host's own bits. The whole word would unmask every
    // exception when the saved one is zero.
    void restoreGuestBits(u32 saved) noexcept
    {
        csr = (getcsr() & ~kGuestOwnedBits) | (saved & kGuestOwnedBits);
        setcsr(csr);
    }

    // The start of a guest thread: every host float exception is masked.
    void InitHost() noexcept
    {
        csr = getcsr() | kHostExceptionMasks;
        setcsr(csr);
    }
};

} // namespace bf::runtime
