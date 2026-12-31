// Platform core, time group (task T-0034). See time_core.h and README.md.
#include "time_core.h"

#include <chrono>
#include <limits>
#include <numeric>

#include "../thread_name.h"

namespace bf::platform::time {

// Guest memory, big endian, one byte at a time so no host alignment is assumed.

u16 GuestMemory::load16(u32 address) const
{
    const u8 *p = translate(address);
    return static_cast<u16>((p[0] << 8) | p[1]);
}

u32 GuestMemory::load32(u32 address) const
{
    const u8 *p = translate(address);
    return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
}

u64 GuestMemory::load64(u32 address) const
{
    const u8 *p = translate(address);
    u64 v = 0;
    for (int i = 0; i < 8; ++i)
        v = (v << 8) | p[i];
    return v;
}

void GuestMemory::store16(u32 address, u16 value) const
{
    u8 *p = translate(address);
    p[0] = static_cast<u8>(value >> 8);
    p[1] = static_cast<u8>(value);
}

void GuestMemory::store32(u32 address, u32 value) const
{
    u8 *p = translate(address);
    for (int i = 0; i < 4; ++i)
        p[i] = static_cast<u8>(value >> (24 - 8 * i));
}

void GuestMemory::store64(u32 address, u64 value) const
{
    u8 *p = translate(address);
    for (int i = 0; i < 8; ++i)
        p[i] = static_cast<u8>(value >> (56 - 8 * i));
}

// The native clock.

namespace {

constexpr u64 kFileTimeOfUnixEpoch = 116444736000000000ull;  // 1 Jan 1970 in 100 ns units since 1601

u64 host_ticks()
{
    return static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
}

u64 host_system_time()
{
    const auto since_1970 = std::chrono::duration_cast<std::chrono::duration<s64, std::ratio<1, 10000000>>>(
        std::chrono::system_clock::now().time_since_epoch());
    return static_cast<u64>(since_1970.count()) + kFileTimeOfUnixEpoch;
}

}  // namespace

NativeClock::NativeClock(u64 ahead_ms)
    : host_base_(host_ticks() - ahead_ms * (std::chrono::steady_clock::period::den / (1000 * std::chrono::steady_clock::period::num))),
      system_time_base_(host_system_time() - ahead_ms * 10000)
{
}

u64 NativeClock::scale_ticks(u64 host_delta, u64 num, u64 den)
{
    // host_delta * num / den without overflowing 64 bits (ReXGlue's ScaleTicks).
    return host_delta / den * num + host_delta % den * num / den;
}

u32 NativeClock::uptime_millis(u64 guest_ticks)
{
    // ReXGlue holds it at the highest value for good. The game takes the difference of two counts for the time between them, its
    // network among others: with a count that stands no time passes there any more.
    return static_cast<u32>(system_time_offset(guest_ticks) / 10000);
}

u64 NativeClock::guest_tick_count()
{
    // ReXGlue's ratio: guest frequency over host frequency, reduced. Both are known when the program is built, so a reading
    // neither looks for the ratio nor divides: in a match the game reads this clock 250,000 times a second.
    constexpr u64 kHostFrequency = static_cast<u64>(std::chrono::steady_clock::period::den) /
                                   static_cast<u64>(std::chrono::steady_clock::period::num);
    constexpr u64 kCommon = std::gcd(kGuestTickFrequency, kHostFrequency);
    constexpr u64 kNum = kGuestTickFrequency / kCommon;
    constexpr u64 kDen = kHostFrequency / kCommon;
    const s64 since = static_cast<s64>(host_ticks() - host_base_);
    return scale_ticks(since > 0 ? static_cast<u64>(since) : 0, kNum, kDen);
}

u64 NativeClock::guest_system_time()
{
    return system_time_base_ + system_time_offset(guest_tick_count());
}

u32 NativeClock::guest_uptime_millis()
{
    return uptime_millis(guest_tick_count());
}

// The calendar.

namespace {

constexpr s64 kTicksPerMillisecond = 10000;
constexpr s64 kTicksPerSecond = 10000000;
constexpr s64 kTicksPerMinute = 60 * kTicksPerSecond;
constexpr s64 kTicksPerHour = 60 * kTicksPerMinute;
constexpr s64 kTicksPerDay = 24 * kTicksPerHour;

s64 floor_div(s64 a, s64 b)
{
    s64 q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0)))
        --q;
    return q;
}

bool is_leap(s64 year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

u32 last_day(s64 year, u32 month)
{
    static const u8 kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return (month == 2 && is_leap(year)) ? 29u : kDays[month - 1];
}

// Two's complement wrap, for the sums ReXGlue's int64 arithmetic overflows on.
s64 wrap(u64 v)
{
    return static_cast<s64>(v);
}

}  // namespace

void civil_from_days(s64 days, s64 *year, u32 *month, u32 *day)
{
    const s64 z = days + 719468;
    const s64 era = (z >= 0 ? z : z - 146096) / 146097;
    const s64 doe = z - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 d = doy - (153 * mp + 2) / 5 + 1;
    const s64 m = mp < 10 ? mp + 3 : mp - 9;
    *year = yoe + era * 400 + (m <= 2 ? 1 : 0);
    *month = static_cast<u32>(m);
    *day = static_cast<u32>(d);
}

s64 days_from_civil(s64 year, u32 month, u32 day)
{
    const s64 y = year - (month <= 2 ? 1 : 0);
    const s64 era = (y >= 0 ? y : y - 399) / 400;
    const s64 yoe = y - era * 400;
    const s64 mp = month > 2 ? month - 3 : month + 9;
    const s64 doy = (153 * mp + 2) / 5 + day - 1;
    const s64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

u32 weekday_from_days(s64 days)
{
    // std::chrono::weekday of sys_days, c_encoding: 1 Jan 1970 was a Thursday (4).
    const s64 w = (days + 4) % 7;
    return static_cast<u32>(w < 0 ? w + 7 : w);
}

TimeFields time_to_fields(u64 file_time)
{
    // ReXGlue: the FILETIME as a signed count of 100 ns, moved to the 1970 epoch, floored to whole days.
    const s64 since_1970 = wrap(file_time - kFileTimeOfUnixEpoch);
    const s64 days = floor_div(since_1970, kTicksPerDay);
    // 0 up to one day. Near the lowest count days * kTicksPerDay leaves 64 bits; ReXGlue's sum wraps there.
    const s64 in_day = wrap(static_cast<u64>(since_1970) - static_cast<u64>(days) * static_cast<u64>(kTicksPerDay));
    const s64 ms = in_day / kTicksPerMillisecond;         // floored to milliseconds, never negative here

    s64 year = 0;
    u32 month = 0, day = 0;
    civil_from_days(days, &year, &month, &day);

    TimeFields f;
    f.year = static_cast<u16>(year);  // ReXGlue stores the int year in a 16 bit field
    f.month = static_cast<u16>(month);
    f.day = static_cast<u16>(day);
    f.weekday = static_cast<u16>(weekday_from_days(days));
    f.hour = static_cast<u16>(ms / 3600000);
    f.minute = static_cast<u16>(ms / 60000 % 60);
    f.second = static_cast<u16>(ms / 1000 % 60);
    f.milliseconds = static_cast<u16>(ms % 1000);
    return f;
}

bool fields_to_time(const TimeFields &f, u64 *file_time)
{
    // The checks of ReXGlue's RtlTimeFieldsToTime, in its order; the weekday is not read.
    if (f.year < 1601 || f.month < 1 || f.month > 12 || f.day < 1 || f.day > 31 || f.hour > 23 ||
        f.minute > 59 || f.second > 59 || f.milliseconds > 999)
        return false;
    // std::chrono::year holds a short: a year of 32768 or more becomes negative. Its ok() refuses -32768 only.
    const s64 year = f.year >= 32768 ? static_cast<s64>(f.year) - 65536 : static_cast<s64>(f.year);
    if (year == -32768)
        return false;
    if (f.day > last_day(year, f.month))
        return false;
    const s64 days = days_from_civil(year, f.month, f.day);
    // Days to 100 ns, plus the time of day, back to the 1601 epoch. Done modulo 2^64, as the overflow of the
    // signed sums wraps.
    u64 t = static_cast<u64>(days) * static_cast<u64>(kTicksPerDay);
    t += static_cast<u64>(f.hour) * static_cast<u64>(kTicksPerHour);
    t += static_cast<u64>(f.minute) * static_cast<u64>(kTicksPerMinute);
    t += static_cast<u64>(f.second) * static_cast<u64>(kTicksPerSecond);
    t += static_cast<u64>(f.milliseconds) * static_cast<u64>(kTicksPerMillisecond);
    *file_time = t + kFileTimeOfUnixEpoch;
    return true;
}

// The entries.

u32 ke_query_performance_frequency(Clock &clock)
{
    // ReXGlue returns the 64 bit frequency cut to 32 bits.
    return static_cast<u32>(clock.guest_tick_frequency());
}

void ke_query_system_time(const GuestMemory &mem, Clock &clock, u32 time_ptr)
{
    const u64 now = clock.guest_system_time();
    if (time_ptr)
        mem.store64(time_ptr, now);
}

TimeFields load_time_fields(const GuestMemory &mem, u32 a)
{
    TimeFields f;
    f.year = mem.load16(a + 0);
    f.month = mem.load16(a + 2);
    f.day = mem.load16(a + 4);
    f.hour = mem.load16(a + 6);
    f.minute = mem.load16(a + 8);
    f.second = mem.load16(a + 10);
    f.milliseconds = mem.load16(a + 12);
    f.weekday = mem.load16(a + 14);
    return f;
}

void store_time_fields(const GuestMemory &mem, u32 a, const TimeFields &f)
{
    // ReXGlue's order of stores: year, month, day, weekday, hour, minute, second, milliseconds.
    mem.store16(a + 0, f.year);
    mem.store16(a + 2, f.month);
    mem.store16(a + 4, f.day);
    mem.store16(a + 14, f.weekday);
    mem.store16(a + 6, f.hour);
    mem.store16(a + 8, f.minute);
    mem.store16(a + 10, f.second);
    mem.store16(a + 12, f.milliseconds);
}

void rtl_time_to_time_fields(const GuestMemory &mem, u32 time_ptr, u32 fields_ptr)
{
    // ReXGlue reads through both pointers without a check: a null pointer faults there as it would here.
    store_time_fields(mem, fields_ptr, time_to_fields(mem.load64(time_ptr)));
}

u32 rtl_time_fields_to_time(const GuestMemory &mem, u32 fields_ptr, u32 time_ptr)
{
    u64 t = 0;
    if (!fields_to_time(load_time_fields(mem, fields_ptr), &t))
        return 0;
    mem.store64(time_ptr, t);
    return 1;
}

// KeTimeStampBundle.

void time_stamp_bundle_init(const GuestMemory &mem, u32 bundle, Clock &clock)
{
    mem.store64(bundle + 0, 0);
    mem.store64(bundle + 8, 0);
    mem.store32(bundle + kTimeStampBundleTickCount, clock.guest_uptime_millis());
    mem.store32(bundle + 20, 0);
}

void time_stamp_bundle_update(const GuestMemory &mem, u32 bundle, Clock &clock)
{
    mem.store32(bundle + kTimeStampBundleTickCount, clock.guest_uptime_millis());
}

void TimeStampTicker::start(const GuestMemory &mem, u32 bundle, Clock &clock)
{
    stop();
    running_ = true;
    thread_ = std::thread([this, mem, bundle, &clock] {
        name_this_thread("BF Tick");
        while (running_.load()) {
            time_stamp_bundle_update(mem, bundle, clock);
            updates_.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
}

void TimeStampTicker::stop()
{
    running_ = false;
    if (thread_.joinable())
        thread_.join();
}

}  // namespace bf::platform::time
