// Host tests of the time group (task T-0034), without the game and without ReXGlue.
//
// The reference for the calendar is ReXGlue's own std::chrono arithmetic (RtlTimeToTimeFields_entry and
// RtlTimeFieldsToTime_entry of xboxkrnl_rtl.cpp, WinSystemClock of chrono.h), written again here with the same
// std::chrono calls. Built with Visual Studio's clang on Windows it uses Microsoft's library, as the private
// Reborn build does; built with g++ on Linux it uses libstdc++, as Reborn's Linux build does. tests/run.py builds
// it with -fwrapv, so the reference's signed overflows wrap as the shipped code's do in practice.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#include "../time_core.h"

using namespace bf::platform::time;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char *what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        if (g_failures < 40)
            std::printf("FAIL: %s\n", what);
    }
}

// What the library's system_clock counts in, to know where the reference itself overflows.
constexpr bool kSystemClockIs100ns =
    std::ratio_equal_v<std::chrono::system_clock::period, std::ratio<1, 10000000>>;

using hundred_ns = std::chrono::duration<s64, std::ratio<1, 10000000>>;
constexpr s64 kUnixEpochSeconds = 11644473600;

// ReXGlue's RtlTimeToTimeFields_entry, with WinSystemClock::from_file_time and to_sys spelled out.
TimeFields reference_to_fields(u64 file_time)
{
    using sys_duration = std::chrono::system_clock::duration;
    const hundred_ns tp{static_cast<s64>(file_time)};
    const auto dp_100ns = tp + std::chrono::seconds{-kUnixEpochSeconds};
    const auto cdp = std::chrono::duration_cast<sys_duration>(dp_100ns);
    const std::chrono::system_clock::time_point t{cdp};
    const auto dp = std::chrono::floor<std::chrono::days>(t);
    const auto ymd = std::chrono::year_month_day{dp};
    const auto wd = std::chrono::weekday{dp};
    const auto time = std::chrono::hh_mm_ss{std::chrono::floor<std::chrono::milliseconds>(t - dp)};
    TimeFields f;
    f.year = static_cast<u16>(static_cast<int>(ymd.year()));
    f.month = static_cast<u16>(static_cast<unsigned>(ymd.month()));
    f.day = static_cast<u16>(static_cast<unsigned>(ymd.day()));
    f.weekday = static_cast<u16>(wd.c_encoding());
    f.hour = static_cast<u16>(time.hours().count());
    f.minute = static_cast<u16>(time.minutes().count());
    f.second = static_cast<u16>(time.seconds().count());
    f.milliseconds = static_cast<u16>(time.subseconds().count());
    return f;
}

// ReXGlue's RtlTimeFieldsToTime_entry, with WinSystemClock::from_sys and to_file_time spelled out.
bool reference_to_time(const TimeFields &f, u64 *out)
{
    if (f.year < 1601 || f.month < 1 || f.month > 12 || f.day < 1 || f.day > 31 || f.hour > 23 || f.minute > 59 ||
        f.second > 59 || f.milliseconds > 999)
        return false;
    const auto year = std::chrono::year{f.year};
    const auto month = std::chrono::month{f.month};
    const auto day = std::chrono::day{f.day};
    const auto ymd = std::chrono::year_month_day{year, month, day};
    if (!ymd.ok())
        return false;
    const auto dp = static_cast<std::chrono::sys_days>(ymd);
    std::chrono::system_clock::time_point time = dp;
    time += std::chrono::hours{f.hour};
    time += std::chrono::minutes{f.minute};
    time += std::chrono::seconds{f.second};
    time += std::chrono::milliseconds{f.milliseconds};
    const auto ctp = std::chrono::time_point_cast<hundred_ns>(time);
    const hundred_ns d = ctp.time_since_epoch() - std::chrono::seconds{-kUnixEpochSeconds};
    *out = static_cast<u64>(d.count());
    return true;
}

bool same(const TimeFields &a, const TimeFields &b)
{
    return a.year == b.year && a.month == b.month && a.day == b.day && a.hour == b.hour && a.minute == b.minute &&
           a.second == b.second && a.milliseconds == b.milliseconds && a.weekday == b.weekday;
}

// Where a library whose system_clock counts nanoseconds overflows: about 1678 to 2262.
bool reference_in_range_to_fields(u64 file_time)
{
    if (kSystemClockIs100ns)
        return true;
    const s64 since_1970 = static_cast<s64>(file_time - 116444736000000000ull);
    return since_1970 > -92000000000000000ll && since_1970 < 92000000000000000ll;
}

bool reference_in_range_to_time(const TimeFields &f)
{
    if (kSystemClockIs100ns)
        return true;
    return f.year >= 1678 && f.year <= 2261;
}

u64 file_time_of(int y, unsigned m, unsigned d, int h = 0, int mi = 0, int s = 0, int ms = 0)
{
    const auto days = std::chrono::sys_days{std::chrono::year{y} / std::chrono::month{m} / std::chrono::day{d}};
    const s64 since_1970 = static_cast<s64>(days.time_since_epoch().count()) * 864000000000ll +
                           ((h * 60ll + mi) * 60ll + s) * 10000000ll + ms * 10000ll;
    return static_cast<u64>(since_1970) + 116444736000000000ull;
}

void test_known_dates()
{
    // 1 Jan 1601 00:00 was a Monday; 1 Jan 1970 a Thursday; 29 Feb 2000 a Tuesday.
    TimeFields f = time_to_fields(0);
    check(f.year == 1601 && f.month == 1 && f.day == 1 && f.weekday == 1 && f.hour == 0, "1601-01-01 Monday");
    f = time_to_fields(116444736000000000ull);
    check(f.year == 1970 && f.month == 1 && f.day == 1 && f.weekday == 4, "1970-01-01 Thursday");
    f = time_to_fields(file_time_of(2000, 2, 29, 23, 59, 59, 999));
    check(f.year == 2000 && f.month == 2 && f.day == 29 && f.hour == 23 && f.minute == 59 && f.second == 59 &&
              f.milliseconds == 999 && f.weekday == 2,
          "2000-02-29 23:59:59.999 Tuesday");
    f = time_to_fields(116444736000000000ull - 1);
    check(f.year == 1969 && f.month == 12 && f.day == 31 && f.hour == 23 && f.minute == 59 && f.second == 59 &&
              f.milliseconds == 999 && f.weekday == 3,
          "one tick before 1970 floors to 1969-12-31 23:59:59.999");
    // 100 ns ticks under a millisecond are dropped.
    f = time_to_fields(file_time_of(2026, 11, 21, 12, 0, 0, 5) + 9999);
    check(f.milliseconds == 5 && f.day == 21 && f.month == 11, "ticks under a millisecond floored");

    u64 t = 0;
    TimeFields in{2026, 11, 21, 15, 30, 45, 123, 0};
    check(fields_to_time(in, &t) && t == file_time_of(2026, 11, 21, 15, 30, 45, 123), "fields to time 2026");
    in = TimeFields{1601, 1, 1, 0, 0, 0, 0, 6};
    check(fields_to_time(in, &t) && t == 0, "1601-01-01 is zero, the weekday is not read");
    in = TimeFields{2023, 2, 29, 0, 0, 0, 0, 0};
    check(!fields_to_time(in, &t), "29 Feb 2023 refused");
    in = TimeFields{2024, 2, 29, 0, 0, 0, 0, 0};
    check(fields_to_time(in, &t), "29 Feb 2024 taken");
    in = TimeFields{1900, 2, 29, 0, 0, 0, 0, 0};
    check(!fields_to_time(in, &t), "29 Feb 1900 refused");
    in = TimeFields{1600, 1, 1, 0, 0, 0, 0, 0};
    check(!fields_to_time(in, &t), "1600 refused");
    in = TimeFields{2026, 4, 31, 0, 0, 0, 0, 0};
    check(!fields_to_time(in, &t), "31 April refused");
    in = TimeFields{32768, 1, 1, 0, 0, 0, 0, 0};
    check(!fields_to_time(in, &t), "year 32768 (short -32768) refused");
    in = TimeFields{32769, 1, 1, 0, 0, 0, 0, 0};
    check(fields_to_time(in, &t), "year 32769 (short -32767) taken, as std::chrono does");
}

void test_calendar_against_reference()
{
    std::mt19937_64 rng(0xB1943);
    std::vector<u64> inputs = {0,
                               1,
                               116444736000000000ull,
                               116444736000000000ull - 1,
                               0x7FFFFFFFFFFFFFFFull,
                               0x8000000000000000ull,
                               0xFFFFFFFFFFFFFFFFull,
                               2650467743999999999ull,
                               file_time_of(2000, 2, 29),
                               file_time_of(2100, 3, 1),
                               file_time_of(1900, 3, 1)};
    for (int i = 0; i < 600000; ++i) {
        inputs.push_back(rng());                               // anything
        inputs.push_back(rng() % 2650467744000000000ull);      // 1601 to 30827
        inputs.push_back(133000000000000000ull + rng() % 63000000000000000ull);  // about 2022 to 2222
    }
    long compared = 0, outside = 0, outside_differ = 0;
    int shown = 0;
    for (u64 v : inputs) {
        const TimeFields ours = time_to_fields(v);
        const TimeFields ref = reference_to_fields(v);
        if (reference_in_range_to_fields(v)) {
            ++compared;
            const bool ok = same(ours, ref);
            if (!ok && shown++ < 5)
                std::printf("  to fields %016llX: ours %u-%u-%u %u:%u:%u.%u w%u, reference %u-%u-%u %u:%u:%u.%u w%u\n",
                            static_cast<unsigned long long>(v), ours.year, ours.month, ours.day, ours.hour,
                            ours.minute, ours.second, ours.milliseconds, ours.weekday, ref.year, ref.month, ref.day,
                            ref.hour, ref.minute, ref.second, ref.milliseconds, ref.weekday);
            check(ok, "RtlTimeToTimeFields equal to the reference");
        } else {
            ++outside;
            outside_differ += !same(ours, ref);
        }
    }
    std::printf("time to fields: %ld compared with the reference", compared);
    if (outside)
        std::printf("; %ld outside the library's range, %ld of them differ", outside, outside_differ);
    std::printf("\n");

    compared = outside = outside_differ = 0;
    shown = 0;
    const u16 year_picks[] = {0, 1600, 1601, 1677, 1678, 1969, 1970, 2261, 2262, 30827, 30828, 32767, 32768, 32769,
                              65535};
    for (int i = 0; i < 1500000; ++i) {
        TimeFields f;
        const u64 r = rng();
        switch (r % 4) {
        case 0: f.year = year_picks[(r >> 8) % (sizeof year_picks / sizeof year_picks[0])]; break;
        case 1: f.year = static_cast<u16>(1601 + (r >> 8) % 29227); break;
        case 2: f.year = static_cast<u16>(1990 + (r >> 8) % 100); break;
        default: f.year = static_cast<u16>(r >> 8); break;
        }
        const u64 s = rng();
        f.month = static_cast<u16>(s % 14);
        f.day = static_cast<u16>((s >> 8) % 33);
        f.hour = static_cast<u16>((s >> 16) % 25);
        f.minute = static_cast<u16>((s >> 24) % 61);
        f.second = static_cast<u16>((s >> 32) % 61);
        f.milliseconds = static_cast<u16>((s >> 40) % 1001);
        f.weekday = static_cast<u16>(s >> 52);
        if (i % 3 == 0) {  // mostly valid, so the arithmetic is reached
            f.month = static_cast<u16>(1 + f.month % 12);
            f.day = static_cast<u16>(1 + f.day % 28);
            f.hour %= 24;
            f.minute %= 60;
            f.second %= 60;
            f.milliseconds %= 1000;
        }
        u64 ours_t = 0x1111111111111111ull, ref_t = 0x1111111111111111ull;
        const bool ours = fields_to_time(f, &ours_t);
        const bool ref = reference_to_time(f, &ref_t);
        const bool equal = ours == ref && ours_t == ref_t;
        if (!ours || !ref || reference_in_range_to_time(f)) {
            ++compared;
            if (!equal && shown++ < 5)
                std::printf("  to time %u-%u-%u %u:%u:%u.%u: ours %d %016llX, reference %d %016llX\n", f.year,
                            f.month, f.day, f.hour, f.minute, f.second, f.milliseconds, ours,
                            static_cast<unsigned long long>(ours_t), ref, static_cast<unsigned long long>(ref_t));
            check(equal, "RtlTimeFieldsToTime equal to the reference");
        } else {
            ++outside;
            outside_differ += !equal;
        }
    }
    std::printf("fields to time: %ld compared with the reference", compared);
    if (outside)
        std::printf("; %ld outside the library's range, %ld of them differ", outside, outside_differ);
    std::printf("\n");
}

// A guest memory of 64 KB at guest address 0 for the entry tests.
struct Guest {
    std::vector<u8> bytes = std::vector<u8>(0x10000, 0xCD);
    GuestMemory mem() { return GuestMemory{bytes.data()}; }
};

class FakeClock final : public Clock {
public:
    u64 frequency = 50000000;
    u64 system_time = 0x01DC5A1234567890ull;
    u32 uptime = 12345;
    u64 guest_tick_frequency() override { return frequency; }
    u64 guest_system_time() override { return system_time; }
    u32 guest_uptime_millis() override { return uptime; }
};

void test_entries()
{
    Guest g;
    FakeClock clock;
    const GuestMemory mem = g.mem();

    check(ke_query_performance_frequency(clock) == 50000000, "KeQueryPerformanceFrequency 50 MHz");
    clock.frequency = 0x100000005ull;
    check(ke_query_performance_frequency(clock) == 5, "KeQueryPerformanceFrequency cut to 32 bits");

    ke_query_system_time(mem, clock, 0x100);
    const u8 expect[8] = {0x01, 0xDC, 0x5A, 0x12, 0x34, 0x56, 0x78, 0x90};
    check(std::memcmp(&g.bytes[0x100], expect, 8) == 0, "KeQuerySystemTime stores big endian");
    std::vector<u8> before = g.bytes;
    ke_query_system_time(mem, clock, 0);
    check(g.bytes == before, "KeQuerySystemTime with a null pointer writes nothing");

    // RtlTimeToTimeFields: the 16 bytes, big endian.
    mem.store64(0x200, file_time_of(2026, 11, 21, 15, 30, 45, 123));
    rtl_time_to_time_fields(mem, 0x200, 0x300);
    const u8 fields[16] = {0x07, 0xEA, 0, 11, 0, 21, 0, 15, 0, 30, 0, 45, 0, 123, 0, 6};
    check(std::memcmp(&g.bytes[0x300], fields, 16) == 0, "RtlTimeToTimeFields layout (Saturday 6)");
    check(g.bytes[0x310] == 0xCD && g.bytes[0x2FF] == 0xCD, "RtlTimeToTimeFields writes 16 bytes only");

    // RtlTimeFieldsToTime: 1 and the time, or 0 and nothing written.
    check(rtl_time_fields_to_time(mem, 0x300, 0x400) == 1, "RtlTimeFieldsToTime returns 1");
    check(mem.load64(0x400) == file_time_of(2026, 11, 21, 15, 30, 45, 123), "RtlTimeFieldsToTime round trip");
    mem.store16(0x302, 13);  // month 13
    before = g.bytes;
    check(rtl_time_fields_to_time(mem, 0x300, 0x500) == 0, "RtlTimeFieldsToTime refuses month 13");
    check(g.bytes == before, "a refused RtlTimeFieldsToTime writes nothing");
    // The time may overlap the fields: all fields are read before the store.
    store_time_fields(mem, 0x600, TimeFields{2024, 2, 29, 1, 2, 3, 4, 0});
    check(rtl_time_fields_to_time(mem, 0x600, 0x604) == 1 &&
              mem.load64(0x604) == file_time_of(2024, 2, 29, 1, 2, 3, 4),
          "RtlTimeFieldsToTime reads every field before it stores");

    // KeTimeStampBundle.
    clock.uptime = 0x01020304;
    time_stamp_bundle_init(mem, 0x800, clock);
    const u8 bundle[24] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 0, 0, 0, 0};
    check(std::memcmp(&g.bytes[0x800], bundle, 24) == 0, "KeTimeStampBundle as ReXGlue makes it");
    clock.uptime = 0xA0B0C0D0;
    time_stamp_bundle_update(mem, 0x800, clock);
    check(mem.load32(0x810) == 0xA0B0C0D0 && mem.load64(0x800) == 0 && mem.load32(0x814) == 0,
          "the update writes the tick count only");
}

void test_native_clock()
{
    // scale_ticks against the plain product where the product fits in 64 bits (delta under 2^54, num under 1000).
    std::mt19937_64 rng(7);
    for (int i = 0; i < 100000; ++i) {
        const u64 delta = (rng() >> 10) >> (rng() % 40);
        const u64 num = 1 + rng() % 999, den = 1 + rng() % 100000;
        check(NativeClock::scale_ticks(delta, num, den) == delta * num / den, "scale_ticks exact");
    }
    // And beyond: a day of 10 MHz host ticks times 50 M over 10 M is five times the delta.
    check(NativeClock::scale_ticks(0xFFFFFFFFFFFFFFF0ull, 1, 5) == 0xFFFFFFFFFFFFFFF0ull / 5, "scale_ticks large");
    check(NativeClock::scale_ticks(864000000000ull * 365, 5, 1) == 864000000000ull * 365 * 5, "scale_ticks a year");
    check(NativeClock::uptime_millis(50000000) == 1000, "50 M ticks are 1000 ms");
    check(NativeClock::uptime_millis(0xFFFFFFFFull * 50000) == 0xFFFFFFFFu, "the last count before it goes round");
    check(NativeClock::uptime_millis(0x100000000ull * 50000) == 0, "after 49.7 days it goes round to 0");
    check(NativeClock::uptime_millis(0x100000007ull * 50000) - NativeClock::uptime_millis(0xFFFFFFF9ull * 50000) == 14,
          "the time between two counts is right over the turn");
    check(NativeClock::system_time_offset(50000000) == 10000000, "one second of ticks is 10 M of 100 ns");

    NativeClock clock;
    check(clock.guest_tick_frequency() == 50000000, "native clock at 50 MHz");
    const u64 host_now = static_cast<u64>(
        std::chrono::duration_cast<hundred_ns>(std::chrono::system_clock::now().time_since_epoch()).count()) +
        116444736000000000ull;
    const u64 t0 = clock.guest_system_time();
    check(t0 + 10000000 > host_now && t0 < host_now + 10000000, "native system time within a second of the host");
    const u32 u0 = clock.guest_uptime_millis();
    const u64 k0 = clock.guest_tick_count();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    const u32 u1 = clock.guest_uptime_millis();
    const u64 k1 = clock.guest_tick_count();
    check(u1 - u0 >= 50 && u1 - u0 < 2000, "native uptime follows the host clock");
    check(k1 - k0 >= 50 * 50000ull && k1 - k0 < 2000 * 50000ull, "native ticks at 50 MHz");
    check(clock.guest_system_time() >= t0, "native system time does not go back");

    // A clock that is 50 days ahead: longer than this PC runs, so that its beginning lies before the host clock's.
    constexpr u64 kFiftyDays = 50ull * 24 * 3600 * 1000;
    NativeClock old(kFiftyDays);
    const u64 k2 = old.guest_tick_count(), first = kFiftyDays * 50000;
    check(k2 >= first && k2 < first + 1000 * 50000ull, "a clock 50 days ahead");
    check(old.guest_uptime_millis() - static_cast<u32>(kFiftyDays) < 2000, "its count has gone round");
    const u64 t2 = old.guest_system_time(), t3 = clock.guest_system_time();
    check(t3 + 10000000 > t2 && t2 + 10000000 > t3, "its date is today's");

    // The ticker keeps a bundle's tick count updated.
    Guest g;
    const GuestMemory mem = g.mem();
    time_stamp_bundle_init(mem, 0x100, clock);
    TimeStampTicker ticker;
    ticker.start(mem, 0x100, clock);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const u32 seen = mem.load32(0x110);
    const u32 now = clock.guest_uptime_millis();
    ticker.stop();
    // Without a 1 ms system timer (Reborn sets one at start) Windows sleeps about 15.6 ms a step.
    check(ticker.updates() >= 3, "the ticker ran");
    check(now - seen < 50, "the bundle follows the clock while the ticker runs");
}

}  // namespace

int main()
{
    std::printf("system_clock counts in %s\n", kSystemClockIs100ns ? "100 ns" : "another unit (nanoseconds)");
    test_known_dates();
    test_calendar_against_reference();
    test_entries();
    test_native_clock();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
