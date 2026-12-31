// A slow disk for a measurement, in the developers' build alone. BF_DEV_SLOW_DISK=<ms for a seek>,<MB a second>, for a
// hard disk "12,90". Nothing of the PC changes: a read of this program waits as long as that disk would need for it.
//
// - The disk reads whole pieces of 128 KB, as Windows brings them for a program that asks for 4 KB at a time (measured on
//   24 December 2026), and as far as the file goes. A call for more gets its pieces in one go. What was read once lies in
//   the PC's memory from then on and costs nothing more, whoever read it before the program began.
// - It seeks when a piece does not lie right behind the last one. Opening a file takes a look into the disk's table of
//   files, 32 of them at once: a seek for the first of a folder's files, and none for its neighbours.
// - What the program writes lies in the PC's memory at first, so no write waits. Once a second it goes to the disk, a
//   megabyte at a time, each in its turn with the reads: one arm for both, which goes there and back again. A copy of a
//   file is such a write too. Who asks that a file is on the disk (FlushFileBuffers) waits for its part of that, and for
//   the disk's journal: a seek there and one back, also when the file is there already.
// - Not in it: the program's own pages and libraries, and what the graphics driver reads and writes itself.
//
// BF_DEV_DISK_LOG=<file> writes down what the disk had to read: ms since the program's start, the thread, the bytes,
// how long the thread waited, the file, the place in it and the bytes that the call asked for (for a piece that goes to
// the disk no bytes are read, and the last number is its size). At the end what was read again. With the log alone nothing waits.
//
// It works through the import tables of the program, the C library and SDL, so that streams and fopen are in it too.
#if defined(BF_REBORN_LAYER) && defined(BF_DEV_TOOLS) && defined(_WIN32)

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using Clock = std::chrono::steady_clock;
using Id = std::pair<std::uint64_t, std::uint64_t>;

constexpr std::uint64_t kPiece = 128 * 1024;
constexpr std::uint64_t kNumberOfFile = 0xFFFFFFFFFFFF; // the rest of NTFS' index says how often the number was given

struct File
{
    std::string path;
    std::vector<bool> read;  // each piece
    std::uint64_t again = 0; // bytes
    std::uint32_t calls = 0;
};

struct Disk
{
    std::mutex mutex;
    std::map<Id, File> files;
    std::set<Id> table; // what was read of the table of files
    double seek_ms = 0.0, bytes_a_ms = 0.0;
    Clock::time_point free_at = Clock::now(), begun = free_at;
    Id last_file{};
    std::uint64_t last_piece = 0;
    std::map<Id, std::uint64_t> written; // bytes that are not on the disk yet
    std::FILE *log = nullptr;
};

Disk *g_disk = nullptr; // it stays to the end of the process
// Windows' own, asked for by name: a plain `= ReadFile` is read from the import table at each call once the compiler has
// seen that nobody else writes to it, and the table leads here.
decltype(&ReadFile) g_read = nullptr;
decltype(&CreateFileW) g_open = nullptr;
decltype(&WriteFile) g_write = nullptr;
decltype(&CopyFileW) g_copy = nullptr;
decltype(&FlushFileBuffers) g_flush = nullptr;
thread_local bool t_ours = false;

// The file behind a handle, null for a pipe or the console. Under the mutex.
File *file_of(HANDLE handle, Id &id)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return nullptr;
    id = {info.dwVolumeSerialNumber, std::uint64_t(info.nFileIndexHigh) << 32 | info.nFileIndexLow};
    const auto [at, fresh] = g_disk->files.try_emplace(id);
    if (fresh)
    {
        wchar_t path[1024];
        const DWORD size = GetFinalPathNameByHandleW(handle, path, DWORD(std::size(path)), 0);
        char narrow[2048];
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, path, int(size < std::size(path) ? size : 0), narrow,
                                              int(sizeof(narrow)), nullptr, nullptr);
        at->second.path.assign(narrow, size_t(std::max(0, bytes)));
    }
    return &at->second;
}

// The disk is busy for so long. Returns when it is done. Under the mutex, which is open meanwhile.
double wait_for_disk(std::unique_lock<std::mutex> &hold, double ms)
{
    const Clock::time_point now = Clock::now();
    if (g_disk->bytes_a_ms <= 0.0)
        return 0.0;
    g_disk->free_at = std::max(g_disk->free_at, now) +
                      std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(ms));
    const Clock::time_point until = g_disk->free_at;
    hold.unlock();
    std::this_thread::sleep_until(until);
    hold.lock();
    return std::chrono::duration<double, std::milli>(Clock::now() - now).count();
}

void tell(double waited, std::uint64_t bytes, const File &file, std::uint64_t place, std::uint64_t asked = 0)
{
    static Clock::time_point written = Clock::now();
    if (g_disk->log && Clock::now() - written > std::chrono::seconds(2)) // a program that is ended leaves what it wrote
        std::fflush(g_disk->log), written = Clock::now();
    if (g_disk->log)
        std::fprintf(g_disk->log, "%.1f\t%lu\t%llu\t%.1f\t%s\t%llu\t%llu\n",
                     std::chrono::duration<double, std::milli>(Clock::now() - g_disk->begun).count(),
                     GetCurrentThreadId(), static_cast<unsigned long long>(bytes), waited, file.path.c_str(),
                     static_cast<unsigned long long>(place), static_cast<unsigned long long>(asked));
}

void before_read(HANDLE handle, std::uint64_t place, std::uint64_t bytes)
{
    std::unique_lock<std::mutex> hold(g_disk->mutex);
    Id id;
    File *const file = file_of(handle, id);
    LARGE_INTEGER size{};
    if (!file || !bytes || !GetFileSizeEx(handle, &size) || place >= std::uint64_t(size.QuadPart))
        return;
    bytes = std::min(bytes, std::uint64_t(size.QuadPart) - place);
    ++file->calls;
    const std::uint64_t first = place / kPiece, end = (place + bytes + kPiece - 1) / kPiece;
    if (file->read.size() < end)
        file->read.resize(size_t(end));
    double ms = 0.0;
    std::uint64_t took = 0;
    for (std::uint64_t piece = first; piece < end; ++piece)
    {
        if (file->read[size_t(piece)])
            continue;
        file->read[size_t(piece)] = true;
        const std::uint64_t there = std::min(kPiece, std::uint64_t(size.QuadPart) - piece * kPiece);
        took += there;
        if (g_disk->last_file != id || g_disk->last_piece + 1 != piece)
            ms += g_disk->seek_ms;
        ms += g_disk->bytes_a_ms > 0.0 ? double(there) / g_disk->bytes_a_ms : 0.0;
        g_disk->last_file = id, g_disk->last_piece = piece;
    }
    if (!took)
    {
        file->again += bytes;
        return;
    }
    tell(wait_for_disk(hold, ms), took, *file, place, bytes);
}

BOOL WINAPI slow_read(HANDLE handle, void *buffer, DWORD bytes, DWORD *got, OVERLAPPED *at)
{
    if (!t_ours)
    {
        t_ours = true;
        const DWORD error = GetLastError();
        LARGE_INTEGER place{}, none{};
        if (at)
            place.LowPart = at->Offset, place.HighPart = LONG(at->OffsetHigh);
        if (at || (GetFileType(handle) == FILE_TYPE_DISK && SetFilePointerEx(handle, none, &place, FILE_CURRENT)))
            before_read(handle, std::uint64_t(place.QuadPart), bytes);
        SetLastError(error);
        t_ours = false;
    }
    return g_read(handle, buffer, bytes, got, at);
}

BOOL WINAPI slow_write(HANDLE handle, const void *buffer, DWORD bytes, DWORD *put, OVERLAPPED *at)
{
    if (!t_ours && bytes)
    {
        t_ours = true;
        const DWORD error = GetLastError();
        {
            const std::lock_guard<std::mutex> hold(g_disk->mutex);
            Id id;
            if (file_of(handle, id))
                g_disk->written[id] += bytes;
        }
        SetLastError(error);
        t_ours = false;
    }
    return g_write(handle, buffer, bytes, put, at);
}

// What was written goes to the disk.
void write_back()
{
    constexpr std::uint64_t kOnce = 1 << 20;
    t_ours = true;
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        std::unique_lock<std::mutex> hold(g_disk->mutex);
        while (!g_disk->written.empty())
        {
            const auto first = g_disk->written.begin();
            const Id id = first->first;
            const std::uint64_t bytes = std::min(first->second, kOnce);
            if (!(first->second -= bytes))
                g_disk->written.erase(first);
            const double ms = (g_disk->last_file != id ? g_disk->seek_ms : 0.0) + double(bytes) / g_disk->bytes_a_ms;
            g_disk->last_file = id, g_disk->last_piece = ~std::uint64_t(1); // no read of the file goes on from here
            tell(wait_for_disk(hold, ms), 0, g_disk->files[id], 0, bytes);
        }
    }
}

BOOL WINAPI slow_copy(const wchar_t *from, const wchar_t *to, BOOL no_other)
{
    const bool ours = std::exchange(t_ours, true);
    const BOOL good = g_copy(from, to, no_other);
    const DWORD error = GetLastError();
    HANDLE handle = INVALID_HANDLE_VALUE;
    if (good && !ours)
        handle = g_open(to, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, 0, nullptr);
    if (handle != INVALID_HANDLE_VALUE)
    {
        const std::lock_guard<std::mutex> hold(g_disk->mutex);
        Id id;
        LARGE_INTEGER size{};
        if (file_of(handle, id) && GetFileSizeEx(handle, &size) && size.QuadPart)
            g_disk->written[id] += std::uint64_t(size.QuadPart);
        CloseHandle(handle);
    }
    SetLastError(error);
    t_ours = ours;
    return good;
}

BOOL WINAPI slow_flush(HANDLE handle)
{
    if (!t_ours)
    {
        t_ours = true;
        std::unique_lock<std::mutex> hold(g_disk->mutex);
        Id id;
        if (File *const file = file_of(handle, id))
        {
            std::uint64_t bytes = 0;
            if (const auto at = g_disk->written.find(id); at != g_disk->written.end())
                bytes = at->second, g_disk->written.erase(at);
            g_disk->last_file = {};
            tell(wait_for_disk(hold, 2 * g_disk->seek_ms + double(bytes) / g_disk->bytes_a_ms), 0, *file, 0, bytes);
        }
        t_ours = false;
    }
    return g_flush(handle);
}

HANDLE WINAPI slow_open(const wchar_t *name, DWORD rights, DWORD share, SECURITY_ATTRIBUTES *security, DWORD how,
                        DWORD flags, HANDLE like)
{
    const HANDLE handle = g_open(name, rights, share, security, how, flags, like);
    if (!t_ours && handle != INVALID_HANDLE_VALUE && (rights & (GENERIC_READ | FILE_READ_DATA)))
    {
        t_ours = true;
        const DWORD error = GetLastError();
        std::unique_lock<std::mutex> hold(g_disk->mutex);
        Id id;
        if (File *const file = file_of(handle, id);
            file && g_disk->table.insert({id.first, (id.second & kNumberOfFile) / 32}).second)
        {
            g_disk->last_file = {};
            tell(wait_for_disk(hold, g_disk->seek_ms), 0, *file, 0);
        }
        SetLastError(error);
        t_ours = false;
    }
    return handle;
}

// Every import of that name in a module calls `to` from now on.
void turn(HMODULE module, const char *name, void *to)
{
    if (!module)
        return;
    auto *const base = reinterpret_cast<std::uint8_t *>(module);
    const auto *const dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *const nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY &where = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!where.VirtualAddress)
        return;
    for (auto *from = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + where.VirtualAddress); from->Name;
         ++from)
    {
        if (!from->OriginalFirstThunk)
            continue;
        const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA *>(base + from->OriginalFirstThunk);
        auto *calls = reinterpret_cast<IMAGE_THUNK_DATA *>(base + from->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++calls)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) ||
                std::strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData)->Name,
                            name) != 0)
                continue;
            DWORD before = 0;
            if (!VirtualProtect(calls, sizeof(*calls), PAGE_READWRITE, &before))
                continue;
            calls->u1.Function = reinterpret_cast<ULONG_PTR>(to);
            VirtualProtect(calls, sizeof(*calls), before, &before);
        }
    }
}

void finish()
{
    t_ours = true;
    std::lock_guard<std::mutex> hold(g_disk->mutex);
    if (!g_disk->log)
        return;
    for (const auto &[id, file] : g_disk->files)
        std::fprintf(g_disk->log, "again\t%u\t%llu\t%s\n", file.calls, static_cast<unsigned long long>(file.again),
                     file.path.c_str());
    std::fclose(g_disk->log);
    g_disk->log = nullptr;
}

struct Install
{
    Install()
    {
        const char *const how = std::getenv("BF_DEV_SLOW_DISK"), *const log = std::getenv("BF_DEV_DISK_LOG");
        if (!how && !log)
            return;
        g_disk = new Disk;
        char *rest = nullptr;
        if (how)
            g_disk->seek_ms = std::strtod(how, &rest);
        if (rest && *rest == ',')
            g_disk->bytes_a_ms = std::strtod(rest + 1, nullptr) * 1e6 / 1000.0;
        if (log)
            g_disk->log = std::fopen(log, "w");
        if (g_disk->log)
        {
            std::setvbuf(g_disk->log, nullptr, _IOFBF, 1 << 16);
            std::atexit(finish);
            SYSTEMTIME now;
            GetSystemTime(&now); // as the program's own log has it
            std::fprintf(g_disk->log, "began\t%02u:%02u:%02u.%03u\n", now.wHour, now.wMinute, now.wSecond,
                         now.wMilliseconds);
        }
        const HMODULE system = GetModuleHandleW(L"kernel32.dll");
        g_read = reinterpret_cast<decltype(g_read)>(reinterpret_cast<void *>(GetProcAddress(system, "ReadFile")));
        g_open = reinterpret_cast<decltype(g_open)>(reinterpret_cast<void *>(GetProcAddress(system, "CreateFileW")));
        g_write = reinterpret_cast<decltype(g_write)>(reinterpret_cast<void *>(GetProcAddress(system, "WriteFile")));
        g_copy = reinterpret_cast<decltype(g_copy)>(reinterpret_cast<void *>(GetProcAddress(system, "CopyFileW")));
        g_flush = reinterpret_cast<decltype(g_flush)>(reinterpret_cast<void *>(GetProcAddress(system, "FlushFileBuffers")));
        for (const HMODULE module :
             {GetModuleHandleW(nullptr), GetModuleHandleW(L"ucrtbase.dll"), GetModuleHandleW(L"SDL3.dll")})
        {
            turn(module, "ReadFile", reinterpret_cast<void *>(slow_read));
            turn(module, "CreateFileW", reinterpret_cast<void *>(slow_open));
            if (g_disk->bytes_a_ms <= 0.0)
                continue;
            turn(module, "WriteFile", reinterpret_cast<void *>(slow_write));
            turn(module, "CopyFileW", reinterpret_cast<void *>(slow_copy));
            turn(module, "FlushFileBuffers", reinterpret_cast<void *>(slow_flush));
        }
        if (g_disk->bytes_a_ms > 0.0)
            std::thread(write_back).detach();
    }
};
const Install g_install;

} // namespace

#endif
