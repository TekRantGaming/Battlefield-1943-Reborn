// The host page work under our guest space (task T-0060), on Windows and Linux. Every system call and its
// arguments follow ReXGlue's src/core/memory_win.cpp, memory_posix.cpp and Memory::Initialize and MapViews of
// src/system/xmemory.cpp (Reborn v0.4.8-testing), and SDK 0.12's src/base/memory_win.cpp for the views on Windows
// (Reborn 0.4.8.12). The differences are listed in README.md of this folder.
#include "host_pages.h"

#include <cstdio>
#include <cstring>

#include "../page_changes.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#else
#error "the guest space supports Windows and Linux"
#endif

namespace bf::platform::memory::host {

namespace {

// ReXGlue's map_info: the guest range of each view and the offset in the file it shows.
struct ViewInfo {
    u64 start;
    u64 end;     // last byte
    u64 offset;  // before the round down to the mapping step
};

constexpr ViewInfo kViews[Mapping::kViewCount] = {
    {0x00000000, 0x3FFFFFFF, 0x000000000ull},   // virtual 4 KB pages
    {0x40000000, 0x7EFFFFFF, 0x040000000ull},   // virtual 64 KB pages
    {0x7F000000, 0x7FFFFFFF, 0x100000000ull},   // GPU writeback, on physical memory
    {0x80000000, 0x8FFFFFFF, 0x080000000ull},   // xex 64 KB pages
    {0x90000000, 0x9FFFFFFF, 0x080000000ull},   // xex 4 KB pages, the same bytes
    {0xA0000000, 0xBFFFFFFF, 0x100000000ull},   // physical 64 KB pages
    {0xC0000000, 0xDFFFFFFF, 0x100000000ull},   // physical 16 MB pages
    {0xE0000000, 0xFFFFFFFF, 0x100001000ull},   // physical 4 KB pages, from the second page
    {0x100000000, 0x11FFFFFFF, 0x100000000ull}, // physical memory itself
};

// rex::round_up on sizes.
std::size_t round_up(std::size_t value, std::size_t multiple)
{
    if (!value)
        return multiple;
    return (value + multiple - 1) / multiple * multiple;
}

std::size_t mapping_size()
{
    const std::size_t step = allocation_granularity();
    return round_up(static_cast<std::size_t>(0x120000000ull) + step, step);
}

#if defined(_WIN32)

DWORD win32_protect(Access access)
{
    switch (access) {
    case Access::ReadOnly:
        return PAGE_READONLY;
    case Access::ReadWrite:
        return PAGE_READWRITE;
    case Access::NoAccess:
    default:
        return PAGE_NOACCESS;
    }
}

// ReXGlue's ToXeniaProtectFlags without the execute values: anything else is no access.
Access from_win32(DWORD protect)
{
    protect &= ~static_cast<DWORD>(PAGE_GUARD);
    if (protect == PAGE_READONLY)
        return Access::ReadOnly;
    if (protect == PAGE_READWRITE)
        return Access::ReadWrite;
    return Access::NoAccess;
}

// Placeholders: a reserved range that a view takes the place of. Such a view may begin at any page of the file, where
// MapViewOfFileEx needs a multiple of 64 KB, so the guest's window at 0xE0000000 begins at the second page of physical
// memory as on the console, and no code has to add that page to an address. Windows 10 1803 brought the two calls.
// The import libraries of the desktop SDK do not have them, so they come from kernelbase.dll by name, as SDK 0.12 does.
constexpr DWORD kReservePlaceholder = 0x00040000;  // MEM_RESERVE_PLACEHOLDER
constexpr DWORD kReplacePlaceholder = 0x00004000;  // MEM_REPLACE_PLACEHOLDER

using AllocCall = void *(WINAPI *)(HANDLE, void *, SIZE_T, ULONG, ULONG, void *, ULONG);
using MapCall = void *(WINAPI *)(HANDLE, HANDLE, void *, ULONG64, SIZE_T, ULONG, ULONG, void *, ULONG);

struct PlaceholderCalls {
    AllocCall alloc = nullptr;
    MapCall map = nullptr;
};

const PlaceholderCalls &placeholder_calls()
{
    static const PlaceholderCalls calls = [] {
        PlaceholderCalls found;
        if (HMODULE base = GetModuleHandleW(L"kernelbase.dll")) {
            found.alloc = reinterpret_cast<AllocCall>(reinterpret_cast<void *>(GetProcAddress(base, "VirtualAlloc2")));
            found.map = reinterpret_cast<MapCall>(reinterpret_cast<void *>(GetProcAddress(base, "MapViewOfFile3")));
        }
        if (!found.alloc || !found.map)
            found = {};
        return found;
    }();
    return calls;
}

#else

int posix_protect(Access access)
{
    switch (access) {
    case Access::ReadOnly:
        return PROT_READ;
    case Access::ReadWrite:
        return PROT_READ | PROT_WRITE;
    case Access::NoAccess:
    default:
        return PROT_NONE;
    }
}

#endif

}  // namespace

#if defined(_WIN32)

std::size_t page_size()
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwPageSize;
}

std::size_t allocation_granularity()
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwAllocationGranularity;
}

bool commit(void *address, std::size_t length, Access access)
{
    return VirtualAlloc(address, length, MEM_COMMIT, win32_protect(access)) != nullptr;
}

bool protect(void *address, std::size_t length, Access access)
{
    DWORD old_protect = 0;
    const bool done = VirtualProtect(address, length, win32_protect(access), &old_protect) != 0;
    note_page_change();  // a refused change too, as SDK 0.12 counts it: part of the range may have changed
    return done;
}

std::vector<Region> regions(const void *begin, const void *end)
{
    std::vector<Region> out;
    const u64 stop = reinterpret_cast<u64>(end);
    u64 at = reinterpret_cast<u64>(begin);
    while (at < stop) {
        MEMORY_BASIC_INFORMATION info;
        std::memset(&info, 0, sizeof(info));
        if (!VirtualQuery(reinterpret_cast<const void *>(at), &info, sizeof(info)))
            break;
        u64 next = reinterpret_cast<u64>(info.BaseAddress) + info.RegionSize;
        if (next > stop)
            next = stop;
        const bool committed = info.State == MEM_COMMIT;
        const Access access = committed ? from_win32(info.Protect) : Access::NoAccess;
        if (!out.empty() && out.back().end == at && out.back().committed == committed && out.back().access == access)
            out.back().end = next;
        else
            out.push_back(Region{at, next, committed, access});
        at = next;
    }
    return out;
}

bool Mapping::open(std::string *error)
{
    close();
    if (!placeholder_calls().map) {
        if (error)
            *error = "the guest space needs VirtualAlloc2 and MapViewOfFile3, which Windows 10 has since version 1803";
        return false;
    }
    const std::size_t size = mapping_size();
    // Paging file backed and reserved only, as ReXGlue's CreateFileMappingHandle with commit false. ReXGlue gives
    // the mapping a name in the Local namespace; nothing opens it by name, so ours has none.
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE,
                                  static_cast<DWORD>(static_cast<u64>(size) >> 32), static_cast<DWORD>(size),
                                  nullptr);
    if (!h) {
        if (error)
            *error = "CreateFileMappingW of the guest space failed, error " + std::to_string(GetLastError());
        return false;
    }
    handle_ = reinterpret_cast<std::intptr_t>(h);
    backing_ = Backing::section;
    for (int n = 32; n < 64; n++) {
        u8 *base = reinterpret_cast<u8 *>(1ull << n);
        if (map_views(base)) {
            base_ = base;
            return true;
        }
    }
    if (error)
        *error = "no free host range holds the nine views of the guest space";
    close();
    return false;
}

bool Mapping::map_views(u8 *base)
{
    const PlaceholderCalls &calls = placeholder_calls();
    const HANDLE process = GetCurrentProcess();
    for (int n = 0; n < kViewCount; n++) {
        const std::size_t length = static_cast<std::size_t>(kViews[n].end - kViews[n].start + 1);
        void *place = calls.alloc(process, base + kViews[n].start, length, MEM_RESERVE | kReservePlaceholder,
                                  PAGE_NOACCESS, nullptr, 0);
        void *view = nullptr;
        if (place) {
            view = calls.map(reinterpret_cast<HANDLE>(handle_), process, place, kViews[n].offset, length,
                             kReplacePlaceholder, PAGE_READWRITE, nullptr, 0);
            if (!view)
                VirtualFree(place, 0, MEM_RELEASE);
        }
        if (!view) {
            unmap_views();
            return false;
        }
        views_[n] = static_cast<u8 *>(view);
    }
    return true;
}

void Mapping::unmap_views()
{
    for (u8 *&view : views_) {
        if (view)
            UnmapViewOfFile(view);
        view = nullptr;
    }
    note_page_change();
}

void Mapping::close()
{
    unmap_views();
    if (handle_ != -1 && handle_ != 0)
        CloseHandle(reinterpret_cast<HANDLE>(handle_));
    handle_ = -1;
    base_ = nullptr;
    backing_ = Backing::none;
}

void Mapping::refuse_memfd_for_tests(bool) {}

#else  // Linux

std::size_t page_size()
{
    return static_cast<std::size_t>(getpagesize());
}

std::size_t allocation_granularity()
{
    return page_size();
}

bool commit(void *address, std::size_t length, Access access)
{
    return mprotect(address, length, posix_protect(access)) == 0;
}

bool protect(void *address, std::size_t length, Access access)
{
    const bool done = mprotect(address, length, posix_protect(access)) == 0;
    note_page_change();  // a refused change too, as SDK 0.12 counts it: part of the range may have changed
    return done;
}

std::vector<Region> regions(const void *begin, const void *end)
{
    std::vector<Region> out;
    const u64 first = reinterpret_cast<u64>(begin);
    const u64 stop = reinterpret_cast<u64>(end);
    u64 at = first;
    auto add = [&out](u64 start, u64 finish, bool committed, Access access) {
        if (start >= finish)
            return;
        if (!out.empty() && out.back().end == start && out.back().committed == committed &&
            out.back().access == access)
            out.back().end = finish;
        else
            out.push_back(Region{start, finish, committed, access});
    };
    if (FILE *maps = std::fopen("/proc/self/maps", "r")) {
        char line[512];
        while (std::fgets(line, sizeof(line), maps)) {
            unsigned long long lo = 0, hi = 0;
            char perms[5] = {};
            if (std::sscanf(line, "%llx-%llx %4s", &lo, &hi, perms) != 3)
                continue;
            if (hi <= at || lo >= stop)
                continue;
            if (lo > at)
                add(at, lo < stop ? lo : stop, false, Access::NoAccess);
            const u64 s = lo > at ? lo : at;
            const u64 e = hi < stop ? hi : stop;
            Access access = Access::NoAccess;
            if (perms[0] == 'r')
                access = perms[1] == 'w' ? Access::ReadWrite : Access::ReadOnly;
            add(s, e, true, access);
            at = e;
            if (at >= stop)
                break;
        }
        std::fclose(maps);
    }
    add(at, stop, false, Access::NoAccess);
    return out;
}

namespace {

std::atomic<bool> g_refuse_memfd{false};

bool env_is_1(const char *name)
{
    const char *v = std::getenv(name);
    return v && *v == '1';
}

}  // namespace

void Mapping::refuse_memfd_for_tests(bool refuse)
{
    g_refuse_memfd.store(refuse);
}

bool Mapping::open(std::string *error)
{
    close();
    // SDK 0.12 (Reborn 0.4.8.1's Linux server change, row K09): an anonymous memfd, bounded by memory and swap only.
    // /dev/shm is a tmpfs of half the RAM by default, and once full the next touched page is a SIGBUS. With
    // BF_GUEST_MEMORY_SHM=1, or when memfd_create fails (a kernel before 3.17, a sandbox), a shared memory object, as
    // ReXGlue 0.10 made it. Its name goes at once, so a crash leaves nothing behind; nothing opens it by name.
    const std::size_t size = mapping_size();
    int fd = -1;
    if (!env_is_1("BF_GUEST_MEMORY_SHM")) {
        fd = g_refuse_memfd.exchange(false) ? -1 : static_cast<int>(memfd_create("bf1943_guest_memory", MFD_CLOEXEC));
        if (fd >= 0) {
            if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
                // SDK 0.12 gives up here too: no fallback after a memfd that was made.
                if (error)
                    *error = "ftruncate of the guest space failed, errno " + std::to_string(errno);
                ::close(fd);
                return false;
            }
            backing_ = Backing::memfd;
        }
    }
    if (fd < 0) {
        const std::string name = "/bf1943_guest_memory_" + std::to_string(static_cast<long>(getpid()));
        fd = shm_open(name.c_str(), O_RDWR | O_CREAT | O_EXCL, 0777);
        if (fd < 0) {
            if (error)
                *error = "memfd_create and shm_open of the guest space failed, errno " + std::to_string(errno);
            return false;
        }
        shm_unlink(name.c_str());
        if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
            if (error)
                *error = "ftruncate of the guest space failed, errno " + std::to_string(errno);
            ::close(fd);
            return false;
        }
        backing_ = Backing::shm;
    }
    handle_ = fd;
    for (int n = 32; n < 64; n++) {
        u8 *base = reinterpret_cast<u8 *>(1ull << n);
        if (map_views(base)) {
            base_ = base;
            return true;
        }
    }
    if (error)
        *error = "no free host range holds the nine views of the guest space";
    close();
    return false;
}

bool Mapping::map_views(u8 *base)
{
    const bool full_core = env_is_1("BF_FULL_CORE");
    for (int n = 0; n < kViewCount; n++) {
        const u64 offset = kViews[n].offset;
        const std::size_t length = static_cast<std::size_t>(kViews[n].end - kViews[n].start + 1);
        void *want = base + kViews[n].start;
        // ReXGlue maps with MAP_FIXED, which would replace whatever the host has there. MAP_FIXED_NOREPLACE fails
        // instead, and the next base is tried. An older kernel takes the flag as a hint: the address is checked.
        void *view = mmap(want, length, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED_NOREPLACE,
                          static_cast<int>(handle_), static_cast<off_t>(offset));
        if (view == MAP_FAILED) {
            unmap_views();
            return false;
        }
        if (view != want) {
            munmap(view, length);
            unmap_views();
            return false;
        }
        views_[n] = static_cast<u8 *>(view);
        // SDK 0.12's MapFileView: huge pages where the system allows them for shared memory (shmem_enabled
        // "advise"; nothing changes at the kernel's default "never"), and the guest left out of core dumps unless
        // BF_FULL_CORE=1. Both results are ignored, as there.
#if defined(MADV_HUGEPAGE)
        (void)madvise(view, length, MADV_HUGEPAGE);
#endif
#if defined(MADV_DONTDUMP)
        if (!full_core)
            (void)madvise(view, length, MADV_DONTDUMP);
#endif
    }
    return true;
}

void Mapping::unmap_views()
{
    for (int n = 0; n < kViewCount; n++) {
        if (views_[n])
            munmap(views_[n], static_cast<std::size_t>(kViews[n].end - kViews[n].start + 1));
        views_[n] = nullptr;
    }
    note_page_change();
}

void Mapping::close()
{
    unmap_views();
    if (handle_ >= 0)
        ::close(static_cast<int>(handle_));
    handle_ = -1;
    base_ = nullptr;
    backing_ = Backing::none;
}

#endif

}  // namespace bf::platform::memory::host
