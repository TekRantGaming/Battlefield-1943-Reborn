// The guest's memory pages that are in memory (Linux), for scans of guest memory (bots.cpp, bench_explode.cpp).
//
// On Linux the guest's memory is a shared mapping (a memfd) and its views are mapped readable whole, committed or not
// (the SDK changes no host protection for heaps of 4 KB pages or more). Reading a page of it that was never touched
// makes the kernel give that page memory: the bots' level scans (kits, flags) read every readable page under 2 GB and
// so made a dedicated server hold ~2.5 GB of guest memory from its first minute (srv-0486, 1 Dec 2026: the memfd held
// 2575 MB while the title had ~170 MB committed; every 4 KB page of guest 0x00000000-0x7FFFFFFF resident). A page never
// touched holds only zeros, so no object a scan looks for: only the pages in memory (mincore) are given. ally-0486
// found the same in the squad colours' scan (squad_colors.cpp: 1.9 GB of the ROG Ally's memory).
#pragma once

#if !defined(_WIN32)
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace bf1943 {

// fn(start, end) for each run of [start, end) (guest addresses: the host's view is base + address) whose pages are in
// memory, in 64 MB pieces at most.
template <typename Fn>
void ForEachResidentRun(const uint8_t* base, uint64_t start, uint64_t end, Fn&& fn) {
  const uint64_t page = uint64_t(std::max(4096L, sysconf(_SC_PAGESIZE)));
  start = (start + page - 1) & ~(page - 1);
  #if defined(__APPLE__)
  using MincoreVec = char*;  // macOS's mincore takes char*, Linux's unsigned char*
  #else
  using MincoreVec = unsigned char*;
  #endif
  std::vector<unsigned char> resident;
  for (uint64_t chunk = start; chunk < end;) {
    const uint64_t chunk_end = std::min<uint64_t>(end, chunk + (64ull << 20));
    const size_t pages = size_t((chunk_end - chunk + page - 1) / page);
    resident.assign(pages, 0);
    if (mincore(const_cast<uint8_t*>(base) + chunk, size_t(chunk_end - chunk), reinterpret_cast<MincoreVec>(resident.data())) == 0) {
      for (size_t i = 0; i < pages;) {
        if (!(resident[i] & 1)) {
          ++i;
          continue;
        }
        size_t j = i;
        while (j < pages && (resident[j] & 1)) ++j;
        fn(chunk + uint64_t(i) * page, std::min<uint64_t>(chunk_end, chunk + uint64_t(j) * page));
        i = j;
      }
    }
    chunk = chunk_end;
  }
}

}  // namespace bf1943
#endif
