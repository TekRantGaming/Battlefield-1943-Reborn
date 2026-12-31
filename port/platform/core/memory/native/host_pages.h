// The host page work under our guest space (task T-0060): the one file mapping of the guest space, its nine
// views, and the commit and protect calls on them. Each call is the system call ReXGlue's src/core/memory_win.cpp
// and memory_posix.cpp make (Reborn v0.4.8-testing), on Windows and Linux. README.md of this folder has the layout.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf::platform::memory::host {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// The host page access, as ReXGlue's PageAccess without the two execute values (guest memory never executes).
enum class Access : u8 { NoAccess = 0, ReadOnly = 1, ReadWrite = 2 };

// The host page size (4 KB on both) and the step the size of the file is rounded to (64 KB on Windows, the page on
// Linux).
std::size_t page_size();
std::size_t allocation_granularity();

// ReXGlue's AllocFixed with kCommit on a range inside a view: VirtualAlloc with MEM_COMMIT on Windows; mprotect on
// Linux, which is where ReXGlue's mmap with MAP_FIXED_NOREPLACE ends for a range that a view already maps.
bool commit(void *address, std::size_t length, Access access);

// ReXGlue's Protect: VirtualProtect on Windows, mprotect on Linux.
bool protect(void *address, std::size_t length, Access access);

// One run of host pages with the same state, for the tests.
struct Region {
    u64 start;       // host address
    u64 end;         // one past the last byte
    bool committed;  // Windows: MEM_COMMIT. Linux: mapped.
    Access access;   // NoAccess when not committed
};

// The host page state of [begin, end), in address order, with no gaps. Windows asks VirtualQuery; Linux reads
// /proc/self/maps once. Neighbours with the same state are merged.
std::vector<Region> regions(const void *begin, const void *end);

// The guest space mapping: one file of 0x120000000 bytes (rounded up to the step, plus one step) and the nine views of
// ReXGlue's map_info table, placed at the first base 1 << n (n from 32) where all nine fit.
class Mapping {
public:
    Mapping() = default;
    Mapping(const Mapping &) = delete;
    Mapping &operator=(const Mapping &) = delete;
    ~Mapping() { close(); }

    // false with a reason when the file or the views cannot be made.
    bool open(std::string *error);
    void close();

    u8 *virtual_base() const { return base_; }
    // Guest address 0xE0000000 shows the second page of physical memory. The view begins there on both systems, so
    // every guest address is virtual_base() plus itself.
    u8 *physical_base() const { return base_ ? base_ + 0x100000000ull : nullptr; }

    static constexpr int kViewCount = 9;

    // What holds the guest's memory on Linux (row K09 of docs/move-0487.md, SDK 0.12's CreateFileMappingHandle of
    // Reborn 0.4.8.7): an anonymous memfd, or a shared memory object (/dev/shm) when BF_GUEST_MEMORY_SHM=1 or when
    // the system has no memfd. Windows: a paging file section.
    enum class Backing { none, section, memfd, shm };
    Backing backing() const { return backing_; }
    // Tests: the next open on Linux acts as if memfd_create failed, to reach the /dev/shm fallback.
    static void refuse_memfd_for_tests(bool refuse);

private:
    bool map_views(u8 *base);
    void unmap_views();

    std::intptr_t handle_ = -1;  // a HANDLE on Windows, a descriptor on Linux
    u8 *base_ = nullptr;
    u8 *views_[kViewCount] = {};
    Backing backing_ = Backing::none;
};

}  // namespace bf::platform::memory::host
