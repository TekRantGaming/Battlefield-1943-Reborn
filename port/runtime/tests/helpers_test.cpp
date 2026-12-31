// The helpers, the tables, the context and the hook marshalling of both runtimes, compared bit for bit.
// run_tests.py builds it with helpers_ours.cpp and helpers_sdk.cpp.
//
// The three conversions and the two 16 bit pair helpers see every input there is, the 8 bit ones every pair
// in every lane. The rest see random and edge inputs.

#include <immintrin.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include "../include/bf/runtime/context.h"
#include "helpers_side.h"

namespace bf_test_ours
{
const bf_test::Functions &functions();
}

namespace bf_test_sdk
{
const bf_test::Functions &functions();
}

namespace bf_test
{

std::uint64_t g_hook_got[16];

std::uint32_t hook_many(std::uint32_t a, std::int32_t b, std::uint16_t c, std::int8_t d, std::uint32_t e,
                        std::uint32_t f, std::uint32_t g, std::uint32_t h, std::uint32_t i, std::uint32_t j)
{
    const std::uint64_t got[] = {a, static_cast<std::uint64_t>(b), c, static_cast<std::uint64_t>(d), e, f, g, h, i, j};
    std::memcpy(g_hook_got, got, sizeof(got));
    return a + i + j;
}

float hook_floats(float a, double b, std::uint32_t c, float d, double e)
{
    std::memcpy(&g_hook_got[0], &a, 4);
    std::memcpy(&g_hook_got[1], &b, 8);
    g_hook_got[2] = c;
    std::memcpy(&g_hook_got[3], &d, 4);
    std::memcpy(&g_hook_got[4], &e, 8);
    return a;
}

double hook_float_tail(float a, float b, float c, float d, float e, float f, float g, float h, float i, float j,
                       float k, float l, float m, float n)
{
    const float got[] = {a, b, c, d, e, f, g, h, i, j, k, l, m, n};
    std::memcpy(g_hook_got, got, sizeof(got));
    return static_cast<double>(m);
}

std::uint8_t *hook_pointer(std::uint8_t *a, std::uint32_t offset)
{
    g_hook_got[0] = reinterpret_cast<std::uintptr_t>(a);
    return a ? a + (offset & 0xFFF) : nullptr;
}

std::int32_t hook_negative(std::int32_t a)
{
    return a;
}

void hook_nothing()
{
    g_hook_got[0] = 5;
}

bool hook_bool(bool a, std::uint64_t b)
{
    g_hook_got[0] = a;
    g_hook_got[1] = b;
    return !a;
}

std::int64_t hook_wide(std::int64_t a)
{
    g_hook_got[0] = static_cast<std::uint64_t>(a);
    return -a;
}

} // namespace bf_test

namespace
{

using namespace bf_test;

constexpr std::size_t kVectors = 4096;
constexpr std::size_t kWords = kVectors * 4;
constexpr std::uint32_t kExceptionMasks = 0x1F80;
constexpr std::uint32_t kStatus = 0x3F;
constexpr std::uint32_t kRound[] = {0x0000, 0x2000, 0x4000, 0x6000};
constexpr std::uint32_t kFlush = 0x8040;

const char *const kNames[] = {"vctsxs", "vctuxs", "cvtepu32_ps", "adds_epu32", "avg_epi8", "avg_epi16",
                              "cmpgt_epu16", "sllv_epi8", "sllv_epi16", "sllv_epi32", "vsr", "perm_epi8"};
static_assert(sizeof(kNames) / sizeof(kNames[0]) == kOperationCount);

std::atomic<std::uint64_t> g_failures{0};
int g_threads = 4;

struct Random
{
    std::uint64_t state;

    std::uint64_t next()
    {
        state += 0x9E3779B97F4A7C15ull;
        std::uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
};

struct alignas(16) Block
{
    std::uint32_t a[kWords], b[kWords], c[kWords], ours[kWords], sdk[kWords];
};

void fail(const char *what, std::uint64_t detail)
{
    if (g_failures++ < 20)
        std::printf("DIFFERENT: %s at 0x%llX\n", what, static_cast<unsigned long long>(detail));
}

// Runs blocks over g_threads threads.
template <typename Fill>
void compare_blocks(Operation op, std::uint32_t mxcsr, std::uint64_t blocks, const Fill &fill)
{
    std::atomic<std::uint64_t> next{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < g_threads; ++t)
    {
        threads.emplace_back([&] {
            const Functions &ours = bf_test_ours::functions();
            const Functions &sdk = bf_test_sdk::functions();
            auto *block = new Block{};
            _mm_setcsr(mxcsr);
            for (std::uint64_t n; (n = next++) < blocks;)
            {
                fill(*block, n);
                ours.vector(op, block->a, block->b, block->c, block->ours, kVectors);
                sdk.vector(op, block->a, block->b, block->c, block->sdk, kVectors);
                if (std::memcmp(block->ours, block->sdk, sizeof(block->ours)) != 0)
                    fail(kNames[op], n);
            }
            delete block;
        });
    }
    for (std::thread &thread : threads)
        thread.join();
}

void check_conversions()
{
    const std::uint64_t blocks = 0x100000000ull / kWords;
    for (const Operation op : {kSignedSaturate, kUnsignedSaturate, kUnsignedToFloat})
    {
        for (const std::uint32_t round : kRound)
        {
            for (const std::uint32_t flush : {0u, kFlush})
            {
                compare_blocks(op, kExceptionMasks | round | flush, blocks, [](Block &block, std::uint64_t n) {
                    for (std::size_t i = 0; i < kWords; ++i)
                        block.a[i] = static_cast<std::uint32_t>(n * kWords + i);
                });
            }
        }
        std::printf("%-12s every input in 8 float modes\n", kNames[op]);
        std::fflush(stdout);
    }
}

void check_pairs16()
{
    // Each pair of 16 bit values once: 8 lanes to a vector.
    const std::uint64_t blocks = 0x100000000ull / (kWords * 2);
    for (const Operation op : {kAverageS16, kGreaterU16, kShiftLeft16})
    {
        compare_blocks(op, kExceptionMasks, blocks, [](Block &block, std::uint64_t n) {
            for (std::size_t i = 0; i < kWords * 2; ++i)
            {
                const std::uint64_t pair = n * (kWords * 2) + i;
                const auto low = static_cast<std::uint16_t>(pair);
                const auto high = static_cast<std::uint16_t>(pair >> 16);
                std::memcpy(reinterpret_cast<char *>(block.a) + i * 2, &low, 2);
                std::memcpy(reinterpret_cast<char *>(block.b) + i * 2, &high, 2);
            }
        });
        std::printf("%-12s every pair\n", kNames[op]);
        std::fflush(stdout);
    }
}

void check_pairs8()
{
    for (const Operation op : {kAverageS8, kShiftLeft8})
    {
        compare_blocks(op, kExceptionMasks, 64, [](Block &block, std::uint64_t n) {
            for (std::size_t i = 0; i < sizeof(block.a); ++i)
            {
                const std::uint64_t pair = n * 4 + i + n / 16;
                reinterpret_cast<std::uint8_t *>(block.a)[i] = static_cast<std::uint8_t>(pair);
                reinterpret_cast<std::uint8_t *>(block.b)[i] = static_cast<std::uint8_t>(pair >> 8);
            }
        });
        std::printf("%-12s every pair\n", kNames[op]);
    }
}

void check_random()
{
    for (const Operation op : {kAddsU32, kShiftLeft32, kShiftRight, kPermuteBytes})
    {
        compare_blocks(op, kExceptionMasks, 40000, [](Block &block, std::uint64_t n) {
            Random random{n * 0x1943 + 7};
            for (std::size_t i = 0; i < kWords; ++i)
            {
                const std::uint64_t r = random.next();
                block.a[i] = static_cast<std::uint32_t>(r);
                block.b[i] = static_cast<std::uint32_t>(r >> 32);
                if (n % 4 == 1)
                    block.b[i] %= 40;
                else if (n % 4 == 2)
                    block.a[i] = ~block.b[i] + static_cast<std::uint32_t>(r % 3) - 1;
                block.c[i] = static_cast<std::uint32_t>(random.next());
            }
        });
        std::printf("%-12s %d random vectors\n", kNames[op], static_cast<int>(40000 * kVectors));
        std::fflush(stdout);
    }
}

void check_permute(const Functions &ours, const Functions &sdk)
{
    Random random{3};
    alignas(16) std::uint32_t a[4], x[1024], y[1024];
    for (int n = 0; n < 100000; ++n)
    {
        for (std::uint32_t &value : a)
            value = static_cast<std::uint32_t>(random.next());
        ours.permute(a, x);
        sdk.permute(a, y);
        if (std::memcmp(x, y, sizeof(x)) != 0)
            fail("permute_ps", static_cast<std::uint64_t>(n));
    }
    std::printf("permute_ps   all 256 orders, 100000 vectors each\n");
}

void check_fpscr(const Functions &ours, const Functions &sdk)
{
    std::uint64_t cases = 0;
    for (int op = 0; op < kFpscrOperationCount; ++op)
    {
        for (int c = 0; c < 64; ++c)
        {
            // The cache and the host each in the four rounding modes with each flush bit. The exceptions stay
            // masked, or the test itself would trap.
            const std::uint32_t cached =
                kExceptionMasks | kRound[c & 3] | ((c & 4) ? 0x8000u : 0u) | ((c & 8) ? 0x40u : 0u) | ((c >> 4) & 3);
            for (int h = 0; h < 16; ++h)
            {
                const std::uint32_t host =
                    kExceptionMasks | kRound[h & 3] | ((h & 4) ? 0x8000u : 0u) | ((h & 8) ? 0x40u : 0u);
                for (const std::uint32_t value :
                     {0u, 1u, 2u, 3u, 4u, 0xFFFFFFFFu, 0x8040u, 0x6000u, 0xDFC0u, 0x1F80u})
                {
                    std::uint32_t after_ours, after_sdk;
                    _mm_setcsr(host);
                    const std::uint32_t x = ours.fpscr(static_cast<FpscrOperation>(op), cached, value, &after_ours);
                    const std::uint32_t host_ours = _mm_getcsr() & ~kStatus;
                    _mm_setcsr(host);
                    const std::uint32_t y = sdk.fpscr(static_cast<FpscrOperation>(op), cached, value, &after_sdk);
                    const std::uint32_t host_sdk = _mm_getcsr() & ~kStatus;
                    _mm_setcsr(kExceptionMasks);
                    ++cases;
                    if (x != y || host_ours != host_sdk || (after_ours & ~kStatus) != (after_sdk & ~kStatus))
                        fail("fpscr", static_cast<std::uint64_t>(op) << 32 | cached);
                }
            }
        }
    }
    std::printf("fpscr        %llu cases\n", static_cast<unsigned long long>(cases));
}

void check_compare(const Functions &ours, const Functions &sdk)
{
    const std::uint64_t edges[] = {0, 1, 2, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x7FFFFFFFFFFFFFFF,
                                   0x8000000000000000, 0xFFFFFFFFFFFFFFFF, 0x3FF0000000000000, 0xBFF0000000000000,
                                   0x7FF0000000000000, 0xFFF0000000000000, 0x7FF8000000000000, 0x7FF0000000000001,
                                   0x000FFFFFFFFFFFFF, 15, 0xFFFF};
    const std::size_t count = sizeof(edges) / sizeof(edges[0]);
    Random random{11};
    std::uint64_t cases = 0;
    for (int op = 0; op < kCompareCount; ++op)
    {
        for (std::uint64_t n = 0; n < 2000000; ++n)
        {
            const std::uint64_t r = random.next();
            std::uint64_t a = random.next();
            std::uint64_t b = (r & 1) ? a : random.next();
            if (n < count * count)
            {
                a = edges[n / count];
                b = edges[n % count];
            }
            else if (r & 2)
            {
                a = edges[(r >> 8) % count];
            }
            if (op == kRawRoundTrip)
                a &= 15;
            if (op == kMaskFloat || op == kMaskInteger)
                b = (r & 4) ? (op == kMaskFloat ? 0xF : 0xFFFF) : b;
            ++cases;
            const auto so = static_cast<std::uint8_t>(r >> 63);
            if (ours.compare(static_cast<Compare>(op), a, b, so) != sdk.compare(static_cast<Compare>(op), a, b, so))
                fail("cr compare", a);
        }
    }
    std::printf("cr           %llu cases\n", static_cast<unsigned long long>(cases));
}

void check_layout(const Functions &ours, const Functions &sdk)
{
    std::uint8_t x[1024], y[1024];
    ours.tables(x);
    sdk.tables(y);
    if (std::memcmp(x, y, sizeof(x)) != 0)
        fail("the tables", 0);
    std::printf("tables       4 of 256 bytes\n");

    std::uint32_t a[600], b[600];
    const std::size_t count = ours.layout(a);
    if (count != sdk.layout(b) || std::memcmp(a, b, count * 4) != 0)
        fail("the layout", count);
    std::printf("layout       %zu offsets, sizes and defaults\n", count);
}

void check_hooks(const Functions &ours, const Functions &sdk)
{
    constexpr std::uint32_t kBytes = 0x4000;
    std::vector<std::uint8_t> memory(kBytes);
    Random random{17};
    for (int n = 0; n < 200000; ++n)
    {
        const int signature = n % kHookSignatures;
        for (std::uint8_t &byte : memory)
        {
            if (n % 1000 != 0)
                break;
            byte = static_cast<std::uint8_t>(random.next());
        }
        PPCContext input{};
        PPCRegister *const integers = &input.r3;
        for (int i = 0; i < 32; ++i)
            integers[i].u64 = random.next();
        input.r1.u64 = 0x1000 + (random.next() % 0x100) * 16;
        if (signature == 3)
            input.r3.u64 = (random.next() & 3) ? 0x100 + random.next() % 0x1000 : 0;
        PPCRegister *const floats = &input.f0;
        for (int i = 0; i < 32; ++i)
            floats[i].u64 = random.next();

        PPCContext x = input, y = input;
        std::uint64_t got[16];
        std::memset(g_hook_got, 0, sizeof(g_hook_got));
        ours.hook(signature, x, memory.data());
        std::memcpy(got, g_hook_got, sizeof(got));
        std::memset(g_hook_got, 0, sizeof(g_hook_got));
        sdk.hook(signature, y, memory.data());
        if (std::memcmp(&x, &y, sizeof(x)) != 0 || std::memcmp(got, g_hook_got, sizeof(got)) != 0)
            fail("hook", static_cast<std::uint64_t>(signature));
    }
    std::printf("hooks        200000 calls of %d signatures\n", kHookSignatures);
}

} // namespace

int main(int argc, char **argv)
{
    if (argc > 1)
        g_threads = std::atoi(argv[1]);
    const Functions &ours = bf_test_ours::functions();
    const Functions &sdk = bf_test_sdk::functions();

    check_layout(ours, sdk);
    check_fpscr(ours, sdk);
    check_compare(ours, sdk);
    check_hooks(ours, sdk);
    check_permute(ours, sdk);
    check_pairs8();
    check_random();
    check_pairs16();
    check_conversions();

    std::printf("%s: %llu differences\n", g_failures ? "FAIL" : "PASS",
                static_cast<unsigned long long>(g_failures.load()));
    return g_failures ? 1 : 0;
}
