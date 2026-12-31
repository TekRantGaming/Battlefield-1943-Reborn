#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // fopen
#endif
#include "bind_apart.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#include <bf/runtime/dispatch.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bf::app::render
{

namespace
{

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

#if defined(_WIN32)

constexpr u64 kSpace = u64(1) << 32;

thread_local Apart *t_running = nullptr;

LONG CALLBACK on_fault(EXCEPTION_POINTERS *info)
{
    const EXCEPTION_RECORD &r = *info->ExceptionRecord;
    if (r.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || !t_running || r.NumberParameters < 2)
        return EXCEPTION_CONTINUE_SEARCH;
    if (t_running->bring(r.ExceptionInformation[1]))
        return EXCEPTION_CONTINUE_EXECUTION;
    const u64 program = u64(GetModuleHandleW(nullptr));
    std::fprintf(stderr, "a call that runs apart %s %08llX, where nothing is, at %llX in the program, called from",
                 r.ExceptionInformation[0] ? "writes to" : "reads", r.ExceptionInformation[1] - t_running->begin(),
                 u64(r.ExceptionAddress) - program);
    void *callers[24];
    for (USHORT i = 0, count = CaptureStackBackTrace(0, 24, callers, nullptr); i < count; ++i)
        std::fprintf(stderr, " %llX", u64(callers[i]) - program);
    std::fprintf(stderr, "\n");
    return EXCEPTION_CONTINUE_SEARCH;
}

bool readable(const void *at)
{
    MEMORY_BASIC_INFORMATION info{};
    return VirtualQuery(at, &info, sizeof(info)) && info.State == MEM_COMMIT &&
           !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD));
}

#endif

} // namespace

#if defined(_WIN32)

Apart::Apart(u8 *game) : game_(game)
{
    static void *const handler = AddVectoredExceptionHandler(1, on_fault);
    if (handler)
        base_ = static_cast<u8 *>(VirtualAlloc(nullptr, kSpace, MEM_RESERVE, PAGE_NOACCESS));
}

Apart::~Apart()
{
    if (base_)
        VirtualFree(base_, 0, MEM_RELEASE);
}

void Apart::clear()
{
    for (const u32 number : touched_)
        VirtualFree(base_ + u64(number) * kPage, kPage, MEM_DECOMMIT);
    touched_.clear();
    before_.clear();
    drawn_.clear();
}

bool Apart::bring(u64 address)
{
    const u64 offset = address - reinterpret_cast<u64>(base_);
    if (offset >= kSpace)
        return false;
    const u32 number = u32(offset / kPage);
    if (before_.contains(number))
        return false; // it is there: the fault has another reason
    const u8 *source = from_ ? from_->page(number) : nullptr;
    if (!source && readable(game_ + u64(number) * kPage))
        source = game_ + u64(number) * kPage;
    static constexpr u8 kEmpty[kPage] = {};
    if (number * kPage - kVerticesApart < kVerticesApartBytes)
        source = kEmpty;
    if (!source)
        return false;
    put(number, source);
    return true;
}

void Apart::put(u32 number, const u8 *bytes)
{
    u8 *const to = base_ + u64(number) * kPage;
    std::unique_ptr<u8[]> &before = before_[number];
    if (!before)
    {
        before = std::make_unique_for_overwrite<u8[]>(kPage);
        VirtualAlloc(to, kPage, MEM_COMMIT, PAGE_READWRITE);
        touched_.push_back(number);
    }
    std::memcpy(before.get(), bytes, kPage);
    std::memcpy(to, before.get(), kPage);
}

double Apart::run(PPCFunc *function, const PPCContext &registers, const Pages *from, bool ahead)
{
    clear();
    from_ = from;
    if (ahead)
        for (const u32 number : from->numbers())
            put(number, from->page(number));
    PPCContext ctx = registers;
    const u32 floats = ctx.fpscr.getcsr();
    ctx.fpscr.setcsr(ctx.fpscr.csr);
    devices_apart_begin();
    Apart *const outer = t_running;
    t_running = this;
    const auto begin = std::chrono::steady_clock::now();
    function(ctx, base_);
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - begin;
    t_running = outer;
    ctx.fpscr.setcsr(floats);
    devices_apart_end(drawn_);
    // The registers that a call leaves as they were.
    const PPCRegister *const kept[] = {&ctx.r1, &ctx.r2, &ctx.r13};
    for (const PPCRegister *const one : kept)
        drawn_.insert(drawn_.end(), reinterpret_cast<const u8 *>(one), reinterpret_cast<const u8 *>(one) + sizeof(*one));
    return took.count();
}

#else

Apart::Apart(u8 *game) : game_(game) {}
Apart::~Apart() = default;
void Apart::clear() {}
bool Apart::bring(u64) { return false; }
void Apart::put(u32, const u8 *) {}
double Apart::run(PPCFunc *, const PPCContext &, const Pages *, bool) { return 0; }

#endif

const u8 *Apart::page(u32 number) const
{
    const auto at = before_.find(number);
    return at == before_.end() ? nullptr : at->second.get();
}

const u8 *Apart::now(u32 number) const
{
    return before_.contains(number) ? base_ + u64(number) * kPage : nullptr;
}

std::string differences(const Apart &a, const Apart &b, u32 stack, int most)
{
    // The stack of a thread of the game is 16 KB to 1 MB. What a function leaves below it is nobody's.
    constexpr u32 kStack = 64 * 1024;
    std::string out;
    int found = 0;
    std::vector<u32> pages = a.touched();
    for (const u32 number : b.touched())
        if (!a.now(number))
            pages.push_back(number);
    std::sort(pages.begin(), pages.end());
    for (const u32 number : pages)
    {
        // A page that only one of them touched has to be as it was.
        const u8 *const one = a.now(number) ? a.now(number) : b.page(number);
        const u8 *const other = b.now(number) ? b.now(number) : a.page(number);
        if (std::memcmp(one, other, kPage) == 0)
            continue;
        for (u32 at = 0; at < kPage; at += 4)
        {
            const u32 address = number * kPage + at;
            if (std::memcmp(one + at, other + at, 4) == 0 || (address < stack && address >= stack - kStack))
                continue;
            if (found++ < most)
            {
                u32 x, y, was;
                std::memcpy(&x, one + at, 4);
                std::memcpy(&y, other + at, 4);
                std::memcpy(&was, (a.page(number) ? a.page(number) : b.page(number)) + at, 4);
                char text[96];
                std::snprintf(text, sizeof(text), "%s%08X: %08X, ours %08X (was %08X)", out.empty() ? "" : "; ", address,
                              __builtin_bswap32(x), __builtin_bswap32(y), __builtin_bswap32(was));
                out += text;
            }
        }
    }
    const std::vector<u8> &x = a.drawn(), &y = b.drawn();
    if (x != y)
    {
        ++found;
        const std::size_t same = std::size_t(std::mismatch(x.begin(), x.end(), y.begin(), y.end()).first - x.begin());
        const auto word = [&](const std::vector<u8> &from)
        {
            u32 value = 0;
            if (same / 4 * 4 + 4 <= from.size())
                std::memcpy(&value, from.data() + same / 4 * 4, 4);
            return value;
        };
        char text[160];
        std::snprintf(text, sizeof(text), "%sthe commands: %zu bytes, ours %zu, the same up to %zu: %08X, ours %08X",
                      out.empty() ? "" : "; ", x.size(), y.size(), same, word(x), word(y));
        out += text;
    }
    if (found > most)
        out += "; and " + std::to_string(found - most) + " more";
    return out;
}

// ---- the file ----
//
// One call after the other: its mark, how many pages, the registers, then for each page its number and either its bytes or where
// they were in the file already. What lies in the table of the functions is of the program that wrote it, and stays out.

namespace
{

constexpr u32 kMark = 0x4C4C4143; // CALL

struct Head
{
    u32 mark = kMark, pages = 0;
};

struct PageHead
{
    u32 number = 0, here = 0; // 1: the bytes follow
    u64 at = 0;               // else where they begin
};

} // namespace

bool keep_call(const std::string &path, const PPCContext &registers, const Apart &run)
{
    struct Written
    {
        std::FILE *file = nullptr;
        u64 bytes = 0;
        std::unordered_map<u32, std::pair<std::unique_ptr<u8[]>, u64>> last;
    };
    static Written w;
    if (!w.file && !(w.file = std::fopen(path.c_str(), "wb")))
        return false;
    const auto write = [&](const void *from, std::size_t bytes)
    {
        w.bytes += bytes;
        return std::fwrite(from, 1, bytes, w.file) == bytes;
    };
    const bf::runtime::FunctionTable *const table = bf::runtime::FunctionTable::current();
    const u32 low = table ? table->layout.table_address() : 0, size = table ? table->layout.table_size() : 0;
    std::vector<u32> pages;
    for (const u32 number : run.touched())
        if (number * kPage - low >= size)
            pages.push_back(number);
    Head head;
    head.pages = u32(pages.size());
    bool ok = write(&head, sizeof(head)) && write(&registers, sizeof(registers));
    for (const u32 number : pages)
    {
        const u8 *const bytes = run.page(number);
        auto &[last, at] = w.last[number];
        PageHead page;
        page.number = number;
        page.here = !last || std::memcmp(last.get(), bytes, kPage) != 0;
        page.at = at;
        ok = ok && write(&page, sizeof(page));
        if (!page.here)
            continue;
        if (!last)
            last = std::make_unique_for_overwrite<u8[]>(kPage);
        std::memcpy(last.get(), bytes, kPage);
        at = w.bytes;
        ok = ok && write(bytes, kPage);
    }
    return std::fflush(w.file) == 0 && ok;
}

const u8 *KeptCalls::Call::page(u32 number) const
{
    const auto at = pages.find(number);
    return at == pages.end() ? nullptr : at->second;
}

std::vector<u32> KeptCalls::Call::numbers() const
{
    std::vector<u32> out;
    out.reserve(pages.size());
    for (const auto &[number, bytes] : pages)
        out.push_back(number);
    return out;
}

bool KeptCalls::read(const std::string &path)
{
    std::FILE *const file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    std::vector<u8> part(1 << 20);
    for (std::size_t got; (got = std::fread(part.data(), 1, part.size(), file)) > 0;)
        bytes_.insert(bytes_.end(), part.begin(), part.begin() + std::ptrdiff_t(got));
    std::fclose(file);
    std::size_t at = 0;
    const auto take = [&](void *to, std::size_t bytes)
    {
        if (bytes_.size() - at < bytes)
            return false;
        std::memcpy(to, bytes_.data() + at, bytes);
        at += bytes;
        return true;
    };
    for (Head head; take(&head, sizeof(head)) && head.mark == kMark;)
    {
        auto call = std::make_unique<Call>();
        if (!take(&call->registers, sizeof(call->registers)))
            return false;
        for (u32 i = 0; i < head.pages; ++i)
        {
            PageHead page;
            if (!take(&page, sizeof(page)) || (page.here ? at : page.at) + kPage > bytes_.size())
                return false;
            call->pages[page.number] = bytes_.data() + (page.here ? at : page.at);
            at += page.here ? kPage : 0;
        }
        calls_.push_back(std::move(call));
    }
    return at == bytes_.size() && !calls_.empty();
}

} // namespace bf::app::render
