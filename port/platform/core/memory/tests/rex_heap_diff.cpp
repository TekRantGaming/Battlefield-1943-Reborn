// The memory group (task T-0035) on ReXGlue's own heaps against our native heaps, without the game. Windows only:
// it links rexkernel.dll of the private build (SDK 0.12 of Reborn 0.4.8.12) and makes its
// rex::kernel::GuestAddressSpace, the object Reborn's kernel uses.
//
// 1. The directed tests of directed.h on ReXGlue's heaps: every expected value of memory_tests is ReXGlue's.
// 2. The random run of sequence.h on both, step by step: every record must be equal.
// 3. After the run, every page of every heap: same state, region, protection; and the same free page counts.
//
// Usage: rex_heap_diff [steps]   (200000 by default; the hash of the first 20000 is printed for memory_tests)
//
// Built only by tests/CMakeLists.txt, which defines BF_REX_HEAP_DIFF. It needs the ReXGlue
// headers (C++23, the Microsoft library), so the host syntax check of scripts/ci/check_cpp.py sees an empty file;
// its compile check is that build (README.md).
#if defined(BF_REX_HEAP_DIFF)
#include <cstdio>
#include <cstdlib>
#include <memory>

#include <rex/kernel/heap.h>

#include "../kernel_memory.h"
#include "../native_heap.h"
#include "directed.h"
#include "rex_space_12.h"
#include "sequence.h"

using namespace bf::platform::memory;
using namespace bf::platform::memory::test;

namespace {

struct RexSpace {
    rex::kernel::GuestAddressSpace memory;
    RexGuestSpace space{&memory};
    RexSpace()
    {
        if (!memory.Initialize()) {
            std::printf("FAIL rex::kernel::GuestAddressSpace::Initialize\n");
            std::exit(2);
        }
    }
    GuestSpace &g() { return space; }
};

bool same_record(const std::vector<u32> &a, const std::vector<u32> &b)
{
    return a == b;
}

void print_record(const char *who, const std::vector<u32> &r)
{
    std::printf("  %s:", who);
    for (u32 w : r)
        std::printf(" %08X", w);
    std::printf("\n");
}

// Every page of one heap, by region queries from the bottom: the regions must match one for one.
bool compare_heap(const char *name, rex::kernel::BaseHeap *theirs, NativeHeap *ours)
{
    u32 address = theirs->GetHeapBase();
    const std::uint64_t end = std::uint64_t(theirs->GetHeapBase()) + theirs->GetHeapSize();
    u32 regions = 0;
    while (address < end) {
        rex::kernel::HeapAllocation a = {};
        RegionInfo b = {};
        theirs->QueryRegionInfo(address, &a);
        ours->query_region_info(address, &b);
        if (a.allocation_base != b.allocation_base || a.allocation_protect != b.allocation_protect ||
            a.region_size != b.region_size || a.state != b.state || a.protect != b.protect ||
            (a.state && a.allocation_size != b.allocation_size)) {
            std::printf("FAIL heap %s at %08X: rexglue base %08X size %08X state %u protect %u, ours base %08X "
                        "size %08X state %u protect %u\n",
                        name, address, a.allocation_base, a.region_size, a.state, a.protect, b.allocation_base,
                        b.region_size, b.state, b.protect);
            return false;
        }
        if (!a.region_size)
            break;
        address += a.region_size;
        regions++;
    }
    if (theirs->GetUnreservedPageCount() != ours->unreserved_page_count()) {
        std::printf("FAIL heap %s free pages: rexglue %u, ours %u\n", name, theirs->GetUnreservedPageCount(),
                    ours->unreserved_page_count());
        return false;
    }
    std::printf("heap %s: %u regions equal, %u free pages\n", name, regions, ours->unreserved_page_count());
    return true;
}

}  // namespace

int main(int argc, char **argv)
{
    const unsigned steps = argc > 1 ? static_cast<unsigned>(std::strtoul(argv[1], nullptr, 0)) : 200000;

    run_directed<RexSpace>();
    std::printf("directed tests on ReXGlue's heaps: %d checks, %d failed\n", g_checked, g_failed);

    auto theirs = std::make_unique<RexSpace>();
    auto ours = std::make_unique<NativeGuestSpace>();
    bool ok = g_failed == 0;
    {
        const u32 bases[] = {0x00000000, 0x40000000, 0x80000000, 0x90000000, 0xA0000000, 0xC0000000, 0xE0000000};
        const char *names[] = {"v00000000", "v40000000", "v80000000", "v90000000", "vA0000000", "vC0000000",
                               "vE0000000"};
        std::printf("at startup:\n");
        for (int i = 0; i < 7; i++)
            ok &= compare_heap(names[i], theirs->memory.LookupHeap(bases[i]), ours->lookup_native(bases[i]));
        ok &= compare_heap("physical", theirs->memory.GetPhysicalHeap(), &ours->physical_heap());
    }

    Sequence seq_theirs(1943), seq_ours(1943);
    seq_theirs.start(theirs->g());
    seq_ours.start(*ours);
    std::uint64_t h_theirs = kHashStart, h_ours = kHashStart;
    unsigned done = 0;
    for (; ok && done < steps; done++) {
        const std::vector<u32> a = seq_theirs.step(theirs->g());
        const std::vector<u32> b = seq_ours.step(*ours);
        if (!same_record(a, b)) {
            std::printf("FAIL step %u differs\n", done);
            print_record("rexglue", a);
            print_record("ours   ", b);
            ok = false;
            break;
        }
        if (done < 20000) {
            h_theirs = hash_record(h_theirs, a);
            h_ours = hash_record(h_ours, b);
        }
        if (done + 1 == 20000)
            std::printf("hash of the first 20000 steps: rexglue %016llX, ours %016llX\n",
                        static_cast<unsigned long long>(h_theirs), static_cast<unsigned long long>(h_ours));
    }
    std::printf("random run: %u of %u steps equal\n", done, steps);

    if (ok) {
        const u32 bases[] = {0x00000000, 0x40000000, 0x80000000, 0x90000000, 0xA0000000, 0xC0000000, 0xE0000000};
        const char *names[] = {"v00000000", "v40000000", "v80000000", "v90000000", "vA0000000", "vC0000000",
                               "vE0000000"};
        std::printf("after the run:\n");
        for (int i = 0; i < 7; i++)
            ok &= compare_heap(names[i], theirs->memory.LookupHeap(bases[i]), ours->lookup_native(bases[i]));
        ok &= compare_heap("physical", theirs->memory.GetPhysicalHeap(), &ours->physical_heap());
    }
    std::printf(ok ? "rex_heap_diff: all equal\n" : "rex_heap_diff: FAILED\n");
    return ok ? 0 : 1;
}

#endif  // BF_REX_HEAP_DIFF
