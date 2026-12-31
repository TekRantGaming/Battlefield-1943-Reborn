// The parts of our runtime that need no game and no SDK: the table, the fallback of a call through a
// pointer, the calls from the host, the device bus, the time base, the log and the weak alias hooks.

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../include/bf/runtime/clock.h"
#include "../include/bf/runtime/devices.h"
#include "../include/bf/runtime/dispatch.h"
#include "../include/bf/runtime/hook.h"
#include "runtime_test.h"

namespace
{

using namespace bf::runtime;

int g_failed = 0;
int g_checked = 0;

void check(bool ok, const char *what)
{
    ++g_checked;
    if (!ok)
    {
        ++g_failed;
        std::printf("FAILED: %s\n", what);
    }
}

constexpr CodeLayout kSmall{0x20000, 0x4000, 0x10000, 0x30000};

PPCContext g_seen;
GuestThread g_seen_thread;

void probe(PPCContext &ctx, u8 *)
{
    g_seen = ctx;
    g_seen_thread = current_thread();
    ctx.r3.u64 = 0x1234567890ull;
    ctx.r20.u64 = 99;
}

std::string g_logged;

void keep_log(LogLevel, const char *text, std::uint64_t length)
{
    g_logged.assign(text, length);
}

u32 stored_word(const std::vector<u8> &memory, u32 at)
{
    u32 value;
    std::memcpy(&value, memory.data() + at, 4);
    return __builtin_bswap32(value);
}

void test_table(std::vector<u8> &memory, FunctionTable &table)
{
    check(kSmall.table_address() == 0x40000, "the table follows the image");
    check(kSmall.table_size() == (0x4000 + 0x10000) * 2, "8 bytes for 4 of code and the thunks");
    check(table.SetFunction(0x20010, probe), "a function in the code");
    PPCFunc *slot;
    std::memcpy(&slot, memory.data() + 0x40000 + 0x20, sizeof(slot));
    check(slot == &probe, "its slot");
    check(table.get(0x20010) == &probe, "the lookup");
    check(table.get(0x20014) == nullptr, "an empty address");
    check(!table.SetFunction(0x1FFFC, probe), "below the code");
    check(!table.SetFunction(0x34000, probe), "past the thunks");
    check(table.SetFunction(0x33FFC, probe), "the last thunk address");
    check(table.allocate_thunk(probe) == 0x24000, "the first thunk");
    check(table.allocate_thunk(probe) == 0x24004, "the next thunk");
    check(ResolveIndirectFunction(0x20010) == &probe, "the resolver finds it");

    u32 given = 0;
    while (table.allocate_thunk(probe) != 0)
        ++given;
    check(given == 0x4000 - 2, "64 KiB of thunks");
}

void test_invalid_call()
{
    PPCFunc *missing = ResolveIndirectFunction(0x20020);
    check(missing != nullptr, "a miss gives the trap");
    set_invalid_call_skip(true);
    PPCContext ctx{};
    ctx.r3.u64 = 7;
    ctx.lr = 0x82160008;
    ctx.last_indirect_target = 0xABC;
    missing(ctx, nullptr);
    check(ctx.r3.u64 == 0, "a skipped call returns zero");
    check(g_logged.find("0x00000ABC") != std::string::npos, "and names its target");
    check(g_logged.find("0x82160008") != std::string::npos, "and its caller");
    set_invalid_call_skip(false);

    set_indirect_resolver([](u32) -> GuestFunction * { return &probe; });
    check(ResolveIndirectFunction(0x20020) == &probe, "a resolver of the host goes first");
    set_indirect_resolver(nullptr);
    check(ResolveIndirectFunction(0x20020) == missing, "and can be taken away");
}

void test_execute(std::vector<u8> &memory, FunctionTable &table)
{
    const u64 args[10] = {1, 2, 3, 4, 5, 6, 7, 8, 0x1122334455667788ull, 10};
    PPCContext ctx{};
    ctx.r1.u64 = 0x8000;
    ctx.lr = 42;
    ctx.fpscr.InitHost();
    check(table.execute(ctx, 0x20010, args, 10) == 0x1234567890ull, "execute gives r3");
    check(g_seen.r1.u32 == 0x8000 - 176, "176 bytes above the frame");
    check(g_seen.lr == 0xBCBCBCBC, "the return address of a host call");
    check(g_seen.r3.u64 == 1 && g_seen.r10.u64 == 8, "eight registers");
    check(stored_word(memory, 0x8000 - 176 + 0x54) == 0x55667788, "the ninth, low word");
    check(stored_word(memory, 0x8000 - 176 + 0x5C) == 10, "the tenth");
    check(ctx.r1.u64 == 0x8000 && ctx.lr == 42, "r1 and lr come back");
    check(g_seen_thread.ctx == &ctx && g_seen_thread.base == memory.data(), "the thread is bound in the call");
    check(current_thread().ctx == nullptr, "and not after it");
    check(table.execute(ctx, 0x20020, args, 1) == kNoFunctionResult, "no function");

    PPCContext trap{};
    trap.r1.u64 = 0x8000;
    trap.r20.u64 = 5;
    trap.fpscr.InitHost();
    check(table.execute_trap(trap, 0x20010, args, 2) == 0x1234567890ull, "a trap call gives its result");
    check(trap.r20.u64 == 5 && trap.r3.u64 == 0, "and puts every register back");

    PPCContext interrupt{};
    interrupt.r1.u64 = 0x8000;
    interrupt.r13.u64 = 0x100;
    const u32 tls = 0x44332211;
    std::memcpy(memory.data() + 0x100, &tls, 4);
    table.execute_interrupt(interrupt, 0x20010, args, 10);
    check(g_seen.r7.u64 == 5 && g_seen.r8.u64 == 0, "an interrupt takes five");
    check(std::memcmp(memory.data() + 0x100, &tls, 4) == 0, "TLS is put back");
    check(table.execute_interrupt(interrupt, 0x20020, args, 0) == kNoFunctionResult, "an interrupt to nothing");
    check(stored_word(memory, 0x100) == 0, "the oddity: TLS stays cleared then");
}

void test_devices()
{
    DeviceBus &bus = *DeviceBus::global_handler();
    u32 value = 7;
    check(!bus.CheckLoad(0x7F000010, &value) && value == 0, "no device: false and zero");
    check(!bus.CheckStore(0x7F000010, 1), "nor does anybody take a store");
    static u32 stored = 0;
    set_device_fallback([](u32 address, u32 *out) { *out = address + 1; return true; },
                        [](u32, u32 v) { stored = v; return true; });
    check(bus.CheckLoad(0x7FC80044, &value) && value == 0x7FC80045, "a test answers a load");
    check(bus.CheckStore(0x7FC80044, 77) && stored == 77, "and takes a store");
    set_device_fallback(nullptr, nullptr);
    check(!bus.CheckLoad(0x7FC80044, &value) && value == 0, "no longer");
}

void test_time()
{
    check(scale_ticks(10'000'000, kGuestTickFrequency, 10'000'000) == kGuestTickFrequency, "a second");
    check(scale_ticks(7, 50, 3) == 116, "rounded down");
    // Ten years at 10 MHz do not overflow.
    check(scale_ticks(3'153'600'000'000'000ull, kGuestTickFrequency, 10'000'000) == 15'768'000'000'000'000ull,
          "ten years");
    const u64 first = TimeBase::QueryGuestTickCount();
    u64 last = first;
    for (int i = 0; i < 1000000; ++i)
    {
        const u64 now = TimeBase::QueryGuestTickCount();
        if (now < last)
        {
            check(false, "time went back");
            break;
        }
        last = now;
    }
    check(last > first, "time moves");
    set_time_base_source([]() -> std::uint64_t { return 1943; });
    check(TimeBase::QueryGuestTickCount() == 1943, "a source of the host");
    set_time_base_source(nullptr);
}

void test_log()
{
    write_log(LogLevel::warn, "{:08X} {:#x} {} {} {}", 0x2Au, 255u, -5, "text", static_cast<u16>(22));
    check(g_logged == "0000002A 0xff -5 text 22", "the format");
    g_logged.clear();
    write_log(LogLevel::debug, "hidden {}", 1);
    check(g_logged.empty(), "debug is off");
}

void test_hooks()
{
    PPCContext ctx{};
    bf_test_hooked(ctx, nullptr);
    check(ctx.r3.u64 == 2, "the strong hook replaces the weak alias");
    __imp__bf_test_hooked(ctx, nullptr);
    check(ctx.r3.u64 == 1, "the original stays reachable");
    PPCFunc *pointer = bf_test_hooked_address();
    pointer(ctx, nullptr);
    check(ctx.r3.u64 == 2, "also through its address in another file");
}

} // namespace

REX_HOOK_RAW(bf_test_hooked)
{
    (void)base;
    ctx.r3.u64 = 2;
}

int main()
{
    set_log_sink(keep_log);
    std::vector<u8> memory(0x40000 + kSmall.table_size() + 16, 0xCC);
    {
        FunctionTable table(memory.data(), kSmall);
        check(memory[0x40000] == 0, "the table starts clear");
        test_table(memory, table);
        test_invalid_call();
        test_execute(memory, table);
    }
    check(FunctionTable::current() == nullptr, "no table after the last");
    test_devices();
    test_time();
    test_log();
    test_hooks();
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "PASS", g_checked, g_failed);
    return g_failed ? 1 : 0;
}
