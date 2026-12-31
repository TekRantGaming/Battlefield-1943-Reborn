// The program's own file, read from the disk in one go at the start.
//
// The system reads a program page by page, each one when it is touched first. After a start of the PC the game meets
// such pages all through its first match, and on a hard disk each of them is a wait of about 10 ms. SDK 0.12 and
// Reborn leave it at that. Our start asks for all of them at once, in the order in which they lie on the disk: 1000
// pages here and there were 728 reads and 230 ms on a fast SSD, and the whole program in one call takes 30 to 46 ms.
// The pages wait in the free memory of the PC and the program does not grow by them. When they are there already, the
// call takes 3 ms.
#include "bf/reborn/read_ahead.h"

#include "platform/core/thread_name.h"

#include <bf/reborn/log.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace bf::reborn
{

#if defined(_WIN32)

std::size_t read_program_pages(const void *program)
{
    auto *const image =
        static_cast<std::uint8_t *>(program ? const_cast<void *>(program) : static_cast<void *>(GetModuleHandleW(nullptr)));
    const auto *const dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(image);
    const auto *const head = reinterpret_cast<const IMAGE_NT_HEADERS *>(image + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *const sections = IMAGE_FIRST_SECTION(head);
    std::vector<WIN32_MEMORY_RANGE_ENTRY> parts;
    std::size_t bytes = 0;
    for (WORD i = 0; i < head->FileHeader.NumberOfSections; ++i)
    {
        const IMAGE_SECTION_HEADER &part = sections[i];
        // What lies in the file and is used after the start. The rest of a section is empty memory.
        const std::size_t size = std::min(part.Misc.VirtualSize, part.SizeOfRawData);
        if (!size || (part.Characteristics & IMAGE_SCN_MEM_DISCARDABLE))
            continue;
        parts.push_back({image + part.VirtualAddress, size});
        bytes += size;
    }
    return !parts.empty() && PrefetchVirtualMemory(GetCurrentProcess(), parts.size(), parts.data(), 0) ? bytes : 0;
}

#else

std::size_t read_program_pages(const void *)
{
    std::size_t bytes = 0;
    dl_iterate_phdr(
        [](dl_phdr_info *info, std::size_t, void *out) {
            const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
            for (int i = 0; i < info->dlpi_phnum; ++i)
            {
                const auto &part = info->dlpi_phdr[i];
                if (part.p_type != PT_LOAD || !part.p_filesz)
                    continue;
                const std::uintptr_t begin = (info->dlpi_addr + part.p_vaddr) & ~(page - 1);
                const std::size_t size = info->dlpi_addr + part.p_vaddr + part.p_filesz - begin;
                if (!madvise(reinterpret_cast<void *>(begin), size, MADV_WILLNEED))
                    *static_cast<std::size_t *>(out) += size;
            }
            return 1; // the first one is the program, the libraries come after it
        },
        &bytes);
    return bytes;
}

#endif

void read_program_ahead()
{
    std::thread([] {
        bf::name_this_thread("BF Read ahead");
        const auto began = std::chrono::steady_clock::now();
        const std::size_t bytes = read_program_pages();
        const auto took =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
        REXLOG_INFO("The program's file: {} MB read ahead in {} ms", bytes >> 20, took);
    }).detach();
}

} // namespace bf::reborn
