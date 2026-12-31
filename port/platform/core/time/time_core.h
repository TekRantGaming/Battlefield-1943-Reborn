// Platform core, time group (task T-0034): the kernel's clock and calendar calls on guest memory, without
// ReXGlue. The results are those ReXGlue gives today on Windows (xboxkrnl_threading.cpp, xboxkrnl_rtl.cpp of
// Reborn v0.4.8-testing); README.md says where ReXGlue on Linux differs.
//
// Guest memory is the Xbox byte order: every load and store here goes through the helpers below.
#pragma once

#include <atomic>
#include <cstdint>
#include <thread>

namespace bf::platform::time {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s64 = std::int64_t;

// The guest's address space as the host sees it: the host address is base plus the address.
struct GuestMemory {
    u8 *base = nullptr;

    u8 *translate(u32 address) const { return base + address; }
    u16 load16(u32 address) const;
    u32 load32(u32 address) const;
    u64 load64(u32 address) const;
    void store16(u32 address, u16 value) const;
    void store32(u32 address, u32 value) const;
    void store64(u32 address, u64 value) const;
};

// The guest clock. In the program every guest time source, mftb too, asks one clock (port/app/src/bind_time.cpp). NativeClock
// below is the one on the host's own time.
class Clock {
public:
    virtual u64 guest_tick_frequency() = 0;  // ticks a second of the guest's time base
    virtual u64 guest_system_time() = 0;     // FILETIME: 100 ns units since 1 Jan 1601
    virtual u32 guest_uptime_millis() = 0;   // milliseconds since the guest clock started
};

// Our own clock, with the arithmetic of ReXGlue's clock at time scale 1.0 (src/core/clock.cpp, the lock free
// path): 50 MHz guest ticks counted from the host's steady clock, the system time base taken at start.
class NativeClock final : public Clock {
public:
    static constexpr u64 kGuestTickFrequency = 50000000;  // runtime.cpp: set_guest_tick_frequency(50000000)

    // ahead_ms: the guest clock says that it has run for so long already (a test of a program that has run for weeks). The
    // date is not moved by it.
    explicit NativeClock(u64 ahead_ms = 0);
    u64 guest_tick_frequency() override { return kGuestTickFrequency; }
    u64 guest_system_time() override;
    u32 guest_uptime_millis() override;
    u64 guest_tick_count();

    // The pieces, for the tests: ticks from a host delta, and the times from a tick count.
    static u64 scale_ticks(u64 host_delta, u64 num, u64 den);
    static u64 system_time_offset(u64 guest_ticks) { return guest_ticks / 5; }  // 10 MHz over 50 MHz
    // Goes round to 0 after 49.7 days, as the console's count does.
    static u32 uptime_millis(u64 guest_ticks);

private:
    u64 host_base_;
    u64 system_time_base_;
};

// The 16 byte TIME_FIELDS of the kernel, all fields 16 bit.
struct TimeFields {
    u16 year = 0;
    u16 month = 0;
    u16 day = 0;
    u16 hour = 0;
    u16 minute = 0;
    u16 second = 0;
    u16 milliseconds = 0;
    u16 weekday = 0;  // 0 is Sunday
};
constexpr u32 kTimeFieldsSize = 16;

// The calendar of RtlTimeToTimeFields and RtlTimeFieldsToTime, as ReXGlue computes it with std::chrono on
// Windows. Signed overflow, which ReXGlue's arithmetic has for times beyond about 29000 years, wraps here.
TimeFields time_to_fields(u64 file_time);
bool fields_to_time(const TimeFields &fields, u64 *file_time);

// Proleptic Gregorian days since 1 Jan 1970, and back (the algorithms std::chrono uses).
void civil_from_days(s64 days, s64 *year, u32 *month, u32 *day);
s64 days_from_civil(s64 year, u32 month, u32 day);
u32 weekday_from_days(s64 days);

// The entries, on guest registers already read: a pointer argument is its guest address (0 is null).
u32 ke_query_performance_frequency(Clock &clock);
void ke_query_system_time(const GuestMemory &mem, Clock &clock, u32 time_ptr);
void rtl_time_to_time_fields(const GuestMemory &mem, u32 time_ptr, u32 fields_ptr);
u32 rtl_time_fields_to_time(const GuestMemory &mem, u32 fields_ptr, u32 time_ptr);

TimeFields load_time_fields(const GuestMemory &mem, u32 address);
void store_time_fields(const GuestMemory &mem, u32 address, const TimeFields &fields);

// KeTimeStampBundle, the variable import (ordinal 0xAD). The game's GetTickCount (fn_827D8B98) reads its word at
// +16. ReXGlue allocates 24 bytes, stores zero in the two times and in +20, and writes the guest uptime in
// milliseconds at +16 every millisecond (xboxkrnl_module.cpp).
constexpr u32 kTimeStampBundleSize = 24;
constexpr u32 kTimeStampBundleTickCount = 16;
void time_stamp_bundle_init(const GuestMemory &mem, u32 bundle, Clock &clock);
void time_stamp_bundle_update(const GuestMemory &mem, u32 bundle, Clock &clock);

// A host thread that updates the bundle every millisecond. Not started inside Reborn while ReXGlue's own
// timer writes the same word (README.md).
class TimeStampTicker {
public:
    ~TimeStampTicker() { stop(); }
    void start(const GuestMemory &mem, u32 bundle, Clock &clock);
    void stop();
    u64 updates() const { return updates_.load(); }

private:
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<u64> updates_{0};
};

}  // namespace bf::platform::time
