// Who writes the memory that a draw reads, when nobody told us of it: BF_RENDER_CHECK=2 (bind_render_log.cpp).
//
// Our renderer reads a block of the game's memory again when somebody says that it changed (docs/app-render.md). A
// writer that says nothing leaves old vertices or an old texture on the card. The check finds the block. This finds the
// writer: the block's pages are made read only in the views the game writes through, so the first write to each page in
// a frame ends here. The page is opened, the write goes on, and the calls that led to it are kept for the log.
//
// It costs a fault for each page and frame, so it is for a search, never for play. Windows only.
#include "bind_render_writers.h"

#if defined(_WIN32)

#include <atomic>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include <windows.h>

#include <bf/app/app_host.h>
#include <bf/runtime/log.h>

#include "bind_render_stack.h"
#include "bind_render_watch.h"

namespace bf::app::render
{
namespace
{

using u32 = std::uint32_t;
using u64 = std::uint64_t;
using u8 = std::uint8_t;

constexpr u32 kPage = 4096, kMemory = 512u << 20;
constexpr int kRanges = 64, kNotes = 512, kDepth = 28;
constexpr std::size_t kWriters = 60; // told in one run
constexpr u64 kFramesApart = 4;      // between two looks at the same block

struct Range
{
    u32 begin, end; // whole pages
};
struct Note
{
    std::atomic<bool> full{false};
    u32 address = 0;
    DWORD thread = 0;
    int count = 0;
    DWORD64 stack[kDepth] = {};
};

Range g_ranges[kRanges];
std::atomic<int> g_count{0};
Note g_notes[kNotes];
std::atomic<u32> g_noted{0};
u8 *g_base = nullptr;

// The views that show the card's memory: the game's three, and the one of the memory itself.
struct View
{
    u64 at;       // from the base
    u32 physical; // what it shows first
};
constexpr View kViews[] = {{0xA0000000ull, 0}, {0xC0000000ull, 0}, {0xE0000000ull, 0x1000}};

void protect(const Range &range, DWORD access)
{
    for (const View &view : kViews)
    {
        const u32 begin = range.begin < view.physical ? view.physical : range.begin;
        DWORD before = 0;
        if (begin < range.end)
            VirtualProtect(g_base + view.at + (begin - view.physical), range.end - begin, access, &before);
    }
}

LONG CALLBACK on_fault(EXCEPTION_POINTERS *info)
{
    const EXCEPTION_RECORD &record = *info->ExceptionRecord;
    if (record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || record.NumberParameters < 2 ||
        record.ExceptionInformation[0] != 1)
        return EXCEPTION_CONTINUE_SEARCH;
    const u64 at = record.ExceptionInformation[1] - reinterpret_cast<u64>(g_base);
    for (const View &view : kViews)
    {
        if (at < view.at || at - view.at >= kMemory - view.physical)
            continue;
        const u32 address = u32(at - view.at) + view.physical;
        for (int i = g_count.load(std::memory_order_acquire); i-- > 0;)
        {
            if (address < g_ranges[i].begin || address >= g_ranges[i].end)
                continue;
            DWORD before = 0;
            VirtualProtect(reinterpret_cast<void *>(record.ExceptionInformation[1] & ~u64(kPage - 1)), kPage,
                           PAGE_READWRITE, &before);
            const u32 place = g_noted.fetch_add(1);
            if (place < kNotes)
            {
                Note &note = g_notes[place];
                note.address = address;
                note.thread = GetCurrentThreadId();
                const auto *const own = reinterpret_cast<const NT_TIB *>(NtCurrentTeb());
                note.count = walk_stack(*info->ContextRecord, stack_limits(own), note.stack, kDepth);
                note.full.store(true, std::memory_order_release);
            }
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

void watch_writes(u32 address, u32 bytes)
{
    if (!g_base)
    {
        g_base = AppHost::current()->virtual_base();
        AddVectoredExceptionHandler(1, on_fault);
    }
    const Range range{address & ~(kPage - 1), (address + bytes + kPage - 1) & ~(kPage - 1)};
    const int count = g_count.load();
    for (int i = 0; i < count; ++i)
        if (range.begin >= g_ranges[i].begin && range.end <= g_ranges[i].end)
            return;
    if (count == kRanges || range.end > kMemory)
        return;
    g_ranges[count] = range;
    g_count.store(count + 1, std::memory_order_release);
    protect(range, PAGE_READONLY);
}

void watch_writes_frame(u64 frame)
{
    static std::set<std::string> told;
    const int count = g_count.load();
    if (!count)
        return;
    const u32 noted = g_noted.load();
    for (u32 i = 0; i < noted && i < kNotes; ++i)
    {
        Note &note = g_notes[i];
        if (!note.full.load(std::memory_order_acquire) || told.size() >= kWriters)
            continue;
        std::string line, key;
        char text[96];
        for (int k = 0; k < note.count; ++k)
        {
            const std::string name = place_name(note.stack[k]);
            if (k < 6)
                key += name.substr(0, name.find('+')) + "/";
            line += (k ? " < " : "") + name;
        }
        if (!told.insert(key).second)
            continue;
        std::snprintf(text, sizeof(text), "check, writer of %08X, frame %llu, thread %lu: ", note.address,
                      static_cast<unsigned long long>(frame), note.thread);
        runtime::log_message(runtime::LogLevel::info, "render: {}{}", {std::string_view(text), std::string_view(line)});
    }
    if (frame % kFramesApart)
        return;
    for (u32 i = 0; i < noted && i < kNotes; ++i)
        g_notes[i].full.store(false);
    g_noted.store(0);
    for (int i = 0; i < count; ++i)
        protect(g_ranges[i], PAGE_READONLY);
}

} // namespace bf::app::render

#else

namespace bf::app::render
{
void watch_writes(std::uint32_t, std::uint32_t) {}
void watch_writes_frame(std::uint64_t) {}
} // namespace bf::app::render

#endif
