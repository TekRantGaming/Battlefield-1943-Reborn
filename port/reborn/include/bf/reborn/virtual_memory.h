// How often the guest's memory may have been taken away. Reborn keeps "this page is readable" while the count stands
// still (game_fixes.cpp, D634). The guest's heaps count (platform/core/memory/page_changes.h).
#pragma once

#include <cstdint>

namespace rex::memory
{

std::uint64_t HostPageChanges();
// After each decommit, release or change of protection of guest pages that no heap of the guest makes: a check begun
// before the change then holds the older count.
void NoteHostPageChange();

} // namespace rex::memory
