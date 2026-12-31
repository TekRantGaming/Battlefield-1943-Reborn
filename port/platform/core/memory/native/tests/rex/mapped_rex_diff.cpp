// The mapped guest space (task T-0060) against ReXGlue's own rex::kernel::GuestAddressSpace (SDK 0.12 of Reborn
// 0.4.8.12), without the game. Windows only: it links rexkernel.dll of the private build. This is rex_heap_diff of
// T-0035 with our mapped space in place of the test store, and with the host pages compared as well.
//
// 1. The directed tests of T-0035 on ReXGlue's heaps and on the mapped space.
// 2. The random run of T-0035 on both, step by step: every record must be equal.
// 3. The host pages of both mappings, at startup, every 20000 steps and at the end: over the whole 4.5 GB, the
//    same runs of pages with the same state (committed or not) and the same access, at the same offsets.
// 4. At the end: every page of every heap's table equal, and the bytes of every committed page that the host
//    lets us read equal.
//
// Usage: mapped_rex_diff [steps]   (200000 by default)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <rex/kernel/heap.h>

#include "../../../kernel_memory.h"
#include "../../../tests/directed.h"
#include "../../../tests/rex_space_12.h"
#include "../../../tests/sequence.h"
#include "../../mapped_space.h"

using namespace bf::platform::memory;
using namespace bf::platform::memory::test;

namespace {

constexpr std::uint64_t kSpan = 0x120000000ull;  // the nine views
constexpr unsigned kHostCheckEvery = 20000;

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

std::unique_ptr<MappedGuestSpace> make_space()
{
    std::string error;
    std::unique_ptr<MappedGuestSpace> space = MappedGuestSpace::create(&error);
    if (!space) {
        std::printf("FAIL MappedGuestSpace::create: %s\n", error.c_str());
        std::exit(2);
    }
    return space;
}

struct MappedSpace {
    std::unique_ptr<MappedGuestSpace> space = make_space();
    GuestSpace &g() { return *space; }
};

const char *access_name(host::Access a)
{
    switch (a) {
    case host::Access::ReadOnly:
        return "read only";
    case host::Access::ReadWrite:
        return "read write";
    case host::Access::NoAccess:
    default:
        return "no access";
    }
}

// The host pages of a mapping, as offsets from its base.
std::vector<host::Region> host_state(const u8 *base)
{
    std::vector<host::Region> r = host::regions(base, base + kSpan);
    const std::uint64_t b = reinterpret_cast<std::uint64_t>(base);
    for (host::Region &x : r) {
        x.start -= b;
        x.end -= b;
    }
    return r;
}

bool same_region(const host::Region &a, const host::Region &b)
{
    return a.start == b.start && a.end == b.end && a.committed == b.committed && a.access == b.access;
}

bool compare_host(const char *when, const u8 *theirs, const u8 *ours)
{
    const std::vector<host::Region> a = host_state(theirs);
    const std::vector<host::Region> b = host_state(ours);
    const std::size_t n = a.size() < b.size() ? a.size() : b.size();
    for (std::size_t i = 0; i < n; i++) {
        if (same_region(a[i], b[i]))
            continue;
        std::printf("FAIL host pages %s, run %zu: rexglue %09llX to %09llX %s %s, ours %09llX to %09llX %s %s\n",
                    when, i, static_cast<unsigned long long>(a[i].start), static_cast<unsigned long long>(a[i].end),
                    a[i].committed ? "committed" : "not committed", access_name(a[i].access),
                    static_cast<unsigned long long>(b[i].start), static_cast<unsigned long long>(b[i].end),
                    b[i].committed ? "committed" : "not committed", access_name(b[i].access));
        return false;
    }
    if (a.size() != b.size()) {
        std::printf("FAIL host pages %s: rexglue %zu runs, ours %zu\n", when, a.size(), b.size());
        return false;
    }
    std::uint64_t committed = 0;
    for (const host::Region &r : a) {
        if (r.committed)
            committed += r.end - r.start;
    }
    std::printf("host pages %s: %zu runs equal, %llu MB committed\n", when, a.size(),
                static_cast<unsigned long long>(committed >> 20));
    return true;
}

// Every page of one heap's table, by region queries from the bottom (rex_heap_diff's check).
bool compare_table(const char *name, rex::kernel::BaseHeap *theirs, NativeHeap *ours)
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
    std::printf("heap %s: %u regions equal\n", name, regions);
    return true;
}

// The bytes of every committed region of one heap whose host pages can be read, in both spaces.
bool compare_bytes(const char *name, MappedHeap &heap, const u8 *theirs_base, const u8 *ours_base)
{
    const HostView &v = heap.view();
    u32 address = heap.heap_base();
    const std::uint64_t end = std::uint64_t(heap.heap_base()) + heap.heap_size();
    std::uint64_t bytes = 0;
    while (address < end) {
        RegionInfo info = {};
        if (!heap.query_region_info(address, &info) || !info.region_size)
            break;
        if (info.state & kAllocCommit) {
            const u8 *ours = v.host(address - heap.heap_base());
            const std::uint64_t offset = static_cast<std::uint64_t>(ours - ours_base);
            const u8 *theirs = theirs_base + offset;
            bool readable = true;
            for (const host::Region &r : host::regions(ours, ours + info.region_size))
                readable &= r.committed && r.access != host::Access::NoAccess;
            if (readable) {
                if (std::memcmp(theirs, ours, info.region_size) != 0) {
                    std::printf("FAIL bytes of heap %s at %08X, %08X bytes\n", name, address, info.region_size);
                    return false;
                }
                bytes += info.region_size;
            }
        }
        address += info.region_size;
    }
    std::printf("bytes of heap %s: %llu KB equal\n", name, static_cast<unsigned long long>(bytes >> 10));
    return true;
}

const u32 kBases[] = {0x00000000, 0x40000000, 0x80000000, 0x90000000, 0xA0000000, 0xC0000000, 0xE0000000};
const char *const kNames[] = {"v00000000", "v40000000", "v80000000", "v90000000", "vA0000000", "vC0000000",
                              "vE0000000"};

bool compare_tables(RexSpace &theirs, MappedGuestSpace &ours)
{
    bool ok = true;
    for (int i = 0; i < 7; i++)
        ok &= compare_table(kNames[i], theirs.memory.LookupHeap(kBases[i]), ours.tables().lookup_native(kBases[i]));
    ok &= compare_table("physical", theirs.memory.GetPhysicalHeap(), &ours.tables().physical_heap());
    return ok;
}

}  // namespace

int main(int argc, char **argv)
{
    const unsigned steps = argc > 1 ? static_cast<unsigned>(std::strtoul(argv[1], nullptr, 0)) : 200000;

    run_directed<RexSpace>();
    std::printf("directed tests on ReXGlue's heaps: %d checks, %d failed\n", g_checked, g_failed);
    const int failed_before = g_failed, checked_before = g_checked;
    run_directed<MappedSpace>();
    std::printf("directed tests on the mapped space: %d checks, %d failed\n", g_checked - checked_before,
                g_failed - failed_before);

    auto theirs = std::make_unique<RexSpace>();
    std::unique_ptr<MappedGuestSpace> ours = make_space();
    const u8 *theirs_base = theirs->memory.GetVirtualMembase();
    const u8 *ours_base = ours->virtual_base();
    bool ok = g_failed == 0;
    if (theirs->memory.GetPhysicalMembase() - theirs_base != ours->physical_base() - ours_base) {
        std::printf("FAIL physical base offsets differ\n");
        ok = false;
    }
    std::printf("at startup:\n");
    ok &= compare_tables(*theirs, *ours);
    ok &= compare_host("at startup", theirs_base, ours_base);

    Sequence seq_theirs(1943), seq_ours(1943);
    seq_theirs.start(theirs->g());
    seq_ours.start(*ours);
    unsigned done = 0;
    for (; ok && done < steps; done++) {
        const std::vector<u32> a = seq_theirs.step(theirs->g());
        const std::vector<u32> b = seq_ours.step(*ours);
        if (a != b) {
            std::printf("FAIL step %u differs\n", done);
            ok = false;
            break;
        }
        if ((done + 1) % kHostCheckEvery == 0) {
            const std::string when = "after step " + std::to_string(done + 1);
            ok &= compare_host(when.c_str(), theirs_base, ours_base);
        }
    }
    std::printf("random run: %u of %u steps equal\n", done, steps);

    if (ok) {
        std::printf("after the run:\n");
        ok &= compare_tables(*theirs, *ours);
        ok &= compare_host("at the end", theirs_base, ours_base);
        for (int i = 0; i < 7; i++)
            ok &= compare_bytes(kNames[i], *static_cast<MappedHeap *>(ours->lookup_heap(kBases[i])), theirs_base,
                                ours_base);
        ok &= compare_bytes("physical", ours->physical_heap(), theirs_base, ours_base);
    }
    std::printf(ok ? "mapped_rex_diff: all equal\n" : "mapped_rex_diff: FAILED\n");
    return ok ? 0 : 1;
}
