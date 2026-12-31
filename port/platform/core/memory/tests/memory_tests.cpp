// Host tests of the memory group (task T-0035), without the game: our twelve entries on our native heaps, against
// the guest memory and results ReXGlue gives (README.md has the rules; tests/rex_heap_diff.cpp checks the same
// calls on ReXGlue's own heaps). Runs on Windows and Linux. Exit code 0 when every check passes.
//
// Usage: memory_tests [steps]   (steps of the random run, 20000 by default)
#include <cstdio>
#include <cstdlib>

#include "../kernel_memory.h"
#include "../native_heap.h"
#include "directed.h"
#include "sequence.h"

using namespace bf::platform::memory;
using namespace bf::platform::memory::test;

namespace {

struct NativeSpace {
    NativeGuestSpace space;
    GuestSpace &g() { return space; }
};

// The hash of the random run of 20000 steps with seed 1943, as rex_heap_diff printed it for ReXGlue's heaps
// (which it found equal to ours, step by step).
constexpr unsigned long long kSequenceHash = 0xBFCD1449F79C4A68ull;
constexpr unsigned kSequenceSteps = 20000;

// Whether a range may be read, asked of the pages alone and the long way: a range at the end of a region, of a few
// bytes to a few pages.
void ask_both_ways(GuestSpace &g, test::Rng &rng, unsigned (&answers)[2], unsigned &different)
{
    const u32 any = rng.next();
    Heap *const heap = g.lookup_heap(any);
    RegionInfo info = {};
    if (!heap || !heap->query_region_info(any, &info))
        return;
    const u32 page = heap->page_size();
    const u32 low = any - any % page + info.region_size + rng.below(2 * page) - page;
    const u32 high = low + (rng.below(2) ? rng.below(16) : rng.below(4 * page));
    const bool answer = heap->range_readable(low, high);
    ++answers[answer];
    different += answer != heap->Heap::range_readable(low, high);
}

void test_sequence(unsigned steps)
{
    NativeGuestSpace g;
    test::Sequence seq(1943);
    test::Rng rng(43);
    unsigned answers[2] = {}, different = 0;
    seq.start(g);
    std::uint64_t h = test::kHashStart;
    for (unsigned i = 0; i < steps; i++) {
        h = test::hash_record(h, seq.step(g));
        ask_both_ways(g, rng, answers, different);
    }
    std::printf("ranges asked both ways: %u may be read, %u not\n", answers[1], answers[0]);
    eq("a range is readable both ways or not at all", different, 0u);
    eq("both answers were there", answers[0] > 100 && answers[1] > 100, true);
    std::printf("random run: %u steps, hash %016llX\n", steps, static_cast<unsigned long long>(h));
    if (steps == kSequenceSteps && kSequenceHash)
        eq("random run hash equals ReXGlue's", h, kSequenceHash);
}

}  // namespace

int main(int argc, char **argv)
{
    const unsigned steps = argc > 1 ? static_cast<unsigned>(std::strtoul(argv[1], nullptr, 0)) : kSequenceSteps;
    run_directed<NativeSpace>();
    // The physical heap is not reachable by a guest address: checked on ours only.
    {
        NativeGuestSpace g;
        RegionInfo info = {};
        eq("physical heap top reserved", g.physical_heap().query_region_info(0x1FFF0000, &info), 1);
        eq("physical heap top state", info.state, kAllocReserve);
    }
    test_sequence(steps);
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return g_failed ? 1 : 0;
}
