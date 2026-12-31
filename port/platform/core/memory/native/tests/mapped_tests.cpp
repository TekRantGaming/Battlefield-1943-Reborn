// Host tests of the mapped guest space (task T-0060), without the game and without ReXGlue. Windows and Linux.
//
// 1. The directed tests of T-0035 (../../tests/directed.h) on the mapped space. Their expected values are
//    ReXGlue's (rex_heap_diff proves them on ReXGlue's heaps).
// 2. The random run of T-0035 (../../tests/sequence.h): the hash of its first 20000 steps must be the one
//    ReXGlue's heaps give.
// 3. Host pages: the startup state of Memory::Initialize, the views that show the same bytes, the address
//    translation, and after the random run, for every committed page of every heap, host pages that are
//    committed with the access of the page's protection.
// 4. The same again while something else lies at the first place for the guest's memory.
//
// Usage: mapped_tests [steps]   (steps of the random run, 20000 by default). Exit code 0 when every check passes.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../kernel_memory.h"
#include "../../page_changes.h"
#include "../../tests/directed.h"
#include "../../tests/sequence.h"
#include "../mapped_space.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#endif

using namespace bf::platform::memory;
using namespace bf::platform::memory::test;

namespace {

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

constexpr unsigned long long kSequenceHash = 0xBFCD1449F79C4A68ull;  // tests/memory_tests.cpp
constexpr unsigned kSequenceSteps = 20000;

#if defined(_WIN32)
constexpr bool kWindows = true;
#else
constexpr bool kWindows = false;
#endif

host::Access access_of(u32 protect)
{
    const bool writable = (protect & kProtectWrite) || (protect & kProtectWriteCombine);
    if ((protect & kProtectRead) && !writable)
        return host::Access::ReadOnly;
    if ((protect & kProtectRead) && writable)
        return host::Access::ReadWrite;
    return host::Access::NoAccess;
}

// Every host page of [begin, begin + length) committed with this access.
bool all_pages(const u8 *begin, std::uint64_t length, host::Access access)
{
    for (const host::Region &r : host::regions(begin, begin + length)) {
        if (!r.committed || r.access != access)
            return false;
    }
    return true;
}

bool first_page_committed(const u8 *at)
{
    const std::vector<host::Region> r = host::regions(at, at + 0x1000);
    return !r.empty() && r[0].committed;
}

void test_startup()
{
    std::unique_ptr<MappedGuestSpace> space = make_space();
    MappedGuestSpace &g = *space;
    u8 *v = g.virtual_base();
    eq("physical base is virtual base + 4 GB", static_cast<unsigned long long>(g.physical_base() - v), 0x100000000ull);
    eq("zero page committed, no access", all_pages(v, 0x10000, host::Access::NoAccess), 1);
    // Above it nothing was committed. On Linux every view is mapped for reads and writes from the start, as in
    // ReXGlue, so the page counts as committed there.
    eq("page 0x10000 committed only on Linux", first_page_committed(v + 0x10000), kWindows ? 0 : 1);
    eq("xex start committed for writing", all_pages(v + 0x80000000ull, 0x40000, host::Access::ReadWrite), 1);
    // The registers of the GPU and of the sound decoder, and the pages beside them.
    for (const u32 block : {0x7FC80000u, 0x7FEA0000u}) {
        eq("registers without access", all_pages(v + block, 0x10000, host::Access::NoAccess), 1);
        eq("the page before them", all_pages(v + block - 0x1000, 0x1000, host::Access::ReadWrite), 1);
        eq("the page after them", all_pages(v + block + 0x10000, 0x1000, host::Access::ReadWrite), 1);
    }
    eq("xex after the start committed only on Linux", first_page_committed(v + 0x80040000ull), kWindows ? 0 : 1);
    eq("xex constant", g.read_u32(0x8000001C), 0x2A6E3F38);
    eq("GPU writeback committed for writing", all_pages(v + 0xC0000000ull, 0x01000000, host::Access::ReadWrite), 1);
    // On Windows a commit through one view commits the pages of the file, so every view of physical memory shows
    // them committed after the commit of all physical memory below.
    eq("vC0000000 after it committed", first_page_committed(v + 0xC1000000ull), 1);
    eq("physical memory committed for writing", all_pages(g.physical_base(), 0x20000000, host::Access::ReadWrite),
       1);

    // The GPU writeback range at 0xC0000000 is physical 0: the physical view shows its bytes.
    g.write_u32(0xC0000100, 0x11223344);
    eq("vC0000000 and physical memory share bytes", g.read_u32(0xC0000100), 0x11223344);
    u8 *p = g.translate_physical(0x100);
    eq("physical view byte", p[0], 0x11);
    eq("translate_physical masks to 512 MB", static_cast<unsigned long long>(g.translate_physical(0x20000100) - p), 0);

    // The window at 0xE0000000 shows physical memory from its second page, and no address needs more than the base.
    eq("vE0000000 is at the base plus itself", static_cast<unsigned long long>(g.translate_virtual(0xE0000000) - v),
       0xE0000000ull);
    g.write_u32(0xA0001200, 0x55667788);
    eq("vE0000000 begins at the second page", g.read_u32(0xE0000200), 0x55667788);
    g.write_u32(0xFFCFF000, 0x99AABBCC);
    eq("its last page is physical 0x1FD00000", g.read_u32(0xBFD00000), 0x99AABBCC);
    g.write_u32(0xFFCFF000, 0);
    g.write_u32(0xA0001200, 0);
    // A bad address near the top (-4 and the like) meets no memory on Windows. SDK 0.10 gave it the first page of
    // physical memory.
    eq("the last page of the guest is committed only on Linux", first_page_committed(v + 0xFFFFF000ull),
       kWindows ? 0 : 1);
    const u32 addresses[] = {0x00010000, 0x40000000, 0x7F000000, 0x80000000, 0x9FFFFFFC, 0xA0000000,
                             0xC0000000, 0xE0000000, 0xE0001000, 0xFFCFF000};
    for (u32 a : addresses)
        eq("host_to_guest_virtual of translate_virtual", g.host_to_guest_virtual(g.translate_virtual(a)), a);
    eq("host_to_guest_virtual of 0xFFD00000", g.host_to_guest_virtual(g.translate_virtual(0xFFD00000)), 0xFFD00000);
}

// Row K09 (SDK 0.12): what holds the guest's memory, and on Linux the advice on its views. Linux reads the view at
// the virtual base in /proc/self/smaps: its file name and its VmFlags ("dd" out of core dumps, "hg" huge pages).
struct ViewInfo {
    std::string path;
    std::string flags;
};

ViewInfo view_info(const u8 *at)
{
    ViewInfo info;
#if defined(__linux__)
    FILE *f = std::fopen("/proc/self/smaps", "r");
    if (!f)
        return info;
    char line[1024];
    bool in = false;
    while (std::fgets(line, sizeof(line), f)) {
        unsigned long long lo = 0, hi = 0;
        char perms[5] = {};
        int name_at = 0;
        if (std::sscanf(line, "%llx-%llx %4s %*s %*s %*s%n", &lo, &hi, perms, &name_at) == 3) {
            in = lo <= reinterpret_cast<unsigned long long>(at) && reinterpret_cast<unsigned long long>(at) < hi;
            if (in) {
                std::string rest = line + name_at;
                const size_t b = rest.find_first_not_of(' ');
                info.path = b == std::string::npos ? std::string() : rest.substr(b);
                while (!info.path.empty() && (info.path.back() == '\n' || info.path.back() == ' '))
                    info.path.pop_back();
            }
            continue;
        }
        if (in && std::strncmp(line, "VmFlags:", 8) == 0) {
            info.flags = std::string(line + 8) + " ";
            break;
        }
    }
    std::fclose(f);
#else
    (void)at;
#endif
    return info;
}

bool has_flag(const ViewInfo &v, const char *flag)
{
    return v.flags.find(std::string(" ") + flag + " ") != std::string::npos;
}

void set_env(const char *name, const char *value)
{
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value)
        setenv(name, value, 1);
    else
        unsetenv(name);
#endif
}

void test_backing()
{
    auto open = [](host::Mapping &m) {
        std::string error;
        const bool ok = m.open(&error);
        if (!ok)
            std::printf("FAIL Mapping::open: %s\n", error.c_str());
        return ok;
    };
    set_env("BF_GUEST_MEMORY_SHM", nullptr);
    set_env("BF_FULL_CORE", nullptr);
    {
        host::Mapping m;
        eq("mapping opens", open(m), 1);
        if (kWindows) {
            eq("Windows: a paging file section", m.backing() == host::Mapping::Backing::section, 1);
            m.close();
            eq("closed: no backing", m.backing() == host::Mapping::Backing::none, 1);
            return;
        }
        eq("Linux: a memfd by default", m.backing() == host::Mapping::Backing::memfd, 1);
        const ViewInfo v = view_info(m.virtual_base());
        eq("the view is the memfd", v.path.rfind("/memfd:bf1943_guest_memory", 0) == 0, 1);
        eq("out of core dumps", has_flag(v, "dd"), 1);
        eq("huge pages asked for", has_flag(v, "hg"), 1);
    }
    set_env("BF_FULL_CORE", "1");
    {
        host::Mapping m;
        eq("BF_FULL_CORE=1 opens", open(m), 1);
        const ViewInfo v = view_info(m.virtual_base());
        eq("BF_FULL_CORE=1: in core dumps", has_flag(v, "dd"), 0);
        eq("BF_FULL_CORE=1: huge pages still asked for", has_flag(v, "hg"), 1);
    }
    set_env("BF_FULL_CORE", nullptr);
    set_env("BF_GUEST_MEMORY_SHM", "1");
    {
        host::Mapping m;
        eq("BF_GUEST_MEMORY_SHM=1 opens", open(m), 1);
        eq("BF_GUEST_MEMORY_SHM=1: /dev/shm", m.backing() == host::Mapping::Backing::shm, 1);
        const ViewInfo v = view_info(m.virtual_base());
        eq("the view is the shared memory object", v.path.rfind("/dev/shm/bf1943_guest_memory_", 0) == 0, 1);
        eq("its name is gone", v.path.find("(deleted)") != std::string::npos, 1);
        eq("BF_GUEST_MEMORY_SHM=1: out of core dumps", has_flag(v, "dd"), 1);
    }
    set_env("BF_GUEST_MEMORY_SHM", nullptr);
    host::Mapping::refuse_memfd_for_tests(true);
    {
        host::Mapping m;
        eq("no memfd: opens", open(m), 1);
        eq("no memfd: /dev/shm", m.backing() == host::Mapping::Backing::shm, 1);
    }
    {
        host::Mapping m;
        eq("the refusal holds for one open", open(m), 1);
        eq("then a memfd again", m.backing() == host::Mapping::Backing::memfd, 1);
    }
}

void test_physical_alias()
{
    std::unique_ptr<MappedGuestSpace> space = make_space();
    MappedGuestSpace &g = *space;
    // A 4 KB physical block: its bytes through the guest address and through physical memory.
    const u32 e = mm_allocate_physical_memory_ex(g, 0, 0x2000, kPageReadWrite, 0, 0xFFFFFFFF, 0x1000);
    eq("physical block in vE0000000", e >= 0xE0000000 && e < 0xFFD00000, 1);
    const u32 physical = mm_get_physical_address(g, e);
    eq("its physical address", physical, e - 0xE0000000 + 0x1000);
    eq("committed for writing in its view", all_pages(g.translate_virtual(e), 0x2000, host::Access::ReadWrite), 1);
    g.write_u32(e + 0x10, 0xCAFEF00D);
    const u8 *raw = g.translate_physical(physical + 0x10);
    eq("physical view shows the bytes", (u32(raw[0]) << 24) | (u32(raw[1]) << 16) | (u32(raw[2]) << 8) | raw[3],
       0xCAFEF00D);
    // A read only block: the host pages of its view follow. The view of all physical memory stays open, for the host.
    const u32 ro = mm_allocate_physical_memory_ex(g, 0, 0x10000, kPageReadOnly | kMemLargePages, 0, 0xFFFFFFFF, 0);
    eq("read only block in vA0000000", ro >= 0xA0000000 && ro < 0xC0000000, 1);
    eq("read only in its view", all_pages(g.translate_virtual(ro), 0x10000, host::Access::ReadOnly), 1);
    const u8 *ro_raw = g.translate_physical(mm_get_physical_address(g, ro));
    eq("open in physical memory", all_pages(ro_raw, 0x10000, host::Access::ReadWrite), 1);
    g.lookup_heap(ro)->protect(ro, 0x10000, kProtectNoAccess);
    eq("closed in its view", all_pages(g.translate_virtual(ro), 0x10000, host::Access::NoAccess), 1);
    eq("still open in physical memory", all_pages(ro_raw, 0x10000, host::Access::ReadWrite), 1);
    g.lookup_heap(ro)->protect(ro, 0x10000, kProtectRead);
    mm_free_physical_memory(g, 0, ro);
    // Released pages keep their host state (protect_on_release is off).
    eq("released block keeps its host pages", all_pages(g.translate_virtual(ro), 0x10000, host::Access::ReadOnly), 1);
}

void test_virtual_protect()
{
    std::unique_ptr<MappedGuestSpace> space = make_space();
    MappedGuestSpace &g = *space;
    Call c(g);
    u32 base = 0, size = 0;
    eq("reserve", c.alloc(0, 0x20000, kMemReserve, kPageReadWrite, &base, &size), kStatusSuccess);
    if (kWindows)
        eq("reserved only: not committed", first_page_committed(g.translate_virtual(base)), 0);
    u32 b2 = 0, s2 = 0;
    eq("commit read only", c.alloc(base, 0x3000, kMemCommit, kPageReadOnly, &b2, &s2), kStatusSuccess);
    eq("committed read only", all_pages(g.translate_virtual(base), 0x3000, host::Access::ReadOnly), 1);
    Heap *heap = g.lookup_heap(base);
    eq("protect for writing", heap->protect(base + 0x1000, 0x1000, kProtectRead | kProtectWrite), 1);
    eq("first page still read only", all_pages(g.translate_virtual(base), 0x1000, host::Access::ReadOnly), 1);
    eq("second page writable", all_pages(g.translate_virtual(base + 0x1000), 0x1000, host::Access::ReadWrite), 1);
    eq("decommit", c.free(base, 0x3000, kMemDecommit, &b2, &s2), kStatusSuccess);
    // ReXGlue does not decommit on the host.
    eq("decommitted pages keep their host state", all_pages(g.translate_virtual(base), 0x1000, host::Access::ReadOnly),
       1);
    eq("refused type: no commit and not reserve alone", heap->alloc_fixed(base, 0x1000, 0x1000, 0, kProtectRead), 0);
}

// After a run: every committed page of a heap's table has host pages committed with its access.
void check_heap_host(const char *name, MappedHeap &heap)
{
    const HostView &v = heap.view();
    u32 address = heap.heap_base();
    const std::uint64_t end = std::uint64_t(heap.heap_base()) + heap.heap_size();
    u32 committed_regions = 0;
    bool ok = true;
    while (address < end) {
        RegionInfo info = {};
        if (!heap.query_region_info(address, &info) || !info.region_size)
            break;
        if (info.state & kAllocCommit) {
            committed_regions++;
            const u8 *host_address = v.host(address - heap.heap_base());
            const host::Access access = v.raw_physical ? host::Access::ReadWrite : access_of(info.protect);
            if (!all_pages(host_address, info.region_size, access)) {
                std::printf("FAIL heap %s at %08X size %08X protect %u: host pages differ\n", name, address,
                            info.region_size, info.protect);
                ok = false;
            }
        }
        address += info.region_size;
    }
    eq("host pages follow the committed pages", ok, 1);
    std::printf("heap %s: %u committed regions checked\n", name, committed_regions);
}

// The count of page changes (page_changes.h): it moves with every call that changes a page, and only then.
void test_page_changes()
{
    std::unique_ptr<MappedGuestSpace> space = make_space();
    MappedGuestSpace &g = *space;
    Call c(g);
    std::uint64_t last = page_changes();
    const auto moved = [&last] {
        const std::uint64_t now = page_changes();
        const bool changed = now != last;
        last = now;
        return changed;
    };
    u32 base = 0, size = 0, b2 = 0, s2 = 0;
    c.alloc(0, 0x20000, kMemReserve, kPageReadWrite, &base, &size);
    eq("a reserve counts", moved(), 1);
    c.alloc(base, 0x4000, kMemCommit, kPageReadWrite, &b2, &s2);
    eq("a commit counts", moved(), 1);
    g.write_u32(base, 0x12345678);
    eq("the bytes are there", g.read_u32(base), 0x12345678);
    RegionInfo info = {};
    u32 protect = 0;
    Heap *heap = g.lookup_heap(base);
    heap->query_region_info(base, &info);
    heap->query_protect(base, &protect);
    eq("reads, writes and questions do not count", moved(), 0);
    heap->protect(base, 0x1000, kProtectRead);
    eq("a protection counts", moved(), 1);
    eq("a protection of uncommitted pages is refused", heap->protect(base + 0x8000, 0x1000, kProtectRead), 0);
    eq("and does not count", moved(), 0);
    c.free(base, 0x1000, kMemDecommit, &b2, &s2);
    eq("a decommit counts", moved(), 1);
    c.free(base, 0, kMemRelease, &b2, &s2);
    eq("a release counts", moved(), 1);
    eq("a release of nothing", heap->release(base + 0x1000, nullptr), 0);
    eq("does not count", moved(), 0);
    const u32 e = mm_allocate_physical_memory_ex(g, 0, 0x2000, kPageReadWrite, 0, 0xFFFFFFFF, 0x1000);
    eq("a physical block counts", moved(), 1);
    mm_free_physical_memory(g, 0, e);
    eq("and its release", moved(), 1);
    space.reset();
    eq("the end of the mapping counts", moved(), 1);
}

// The rule Reborn's guards stand on: while the count has not moved, no page has lost its read and write access. The
// random run of T-0035 with a look at pages spread over the heaps after every step.
void test_kept_answers()
{
    std::unique_ptr<MappedGuestSpace> space = make_space();
    MappedGuestSpace &g = *space;
    std::vector<u32> pages;
    for (const u32 heap : {0x00000000u, 0x40000000u, 0xA0000000u, 0xC0000000u, 0xE0000000u})
        for (u32 n = 1; n < 64; n++)
            pages.push_back(heap + n * 0x10000u);
    const auto live = [&g](u32 page) {
        Heap *heap = g.lookup_heap(page);
        RegionInfo info = {};
        return heap && heap->query_region_info(page, &info) && (info.state & kAllocCommit) &&
               access_of(info.protect) == host::Access::ReadWrite;
    };
    std::vector<bool> known(pages.size());
    std::uint64_t at = page_changes();
    Sequence seq(634);
    seq.start(g);
    unsigned kept = 0, asked = 0, wrong = 0;
    for (unsigned step = 0; step < 4000; step++) {
        seq.step(g);
        const std::uint64_t now = page_changes();
        for (std::size_t n = 0; n < pages.size(); n++) {
            const bool is = live(pages[n]);
            if (now == at && known[n]) {
                kept++;
                wrong += !is;
            } else {
                asked++;
            }
            known[n] = is;
        }
        at = now;
    }
    eq("no kept answer was wrong", wrong, 0);
    eq("some answers were kept", kept > 0, 1);
    std::printf("kept answers: %u kept over a step with no change, %u asked again, %u wrong\n", kept, asked, wrong);
}

void test_sequence(unsigned steps)
{
    std::unique_ptr<MappedGuestSpace> space = make_space();
    MappedGuestSpace &g = *space;
    Sequence seq(1943);
    seq.start(g);
    std::uint64_t h = kHashStart;
    for (unsigned i = 0; i < steps; i++)
        h = hash_record(h, seq.step(g));
    std::printf("random run: %u steps, hash %016llX\n", steps, static_cast<unsigned long long>(h));
    if (steps == kSequenceSteps)
        eq("random run hash equals ReXGlue's", h, kSequenceHash);
    const u32 bases[] = {0x00000000, 0x40000000, 0x80000000, 0x90000000, 0xA0000000, 0xC0000000, 0xE0000000};
    const char *names[] = {"v00000000", "v40000000", "v80000000", "v90000000", "vA0000000", "vC0000000",
                           "vE0000000"};
    for (int i = 0; i < 7; i++)
        check_heap_host(names[i], *static_cast<MappedHeap *>(g.lookup_heap(bases[i])));
    check_heap_host("physical", g.physical_heap());
}

// Something of the program lies where the guest's memory goes first, at 4 GB. Windows chooses at random where it puts a
// thread's block or a DLL, and once in some hundred starts it is there. The next power of two with room must do, with
// the same answers at every address.
void test_first_place_taken(unsigned steps)
{
    void *const at = reinterpret_cast<void *>(static_cast<std::uintptr_t>(0x104000000ull));
#if defined(_WIN32)
    void *const block = VirtualAlloc(at, 0x10000, MEM_RESERVE, PAGE_NOACCESS);
#else
    void *block = mmap(at, 0x10000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (block == MAP_FAILED)
        block = nullptr;
#endif
    std::printf("the first place is taken %s\n", block ? "by this test" : "already");
    {
        std::unique_ptr<MappedGuestSpace> space = make_space();
        const auto base = static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(space->virtual_base()));
        std::printf("the guest's memory lies at 0x%016llX\n", base);
        eq("it is not at the first place", base > 0x100000000ull, 1);
        eq("it is at a power of two", base & (base - 1), 0);
    }
    run_directed<MappedSpace>();
    test_startup();
    test_physical_alias();
    test_sequence(steps);
#if defined(_WIN32)
    if (block)
        VirtualFree(block, 0, MEM_RELEASE);
#else
    if (block)
        munmap(block, 0x10000);
#endif
}

}  // namespace

int main(int argc, char **argv)
{
    const unsigned steps = argc > 1 ? static_cast<unsigned>(std::strtoul(argv[1], nullptr, 0)) : kSequenceSteps;
    run_directed<MappedSpace>();
    std::printf("directed tests: %d checks, %d failed\n", g_checked, g_failed);
    {
        std::unique_ptr<MappedGuestSpace> g = make_space();
        RegionInfo info = {};
        eq("physical heap top reserved", g->physical_heap().query_region_info(0x1FFF0000, &info), 1);
        eq("physical heap top state", info.state, kAllocReserve);
    }
    test_startup();
    test_backing();
    test_physical_alias();
    test_virtual_protect();
    test_page_changes();
    test_kept_answers();
    test_sequence(steps);
    test_first_place_taken(steps);
    std::printf("%d checks, %d failed\n", g_checked, g_failed);
    return g_failed ? 1 : 0;
}
