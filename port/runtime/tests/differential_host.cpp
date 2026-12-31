// Runs every recompiled function on both runtimes with the same random inputs and compares what is left:
// every register, every byte of guest memory, MXCSR, and what was asked of the host.
//
// With BF_TEST_FORMS=1 the two sides are the two forms of the game's code. The newer form leaves the registers that a
// function only works with out of the context, and may skip a store to its own stack. So then what counts is what the
// calling convention lets a caller see: the arguments' registers, the ones a function must give back, and all memory
// but the stack below the caller.
//
// Two NaNs in the same place count apart. An instruction of the PC with two NaN operands gives back one of them, and
// which one follows from the order that the compiler chose.
//
// With BF_TEST_ORDERS=1 as well the two sides are the same form, compiled in another order. Vector loads and stores are plain
// ones, so where a function has two bad addresses the compiler chose which one it goes to first: kPlace, nothing else.
//
// With BF_TEST_DETAIL=1 it writes to stderr what differs: the fault, the registers and the words of memory, the first eight
// of each. With BF_TEST_DETAIL=2 all of them.
//
// Windows only (write watched guest memory and structured exceptions). differential_run.py builds and starts
// it. Nothing of the game runs as a game here: no window, no thread of the game, no socket.

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <immintrin.h>

#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <vector>

#include "../include/bf/runtime/context.h"
#include "side_host.h"

// Both sides get the same table of thunks, so no guest load of a table slot can see which side runs. A thunk
// goes on through the list of the side that runs: 16 bytes each, rax is free at a call.
extern "C" const u64 *bf_test_targets;
extern "C" const u64 *bf_test_targets = nullptr;
extern "C" const u8 bf_test_thunks[];

__asm__(".text\n"
        ".globl bf_test_thunks\n"
        ".balign 16\n"
        "bf_test_thunks:\n"
        ".set bf_test_slot, 0\n"
        ".rept 50000\n"
        "movq bf_test_targets(%rip), %rax\n"
        "jmpq *bf_test_slot(%rax)\n"
        ".set bf_test_slot, bf_test_slot + 8\n"
        ".balign 16\n"
        ".endr\n");

namespace
{

constexpr u32 kThunks = 50000;
constexpr u32 kThunkBytes = 16;
constexpr u64 kReserved = 0x100000000ull + 0x20000;
constexpr u32 kPage = 0x1000;
constexpr u32 kArena = 0x40000000;
constexpr u32 kArenaSize = 0x100000;
constexpr u32 kStack = 0x70000000;
constexpr u32 kStackSize = 0x80000;
constexpr u32 kStackAbove = 0x2000; // of it, above the stack pointer that a function starts with
constexpr u32 kPhysical = 0xE0000000;
constexpr u32 kPhysicalSize = 0x10000;
constexpr u32 kTicksAtStart = 12345;
// A random input often gives a loop no end. The reference gets a short time. Ours gets ten times as long, so
// that a run of ours that is stopped is a real difference.
constexpr DWORD kReferenceMilliseconds = 120;
constexpr DWORD kOursMilliseconds = 1500;
constexpr DWORD kGiveUpMilliseconds = 10000;
constexpr DWORD kHungException = 0xE0001944;
// After this many loops without an end a function's other runs are left out.
constexpr u32 kHangsForOneFunction = 2;
constexpr DWORD kAbortException = 0xE0001943;
constexpr u32 kMxcsrStatus = 0x3F;
// Exit codes: the first side hung, the second side hung.
constexpr UINT kExitFirstHung = 3;
constexpr UINT kExitSecondHung = 4;

struct Range
{
    u32 address;
    u32 size;
    bool compared;
};

constexpr Range kRanges[] = {
    {bf_test::kImageBase, bf_test::kImageSize, true},
    {bf_test::kTableBase, (bf_test::kTableSize + 0xFFFF) & ~0xFFFFu, true},
    {kArena, kArenaSize, true},
    {kStack, kStackSize, true},
    {kPhysical, kPhysicalSize, true},
};
constexpr int kRangeCount = sizeof(kRanges) / sizeof(kRanges[0]);

u8 *host_address(u8 *base, u32 guest)
{
    return bf::runtime::guest_pointer(base, guest);
}

struct Random
{
    u64 state;

    u64 next()
    {
        state += 0x9E3779B97F4A7C15ull;
        u64 z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
};

std::vector<u32> g_functions;

u32 random_float_bits(Random &random)
{
    static const u32 edges[] = {0x00000000, 0x80000000, 0x3F800000, 0xBF800000, 0x3F000000, 0x7F800000,
                                0xFF800000, 0x7FC00000, 0xFFC00001, 0x7FA00000, 0x00000001, 0x807FFFFF,
                                0x4F000000, 0xCF000000, 0x4F7FFFFF, 0x4F800000, 0x7F7FFFFF, 0x00800000};
    const u64 r = random.next();
    if ((r & 3) == 0)
        return edges[(r >> 8) % (sizeof(edges) / sizeof(edges[0]))];
    if ((r & 3) == 1)
        return static_cast<u32>(r >> 32);
    const float f = static_cast<float>(static_cast<i32>(r >> 32) % 20000) / 16.0f;
    u32 bits;
    std::memcpy(&bits, &f, sizeof(bits));
    return bits;
}

u32 random_pointer(Random &random)
{
    const u64 r = random.next();
    const u32 middle = kArena + kArenaSize / 4 + (static_cast<u32>(r >> 32) % (kArenaSize / 2));
    if ((r & 31) == 0)
        return kPhysical + (static_cast<u32>(r >> 40) % (kPhysicalSize / 2) & ~15u);
    return middle & ~((r & 64) ? 3u : 15u);
}

u32 random_word(Random &random)
{
    const u64 r = random.next();
    switch (r & 15)
    {
    case 0:
    case 1:
    case 2:
    case 3:
    case 4:
        return random_pointer(random);
    case 5:
    case 6:
        return 0;
    case 7:
    case 8:
        return static_cast<u32>(r >> 32) % 16;
    case 9:
        return static_cast<u32>(r >> 32) % 256;
    case 10:
        return static_cast<u32>(r >> 32);
    case 11:
        return g_functions.empty() ? 1 : g_functions[(r >> 16) % g_functions.size()];
    case 12:
        return static_cast<u32>(-static_cast<i32>((r >> 32) % 16));
    default:
        return random_float_bits(random);
    }
}

u64 g_trace;
u64 g_ticks;

void trace(u64 a, u64 b = 0, u64 c = 0)
{
    for (const u64 value : {a, b, c})
        g_trace = (g_trace ^ value) * 0x100000001B3ull + 0x9E3779B9;
}

void missed_call(PPCContext &ctx, u8 *)
{
    trace(2, ctx.last_indirect_target, ctx.r3.u64);
    ctx.r3.u64 = static_cast<u32>(g_trace) & 1;
}

bf_test::Function *resolve(u32 target)
{
    trace(1, target);
    return &missed_call;
}

u64 time_base()
{
    trace(3, g_ticks);
    g_ticks += 997;
    return g_ticks;
}

bool device_load(u32 address, u32 *value)
{
    trace(4, address);
    *value = address * 31 + 7;
    return true;
}

bool device_store(u32 address, u32 value)
{
    trace(5, address, value);
    return true;
}

void called_import(u32 index, PPCContext &ctx, u8 *)
{
    trace(6, index, ctx.r3.u64);
    trace(ctx.r4.u64, ctx.r5.u64, ctx.lr);
    ctx.r3.u64 = static_cast<u32>(g_trace >> 7) & 1;
}

void on_abort(int)
{
    std::signal(SIGABRT, on_abort);
    RaiseException(kAbortException, 0, 0, nullptr);
}

struct Side
{
    u8 *base = nullptr;
    std::vector<u64> targets; // the side's functions, in the order of g_functions
    std::vector<u8> pristine[kRangeCount];
    std::vector<u32> dirty[kRangeCount];

    bool create()
    {
        base = static_cast<u8 *>(
            VirtualAlloc(nullptr, kReserved, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE));
        if (!base)
            return false;
        for (const Range &range : kRanges)
            if (!VirtualAlloc(host_address(base, range.address), range.size, MEM_COMMIT, PAGE_READWRITE))
                return false;
        return true;
    }

    void keep_as_pristine()
    {
        for (int i = 0; i < kRangeCount; ++i)
        {
            u8 *at = host_address(base, kRanges[i].address);
            pristine[i].assign(at, at + kRanges[i].size);
            ResetWriteWatch(at, kRanges[i].size);
        }
    }

    void find_dirty()
    {
        static std::vector<void *> pages(0x10000);
        for (int i = 0; i < kRangeCount; ++i)
        {
            u8 *at = host_address(base, kRanges[i].address);
            ULONG_PTR count = pages.size();
            DWORD granularity = 0;
            GetWriteWatch(0, at, kRanges[i].size, pages.data(), &count, &granularity);
            dirty[i].clear();
            for (ULONG_PTR n = 0; n < count; ++n)
                dirty[i].push_back(static_cast<u32>(static_cast<u8 *>(pages[n]) - at));
        }
    }

    void restore()
    {
        for (int i = 0; i < kRangeCount; ++i)
        {
            if (dirty[i].empty())
                continue;
            u8 *at = host_address(base, kRanges[i].address);
            for (const u32 offset : dirty[i])
                std::memcpy(at + offset, pristine[i].data() + offset, kPage);
            ResetWriteWatch(at, kRanges[i].size);
        }
    }
};

struct Outcome
{
    PPCContext ctx;
    DWORD exception;
    u64 fault; // from base, or all ones when it is not guest memory
    u32 mxcsr;
    u64 trace;
};

std::atomic<u64> g_started{0}; // GetTickCount64 of the side running, or 0
std::atomic<UINT> g_hung_exit{kExitFirstHung};
std::atomic<DWORD> g_limit{kReferenceMilliseconds};
HANDLE g_test_thread;
HMODULE g_modules[2];

__attribute__((noinline, force_align_arg_pointer)) void raise_hung()
{
    RaiseException(kHungException, 0, 0, nullptr);
}

// Makes the test thread look as if it had just called raise_hung, so that the normal unwind ends the run.
// False when it is outside the two libraries right now.
bool stop_run(u64 started)
{
    if (SuspendThread(g_test_thread) == static_cast<DWORD>(-1))
        return false;
    bool stopped = false;
    CONTEXT state{};
    state.ContextFlags = CONTEXT_CONTROL;
    if (GetThreadContext(g_test_thread, &state) && g_started.load() == started)
    {
        for (HMODULE module : g_modules)
        {
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(module);
            const auto *headers = reinterpret_cast<const IMAGE_NT_HEADERS *>(
                reinterpret_cast<const u8 *>(module) + dos->e_lfanew);
            const u64 start = reinterpret_cast<u64>(module);
            if (state.Rip - start >= headers->OptionalHeader.SizeOfImage)
                continue;
            state.Rsp -= 8;
            *reinterpret_cast<u64 *>(state.Rsp) = state.Rip;
            state.Rip = reinterpret_cast<u64>(&raise_hung);
            stopped = SetThreadContext(g_test_thread, &state) != 0;
            if (stopped)
                g_started.store(0);
            break;
        }
    }
    ResumeThread(g_test_thread);
    return stopped;
}

DWORD WINAPI watchdog(void *)
{
    for (;;)
    {
        Sleep(20);
        const u64 started = g_started.load();
        if (!started)
            continue;
        const u64 passed = GetTickCount64() - started;
        if (passed > kGiveUpMilliseconds)
            TerminateProcess(GetCurrentProcess(), g_hung_exit.load());
        else if (passed > g_limit.load())
            stop_run(started);
    }
}

int note_fault(EXCEPTION_POINTERS *info, u8 *base, Outcome &out)
{
    const EXCEPTION_RECORD &record = *info->ExceptionRecord;
    out.exception = record.ExceptionCode;
    if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2)
    {
        const u64 from_base = record.ExceptionInformation[1] - reinterpret_cast<u64>(base);
        out.fault = from_base < kReserved ? from_base : ~0ull;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

__attribute__((noinline)) void guarded_call(bf_test::Function *function, u8 *base, Outcome &out)
{
#if defined(_MSC_VER)
    __try
    {
        function(out.ctx, base);
    }
    __except (note_fault(GetExceptionInformation(), base, out))
    {
    }
#else
    // The compile check's clang has no __try. differential_run.py builds with Visual Studio's clang only.
    static_cast<void>(&note_fault);
    function(out.ctx, base);
#endif
}

void run_side(Side &side, u32 address, const PPCContext &input, u32 mxcsr, Outcome &out)
{
    bf_test::Function *function;
    std::memcpy(&function, side.base + bf_test::kTableBase + (address - bf_test::kCodeBase) * 2,
                sizeof(function));
    bf_test_targets = side.targets.data();
    std::memcpy(static_cast<void *>(&out.ctx), &input, sizeof(input));
    out.exception = 0;
    out.fault = 0;
    g_trace = 0;
    g_ticks = kTicksAtStart;

    const u32 host_mxcsr = _mm_getcsr();
    _mm_setcsr(mxcsr);
    g_started.store(GetTickCount64());
    guarded_call(function, side.base, out);
    out.mxcsr = _mm_getcsr() & ~kMxcsrStatus;
    g_started.store(0);
    _mm_setcsr(host_mxcsr);
    if (out.exception == EXCEPTION_STACK_OVERFLOW)
        _resetstkoflw();

    out.ctx.fpscr.csr &= ~kMxcsrStatus;
    out.trace = g_trace;
    side.find_dirty();
}

void make_input(Random &random, u32 address, u32 run, PPCContext &ctx, u32 &mxcsr)
{
    // The whole struct, padding too, so that a byte compare means something.
    std::memset(static_cast<void *>(&ctx), 0, sizeof(ctx));
    PPCRegister *const integers = &ctx.r3;
    for (int i = 0; i < 32; ++i)
        integers[i].u64 = random_word(random);
    if (run % 3 == 0)
    {
        // Plain pointer arguments: most functions return from this one.
        ctx.r3.u64 = random_pointer(random);
        ctx.r4.u64 = random_pointer(random);
        ctx.r5.u64 = random.next() % 8;
    }
    ctx.r1.u64 = kStack + kStackSize - kStackAbove;
    ctx.r13.u64 = kArena + 0x1000;
    ctx.lr = 0x82160000u + (address & 0xFFFC);
    ctx.ctr.u64 = random.next() % 16;
    const u64 flags = random.next();
    ctx.xer.so = flags & 1;
    ctx.xer.ca = (flags >> 1) & 1;
    ctx.msr = 0x200A000;
    PPCCRRegister *const conditions = &ctx.cr0;
    for (int i = 0; i < 8; ++i)
        conditions[i].set_raw(1u << ((flags >> (4 + i * 2)) & 3));

    PPCRegister *const floats = &ctx.f0;
    for (int i = 0; i < 32; ++i)
    {
        const u32 bits = random_float_bits(random);
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        floats[i].f64 = value;
    }
    PPCVRegister *const vectors = &ctx.v0;
    for (int i = 0; i < 128; ++i)
    {
        const bool raw = (random.next() & 3) == 0;
        for (u32 &lane : vectors[i].u32)
            lane = raw ? static_cast<u32>(random.next()) : random_float_bits(random);
    }

    // VSCR[NJ] is set, as in every thread of the game. SDK 0.12 keeps it in the byte after VSCR[SAT], and there it is a
    // constant in ours.
    reinterpret_cast<u8 *>(&ctx)[offsetof(PPCContext, vscr) + 1] = 1;

    mxcsr = bf::runtime::kHostExceptionMasks;
    if (run % 5 == 1)
        mxcsr |= bf::runtime::kHostFlushMask;
    if (run % 7 == 2)
        mxcsr |= static_cast<u32>(random.next() % 4) << bf::runtime::kHostRoundShift;
    ctx.fpscr.csr = mxcsr;
}

enum Difference : u32
{
    kSame = 0,
    kContext = 1,
    kMemory = 2,
    kTrace = 4,
    kException = 8,
    kMxcsr = 16,
    kNan = 32, // nothing else but another NaN
    kPlace = 64, // both stopped at a bad address, each at another one
};

bool g_forms = false;
bool g_orders = false;

constexpr bool is_nan(u32 bits)
{
    return (bits & 0x7FFFFFFF) > 0x7F800000;
}

constexpr bool is_nan(u64 bits)
{
    return (bits & 0x7FFFFFFFFFFFFFFF) > 0x7FF0000000000000;
}

// kSame, kNan, or what for a real difference. Guest memory is in the Xbox byte order, the context in the PC's. size is a
// multiple of eight.
u32 judge(const void *left, const void *right, u32 size, bool swapped, Difference what)
{
    if (std::memcmp(left, right, size) == 0)
        return kSame;
    for (u32 at = 0; at < size; at += 8)
    {
        u64 a, b;
        std::memcpy(&a, static_cast<const u8 *>(left) + at, 8);
        std::memcpy(&b, static_cast<const u8 *>(right) + at, 8);
        if (a == b)
            continue;
        if (swapped)
        {
            a = __builtin_bswap64(a);
            b = __builtin_bswap64(b);
        }
        if (is_nan(a) && is_nan(b))
            continue;
        for (const int shift : {0, 32})
        {
            const u32 one = static_cast<u32>(a >> shift), two = static_cast<u32>(b >> shift);
            if (one != two && !(is_nan(one) && is_nan(two)))
                return what;
        }
    }
    return kNan;
}

// The registers of the calling convention: r1 to r10 and r13 to r31, f1 to f31, v1 to v31 and v64 to v127.
u32 judge_for_a_caller(const PPCContext &x, const PPCContext &y)
{
    u32 result = kSame;
    for (int i = 1; i < 32; ++i)
    {
        // r3 is first in the context, then r0, r1, r2, r4 and on.
        const int at = i == 3 ? 0 : i < 3 ? i + 1 : i;
        if (i != 11 && i != 12)
            result |= judge(&(&x.r3)[at], &(&y.r3)[at], sizeof(x.r3), false, kContext);
        result |= judge(&(&x.f0)[i], &(&y.f0)[i], sizeof(x.f0), false, kContext);
    }
    for (int i = 1; i < 128; ++i)
        if (i < 32 || i >= 64)
            result |= judge(&(&x.v0)[i], &(&y.v0)[i], sizeof(x.v0), false, kContext);
    return result;
}

u32 compare(Side &a, const Outcome &x, Side &b, const Outcome &y)
{
    u32 difference = kSame;
    if (x.exception != y.exception)
        difference |= kException;
    else if (x.fault != y.fault)
        difference |= g_orders ? kPlace : kException;
    if (x.trace != y.trace)
        difference |= kTrace;
    // At a fault the registers are whatever the compiler had written back.
    if (!x.exception && !y.exception)
    {
        difference |= g_forms ? judge_for_a_caller(x.ctx, y.ctx) : judge(&x.ctx, &y.ctx, sizeof(x.ctx), false, kContext);
        if (x.mxcsr != y.mxcsr)
            difference |= kMxcsr;
    }
    for (int i = 0; i < kRangeCount; ++i)
    {
        if (!kRanges[i].compared)
            continue;
        const u8 *const pa = host_address(a.base, kRanges[i].address);
        const u8 *const pb = host_address(b.base, kRanges[i].address);
        const u32 from = g_forms && kRanges[i].address == kStack ? kStackSize - kStackAbove : 0;
        for (const std::vector<u32> *pages : {&a.dirty[i], &b.dirty[i]})
            for (const u32 offset : *pages)
                if (offset >= from)
                    difference |= judge(pa + offset, pb + offset, kPage, true, kMemory);
    }
    return difference & ~kNan ? difference & ~kNan : difference;
}

void write_detail(u32 address, u32 run, u32 mxcsr, const Side &a, const Outcome &x, const Side &b, const Outcome &y,
                  u32 most)
{
    std::fprintf(stderr, "%08X run %u mxcsr %04X: exception %08lX at %llX, reference %08lX at %llX\n", address, run, mxcsr,
                 x.exception, static_cast<unsigned long long>(x.fault), y.exception,
                 static_cast<unsigned long long>(y.fault));
    if (!x.exception && !y.exception)
    {
        const auto *const p = reinterpret_cast<const u8 *>(&x.ctx);
        const auto *const q = reinterpret_cast<const u8 *>(&y.ctx);
        u32 left = most;
        for (u32 at = 0; at + 4 <= sizeof(x.ctx) && left; at += 4)
        {
            u32 one, two;
            std::memcpy(&one, p + at, 4);
            std::memcpy(&two, q + at, 4);
            if (one != two)
            {
                std::fprintf(stderr, "  context +%03X: %08X, reference %08X\n", at, one, two);
                --left;
            }
        }
    }
    for (int i = 0; i < kRangeCount; ++i)
    {
        std::vector<u32> pages = a.dirty[i];
        pages.insert(pages.end(), b.dirty[i].begin(), b.dirty[i].end());
        u32 left = most;
        for (const u32 page : pages)
            for (u32 offset = page; offset < page + kPage && left; offset += 4)
            {
                u32 one, two;
                std::memcpy(&one, host_address(a.base, kRanges[i].address) + offset, 4);
                std::memcpy(&two, host_address(b.base, kRanges[i].address) + offset, 4);
                if (one != two)
                {
                    std::fprintf(stderr, "  memory %08X: %08X, reference %08X\n", kRanges[i].address + offset,
                                 __builtin_bswap32(one), __builtin_bswap32(two));
                    --left;
                }
            }
    }
}

bool read_file(const char *path, std::vector<u8> &out)
{
    std::FILE *file = std::fopen(path, "rb");
    if (!file)
        return false;
    u8 buffer[0x10000];
    for (std::size_t n; (n = std::fread(buffer, 1, sizeof(buffer), file)) > 0;)
        out.insert(out.end(), buffer, buffer + n);
    std::fclose(file);
    return true;
}

bool load_side(const char *path, HMODULE &module, Side &side, const bf_test::Host &host, const std::vector<u8> &image)
{
    module = LoadLibraryA(path);
    if (!module || !side.create())
        return false;
    std::memcpy(side.base + bf_test::kImageBase, image.data(),
                image.size() < bf_test::kImageSize ? image.size() : bf_test::kImageSize);
    const auto setup = reinterpret_cast<bf_test::Setup>(
        reinterpret_cast<void *>(GetProcAddress(module, "bf_test_setup")));
    return setup && setup(side.base, &host) == sizeof(PPCContext);
}

void fill_memory(Side &side, u64 seed, bool planted)
{
    for (const auto &[start, size] : {std::pair<u32, u32>{kArena, kArenaSize}, {kPhysical, kPhysicalSize}})
    {
        Random random{seed ^ start};
        u8 *at = host_address(side.base, start);
        for (u32 offset = 0; offset < size; offset += 4)
        {
            u32 word = random_word(random);
            if (planted && offset % 0x40 == 0)
                word ^= 0x10;
            const u32 swapped = __builtin_bswap32(word);
            std::memcpy(at + offset, &swapped, sizeof(swapped));
        }
    }
}

} // namespace

// argv: ours reference image shard shards first runs seed planted result_file [file of addresses]
int main(int argc, char **argv)
{
    if (argc != 11 && argc != 12)
        return 2;
    const u32 shard = std::strtoul(argv[4], nullptr, 0);
    const u32 shards = std::strtoul(argv[5], nullptr, 0);
    const u32 first = std::strtoul(argv[6], nullptr, 0);
    const u32 runs = std::strtoul(argv[7], nullptr, 0);
    const u64 seed = std::strtoull(argv[8], nullptr, 0);
    const bool planted = std::atoi(argv[9]) != 0;
    const char *const forms = std::getenv("BF_TEST_FORMS");
    g_forms = forms && forms[0] == '1';
    const char *const orders = std::getenv("BF_TEST_ORDERS");
    g_orders = orders && orders[0] == '1';
    const char *const wanted = std::getenv("BF_TEST_DETAIL");
    const u32 detail = !wanted ? 0 : wanted[0] == '1' ? 8 : wanted[0] == '2' ? 1 << 20 : 0;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, on_abort);

    static const bf_test::Host host{resolve, time_base, device_load, device_store, called_import};
    std::vector<u8> image;
    static Side ours, reference;
    if (!read_file(argv[3], image) || !load_side(argv[1], g_modules[0], ours, host, image) ||
        !load_side(argv[2], g_modules[1], reference, host, image))
    {
        std::fprintf(stderr, "the test could not be set up\n");
        return 2;
    }

    for (u32 i = 0; i < (bf_test::kCodeSize + bf_test::kThunkReserve) / 4; ++i)
    {
        const u32 slot = bf_test::kTableBase + i * 8;
        u64 a, b;
        std::memcpy(&a, ours.base + slot, 8);
        std::memcpy(&b, reference.base + slot, 8);
        if ((a == 0) != (b == 0))
        {
            if (!g_forms)
            {
                std::fprintf(stderr, "the tables differ at 0x%08X\n", bf_test::kCodeBase + i * 4);
                return 2;
            }
            // The two generators cut a few functions in other places. Neither side has such a function in its table.
            const u64 none = 0;
            std::memcpy(ours.base + slot, &none, 8);
            std::memcpy(reference.base + slot, &none, 8);
            continue;
        }
        if (!a)
            continue;
        if (g_functions.size() == kThunks)
        {
            std::fprintf(stderr, "more functions than thunks\n");
            return 2;
        }
        const u64 thunk = reinterpret_cast<u64>(bf_test_thunks + g_functions.size() * kThunkBytes);
        std::memcpy(ours.base + slot, &thunk, 8);
        std::memcpy(reference.base + slot, &thunk, 8);
        ours.targets.push_back(a);
        reference.targets.push_back(b);
        g_functions.push_back(bf_test::kCodeBase + i * 4);
    }
    fill_memory(ours, seed, planted);
    fill_memory(reference, seed, false);
    ours.keep_as_pristine();
    reference.keep_as_pristine();

    std::FILE *result = std::fopen(argv[10], "a");
    if (!result)
        return 2;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_test_thread,
                         THREAD_ALL_ACCESS, FALSE, 0))
        return 2;
    CreateThread(nullptr, 0, watchdog, nullptr, 0, nullptr);

    // With a list, only its functions run. The others stay in the table and among the inputs.
    std::vector<u32> only;
    if (argc == 12)
    {
        std::FILE *list = std::fopen(argv[11], "r");
        if (!list)
            return 2;
        for (unsigned value; std::fscanf(list, "%x", &value) == 1;)
            only.push_back(value);
        std::fclose(list);
    }

    static PPCContext input;
    static Outcome x, y;
    for (u32 index = first; index < g_functions.size(); ++index)
    {
        if (index % shards != shard)
            continue;
        const u32 address = g_functions[index];
        if (!only.empty())
        {
            bool listed = false;
            for (const u32 value : only)
                listed = listed || value == address;
            if (!listed)
                continue;
        }
        // Written first: after a hang or a crash the parent starts behind it.
        std::fprintf(result, "start\t%u\t%08X\n", index, address);
        std::fflush(result);

        Random random{seed ^ (static_cast<u64>(address) << 20)};
        u32 returned = 0, faulted = 0, different = 0, bits = 0, hung = 0, nans = 0;
        for (u32 run = 0; run < runs && hung < kHangsForOneFunction; ++run)
        {
            u32 mxcsr;
            make_input(random, address, run, input, mxcsr);
            g_hung_exit.store(kExitFirstHung);
            g_limit.store(kReferenceMilliseconds);
            run_side(reference, address, input, mxcsr, y);
            if (y.exception == kHungException)
            {
                ++hung;
                reference.restore();
                continue;
            }
            g_limit.store(kOursMilliseconds);
            g_hung_exit.store(kExitSecondHung);
            run_side(ours, address, input, mxcsr, x);
            const u32 difference = compare(ours, x, reference, y);
            if (difference == kNan)
                ++nans;
            else if (difference)
            {
                ++different;
                bits |= difference;
                if (detail)
                    write_detail(address, run, mxcsr, ours, x, reference, y, detail);
            }
            else if (x.exception)
            {
                ++faulted;
            }
            else
            {
                ++returned;
            }
            ours.restore();
            reference.restore();
        }
        std::fprintf(result, "done\t%u\t%08X\t%u\t%u\t%u\t%u\t%u\t%u\n", index, address, returned, faulted, different,
                     bits, hung, nans);
        std::fflush(result);
    }
    std::fprintf(result, "end\t%u\n", static_cast<u32>(g_functions.size()));
    std::fclose(result);
    return 0;
}

#else

int main()
{
    return 2;
}

#endif
