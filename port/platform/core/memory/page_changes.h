// A count of the changes that can take guest memory away (Reborn 0.4.8.12's SDK change for its decision D634,
// `rex::memory::HostPageChanges` and `NoteHostPageChange`).
//
// Reborn's guards ask before they follow a pointer of the game whether its pages are live, many times a tick. A page
// table look and a system call each time cost 12 % of an event server's game thread. With the count, a guard keeps
// "live" for a page while the count has not moved since it asked. So the count goes up after every write of a guest
// page table and after every change of the protection or the backing of host pages, once the change is made. A guard
// reads the count before it asks, so a change during its look leaves its answer marked as older than the change.
//
// Counted: allocations (a new region may be less than the old one gave), decommits, releases, protection changes, and
// the end of a mapping. Not counted: reads and writes of memory, and calls that changed nothing.
//
// Only a header, so that each program that has the heaps has the count without another source file.
#pragma once

#include <atomic>
#include <cstdint>

namespace bf::platform::memory {

namespace detail {
inline std::atomic<std::uint64_t> g_page_changes{0};
}

inline std::uint64_t page_changes()
{
    return detail::g_page_changes.load(std::memory_order_acquire);
}

inline void note_page_change()
{
    detail::g_page_changes.fetch_add(1, std::memory_order_acq_rel);
}

}  // namespace bf::platform::memory
