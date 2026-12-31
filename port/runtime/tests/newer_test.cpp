// What the game's code of SDK 0.12's generator calls, compared bit for bit with SDK 0.12 (Reborn 0.4.8.12).
// run_tests.py builds it with newer_ours.cpp and newer_sdk.cc.
//
// The conversions, the logarithm and the packing to halves see every float there is, the pairs of 16 and 8 bits every
// pair. The rest see random and edge inputs.

#include <immintrin.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include "newer_side.h"

namespace bf_newer_ours
{
const bf_newer::Functions &functions();
}

namespace bf_newer_sdk
{
const bf_newer::Functions &functions();
}

namespace
{

using namespace bf_newer;

constexpr std::size_t kVectors = 4096;
constexpr std::size_t kWords = kVectors * 4;
constexpr std::uint32_t kExceptionMasks = 0x1F80;
constexpr std::uint32_t kStatus = 0x3F;
constexpr std::uint32_t kRound[] = {0x0000, 0x2000, 0x4000, 0x6000};
constexpr std::uint32_t kFlush = 0x8040;

const char *const kNames[] = {
    "Log2Estimate",      "Convert f32 u32",   "ConvertSaturate i32", "ConvertSaturate u32", "IsConvertSaturating i32",
    "IsConvertSaturating u32", "PackD3D 5 2 2", "PackD3D 5 3 0",     "PackD3D 3 1 3",       "Average i16",
    "CompareGreater u16", "ShiftLeftLanes u16", "Average i8",        "ShiftLeftLanes u8",   "AddSaturate u32",
    "IsAddSaturating",   "IsPackSaturating",  "ShiftRightBits",      "PermuteBytes",        "andnot_ps",
    "cmple_ps"};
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

// How many differences came since the last line that was printed.
const char *found()
{
    static std::uint64_t before = 0;
    static char text[40];
    const std::uint64_t now = g_failures;
    text[0] = 0;
    if (now != before)
        std::snprintf(text, sizeof(text), ", %llu DIFFERENT", static_cast<unsigned long long>(now - before));
    before = now;
    return text;
}

template <typename Fill>
void compare_blocks(Operation op, std::uint32_t mxcsr, std::uint64_t blocks, const Fill &fill)
{
    std::atomic<std::uint64_t> next{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < g_threads; ++t)
    {
        threads.emplace_back([&] {
            const Functions &ours = bf_newer_ours::functions();
            const Functions &sdk = bf_newer_sdk::functions();
            auto *block = new Block{};
            _mm_setcsr(mxcsr);
            for (std::uint64_t n; (n = next++) < blocks;)
            {
                fill(*block, n);
                ours.vector(op, block->a, block->b, block->c, block->ours, kVectors);
                sdk.vector(op, block->a, block->b, block->c, block->sdk, kVectors);
                if (std::memcmp(block->ours, block->sdk, sizeof(block->ours)) == 0)
                    continue;
                for (std::size_t i = 0; i < kWords; ++i)
                    if (block->ours[i] != block->sdk[i])
                    {
                        fail(kNames[op], block->a[i]);
                        break;
                    }
            }
            delete block;
        });
    }
    for (std::thread &thread : threads)
        thread.join();
}

// Every word as an input. In a vector the four words are neighbours, or one of them is far from the rest, so that
// the ways out for "every lane is an ordinary one" are met with one lane that is not.
void check_every_word()
{
    const std::uint64_t blocks = 0x100000000ull / kWords;
    for (const Operation op : {kLog2, kSignedSaturate, kUnsignedSaturate, kUnsignedToFloat, kSignedClamps,
                               kUnsignedClamps, kPack522, kPack530, kPack313})
    {
        const bool rounds = op == kSignedSaturate || op == kUnsignedSaturate || op == kUnsignedToFloat;
        for (int round = 0; round < (rounds ? 4 : 1); ++round)
            for (const std::uint32_t flush : {0u, kFlush})
                compare_blocks(op, kExceptionMasks | kRound[round] | flush, blocks, [](Block &block, std::uint64_t n) {
                    for (std::size_t i = 0; i < kWords; ++i)
                    {
                        const auto word = static_cast<std::uint32_t>(n * kWords + i);
                        block.a[i] = (i & 4) && (i & 3) == ((i >> 3) & 3) ? word * 0x9E3779B1u : word;
                        block.b[i] = ~word;
                    }
                });
        std::printf("%-24s every word in %d float modes%s\n", kNames[op], rounds ? 8 : 2, found());
        std::fflush(stdout);
    }
}

// Every word alone in its vector, with zeros beside it. These say whether any lane was clamped, so a lane that answers
// wrong hides behind a neighbour that is clamped too.
void check_every_word_alone()
{
    for (const Operation op : {kSignedClamps, kUnsignedClamps, kPack522, kPack530, kPack313})
    {
        compare_blocks(op, kExceptionMasks | kFlush, 0x100000000ull / kVectors, [](Block &block, std::uint64_t n) {
            std::memset(block.a, 0, sizeof(block.a));
            std::memset(block.b, 0, sizeof(block.b));
            for (std::size_t i = 0; i < kVectors; ++i)
                block.a[i * 4 + ((n + i) & 3)] = static_cast<std::uint32_t>(n * kVectors + i);
        });
        std::printf("%-24s every word alone%s\n", kNames[op], found());
        std::fflush(stdout);
    }
}

void check_pairs()
{
    for (const Operation op : {kAverageS16, kGreaterU16, kShiftLeft16})
    {
        compare_blocks(op, kExceptionMasks, 0x100000000ull / (kWords * 2), [](Block &block, std::uint64_t n) {
            for (std::size_t i = 0; i < kWords * 2; ++i)
            {
                const std::uint64_t pair = n * (kWords * 2) + i;
                const auto low = static_cast<std::uint16_t>(pair);
                const auto high = static_cast<std::uint16_t>(pair >> 16);
                std::memcpy(reinterpret_cast<char *>(block.a) + i * 2, &low, 2);
                std::memcpy(reinterpret_cast<char *>(block.b) + i * 2, &high, 2);
            }
        });
        std::printf("%-24s every pair%s\n", kNames[op], found());
        std::fflush(stdout);
    }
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
        std::printf("%-24s every pair%s\n", kNames[op], found());
    }
}

void check_random()
{
    for (const Operation op :
         {kAddsU32, kAddClamps, kPackClamps, kShiftRight, kPermuteBytes, kAndNot, kLessOrEqual, kPack313, kPack522})
    {
        compare_blocks(op, kExceptionMasks, 40000, [](Block &block, std::uint64_t n) {
            Random random{n * 0x1943 + 7};
            for (std::size_t i = 0; i < kWords; ++i)
            {
                const std::uint64_t r = random.next();
                block.a[i] = static_cast<std::uint32_t>(r);
                block.b[i] = static_cast<std::uint32_t>(r >> 32);
                // Near the limits: small words, sums around the top, words around 0x8000 of either sign.
                if (n % 4 == 1)
                    block.b[i] %= 40;
                else if (n % 4 == 2)
                    block.a[i] = ~block.b[i] + static_cast<std::uint32_t>(r % 3) - 1;
                else if (n % 4 == 3)
                {
                    const auto near = [](std::uint32_t x) {
                        return (x & 0x100 ? 0x8000u : static_cast<std::uint32_t>(-0x8000)) + (x & 7) - 4;
                    };
                    block.a[i] = r >> 60 ? static_cast<std::uint32_t>(static_cast<std::int16_t>(r)) : near(block.a[i]);
                    block.b[i] = (r >> 56 & 15) ? static_cast<std::uint32_t>(static_cast<std::int16_t>(r >> 16))
                                                : near(block.b[i]);
                }
                block.c[i] = static_cast<std::uint32_t>(random.next());
            }
        });
        std::printf("%-24s %d random vectors%s\n", kNames[op], static_cast<int>(40000 * kVectors), found());
        std::fflush(stdout);
    }
}

// Each store at each place in a block of 16, with bytes around it that must stay.
void check_stores(const Functions &ours, const Functions &sdk)
{
    Random random{23};
    std::uint64_t cases = 0;
    for (int n = 0; n < 200000; ++n)
    {
        alignas(16) std::uint8_t x[128], y[128];
        for (std::size_t i = 0; i < sizeof(x); ++i)
            x[i] = y[i] = static_cast<std::uint8_t>(random.next());
        std::uint32_t value[4];
        for (std::uint32_t &word : value)
            word = static_cast<std::uint32_t>(random.next());
        const std::uint32_t left = 32 + (n & 15);
        // The game's pairs are the two halves of one register, and now and then two places that are not.
        const std::uint32_t right = (n >> 4 & 3) ? left + 16 : 32 + static_cast<std::uint32_t>(random.next() % 64);
        for (int op = 0; op < kStoreCount; ++op)
        {
            ours.store(static_cast<Store>(op), x, left, right, value);
            sdk.store(static_cast<Store>(op), y, left, right, value);
            ++cases;
            if (std::memcmp(x, y, sizeof(x)) != 0)
                fail("a store of a part of a register", static_cast<std::uint64_t>(op) << 32 | left << 8 | right);
        }
    }
    std::printf("%-24s %llu cases%s\n", "stores of a part", static_cast<unsigned long long>(cases), found());
}

void check_fpscr(const Functions &ours, const Functions &sdk)
{
    std::uint64_t cases = 0;
    for (int op = 0; op < kFpscrOperations; ++op)
        for (int c = 0; c < 64; ++c)
        {
            const std::uint32_t cached =
                kExceptionMasks | kRound[c & 3] | ((c & 4) ? 0x8000u : 0u) | ((c & 8) ? 0x40u : 0u) | ((c >> 4) & 3);
            for (int h = 0; h < 16; ++h)
            {
                const std::uint32_t host =
                    kExceptionMasks | kRound[h & 3] | ((h & 4) ? 0x8000u : 0u) | ((h & 8) ? 0x40u : 0u);
                for (const std::uint32_t value : {0u, 1u, 2u, 3u, 4u, 0xFFFFFFFFu, 0x8040u, 0x6000u, 0x1F80u})
                {
                    std::uint32_t after_ours, after_sdk;
                    _mm_setcsr(host);
                    const std::uint32_t x = ours.fpscr(op, cached, value, &after_ours);
                    const std::uint32_t host_ours = _mm_getcsr() & ~kStatus;
                    _mm_setcsr(host);
                    const std::uint32_t y = sdk.fpscr(op, cached, value, &after_sdk);
                    const std::uint32_t host_sdk = _mm_getcsr() & ~kStatus;
                    _mm_setcsr(kExceptionMasks);
                    ++cases;
                    if (x != y || host_ours != host_sdk || (after_ours & ~kStatus) != (after_sdk & ~kStatus))
                        fail("fpscr", static_cast<std::uint64_t>(op) << 32 | cached);
                }
            }
        }
    std::printf("%-24s %llu cases%s\n", "fpscr", static_cast<unsigned long long>(cases), found());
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
    for (int op = 0; op < kCompareOperations; ++op)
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
                a = edges[(r >> 8) % count];
            if (op == 5)
                a &= 15;
            if (op >= 6 && (r & 4))
                b = op == 6 ? 0xF : 0xFFFF;
            ++cases;
            const auto so = static_cast<std::uint8_t>(r >> 63);
            if (ours.compare(op, a, b, so) != sdk.compare(op, a, b, so))
                fail("cr", a);
        }
    std::printf("%-24s %llu cases%s\n", "cr", static_cast<unsigned long long>(cases), found());
}

void check_layout(const Functions &ours, const Functions &sdk)
{
    std::uint8_t x[1024], y[1024];
    ours.tables(x);
    sdk.tables(y);
    if (std::memcmp(x, y, sizeof(x)) != 0)
        fail("the tables", 0);
    std::printf("%-24s 4 of 256 bytes%s\n", "tables", found());

    std::uint32_t a[600], b[600];
    const std::size_t count = ours.layout(a);
    if (count != sdk.layout(b))
        fail("the layout's length", count);
    for (std::size_t i = 0; i < count; ++i)
        if (a[i] != b[i])
        {
            std::printf("layout entry %zu: %u, the SDK has %u\n", i, a[i], b[i]);
            fail("the layout", i);
        }
    std::printf("%-24s %zu offsets, sizes and defaults%s\n", "layout", count, found());
}

} // namespace

int main(int argc, char **argv)
{
    if (argc > 1)
        g_threads = std::atoi(argv[1]);
    const Functions &ours = bf_newer_ours::functions();
    const Functions &sdk = bf_newer_sdk::functions();

    check_layout(ours, sdk);
    check_fpscr(ours, sdk);
    check_compare(ours, sdk);
    check_stores(ours, sdk);
    check_random();
    check_pairs();
    check_every_word();
    check_every_word_alone();

    std::printf("%s: %llu differences\n", g_failures ? "FAIL" : "PASS",
                static_cast<unsigned long long>(g_failures.load()));
    return g_failures ? 1 : 0;
}
