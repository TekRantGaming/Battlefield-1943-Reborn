// The game's memory in a crash report (bf/reborn/crash_memory.h). All of it runs in a program that is about to end, so
// nothing here may read an address that Windows or Linux would refuse.

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <dbghelp.h>
#else
#include <sys/uio.h>
#include <unistd.h>
#endif

#include <bf/reborn/crash_memory.h>
#include <bf/runtime/dispatch.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <string_view>
#include <utility>

namespace
{

constexpr u32 kFirstAddress = 0x10000; // below it the game has no memory
constexpr std::size_t kWordsShown = 12;

// So many bytes can be read from `at` on, `most` at the most.
std::size_t readable(const u8 *at, std::size_t most)
{
#if defined(_WIN32)
    std::size_t size = 0;
    while (size < most)
    {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(at + size, &info, sizeof(info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            break;
        size = static_cast<std::size_t>(static_cast<const u8 *>(info.BaseAddress) + info.RegionSize - at);
    }
    return std::min(size, most);
#else
    // The kernel copies it, and says how far it came.
    std::array<u8, 4096> copy;
    std::size_t size = 0;
    while (size < most)
    {
        const iovec to{copy.data(), std::min(copy.size(), most - size)};
        const iovec from{const_cast<u8 *>(at + size), to.iov_len};
        const ssize_t got = process_vm_readv(getpid(), &to, 1, &from, 1, 0);
        if (got <= 0)
            break;
        size += static_cast<std::size_t>(got);
        if (static_cast<std::size_t>(got) < to.iov_len)
            break;
    }
    return size;
#endif
}

u32 word_at(const u8 *at)
{
    u32 word;
    std::memcpy(&word, at, sizeof(word));
    return __builtin_bswap32(word);
}

// The game's texts are of one or two bytes a letter. A word with one letter alone is a number as well as not.
bool reads_as_text(u32 word)
{
    int letters = 0;
    for (int shift = 0; shift < 32; shift += 8)
    {
        const u32 byte = word >> shift & 0xFF;
        if (byte >= 0x20 && byte < 0x7F)
            ++letters;
        else if (byte)
            return false;
    }
    return letters >= 2;
}

std::array<std::pair<int, u32>, 28> registers_of(const PPCContext &c)
{
    return {{{3, c.r3.u32},   {4, c.r4.u32},   {5, c.r5.u32},   {6, c.r6.u32},   {7, c.r7.u32},   {8, c.r8.u32},
             {9, c.r9.u32},   {10, c.r10.u32}, {11, c.r11.u32}, {12, c.r12.u32}, {14, c.r14.u32}, {15, c.r15.u32},
             {16, c.r16.u32}, {17, c.r17.u32}, {18, c.r18.u32}, {19, c.r19.u32}, {20, c.r20.u32}, {21, c.r21.u32},
             {22, c.r22.u32}, {23, c.r23.u32}, {24, c.r24.u32}, {25, c.r25.u32}, {26, c.r26.u32}, {27, c.r27.u32},
             {28, c.r28.u32}, {29, c.r29.u32}, {30, c.r30.u32}, {31, c.r31.u32}}};
}

#if defined(_WIN32)

constexpr std::size_t kMostStack = std::size_t(64) << 10;
constexpr std::size_t kMostBeside = std::size_t(2) << 20;

// Parts of the game's memory for the dump: the game's address and the size of each.
class Parts
{
public:
    explicit Parts(u8 *base) : base_(base)
    {
    }

    // From `before` bytes in front of the address to `size` bytes behind it, as far as it can be read.
    void add(u32 address, u32 before, u32 size)
    {
        if (address < kFirstAddress || total_ >= kMostBeside)
            return;
        const u32 page = address & ~u32(0xFFF); // the one before it may not be there
        const u32 from = std::max(address - std::min(before, address), page) & ~u32(15);
        const auto length = static_cast<u32>(readable(bf::runtime::guest_pointer(base_, from), address - from + size));
        u32 &kept = parts_[from];
        total_ += length > kept ? length - kept : 0;
        kept = std::max(kept, length);
    }

    // What the words of a part lead to.
    void follow(u32 address, u32 size, u32 before, u32 each)
    {
        const u8 *const at = bf::runtime::guest_pointer(base_, address);
        const std::size_t length = readable(at, size);
        for (std::size_t i = 0; i + 4 <= length; i += 4)
            add(word_at(at + i), before, each);
    }

    // The game's whole memory: its heaps, its program, and the physical memory by one of the windows that show it.
    void add_all()
    {
        constexpr u64 kEnd = 0xC0000000;
        for (u64 address = kFirstAddress; address < kEnd;)
        {
            const u8 *const at = bf::runtime::guest_pointer(base_, static_cast<u32>(address));
            MEMORY_BASIC_INFORMATION info{};
            if (!VirtualQuery(at, &info, sizeof(info)))
                break;
            const u64 size = std::min<u64>(static_cast<const u8 *>(info.BaseAddress) + info.RegionSize - at, kEnd - address);
            if (info.State == MEM_COMMIT && !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                parts_[static_cast<u32>(address)] = static_cast<u32>(size);
            address += size;
        }
    }

    // Each byte once, in the order of the addresses. True until there are no more.
    bool next(MINIDUMP_CALLBACK_OUTPUT &out)
    {
        for (; !parts_.empty(); parts_.erase(parts_.begin()))
        {
            const auto [from, size] = *parts_.begin();
            u64 end = u64(from) + size;
            while (parts_.size() > 1 && std::next(parts_.begin())->first <= end)
            {
                end = std::max(end, u64(std::next(parts_.begin())->first) + std::next(parts_.begin())->second);
                parts_.erase(std::next(parts_.begin()));
            }
            if (end == from)
                continue;
            out.MemoryBase = reinterpret_cast<u64>(bf::runtime::guest_pointer(base_, from));
            out.MemorySize = static_cast<ULONG>(end - from);
            parts_.erase(parts_.begin());
            return true;
        }
        return false;
    }

private:
    u8 *base_;
    std::map<u32, u32> parts_;
    std::size_t total_ = 0;
};

BOOL CALLBACK on_dump(void *own, MINIDUMP_CALLBACK_INPUT *in, MINIDUMP_CALLBACK_OUTPUT *out)
{
    switch (in->CallbackType)
    {
    case MemoryCallback:
        return static_cast<Parts *>(own)->next(*out);
    case CancelCallback:
        out->CheckCancel = out->Cancel = FALSE;
        return TRUE;
    case ModuleCallback:
    case ThreadCallback:
    case ThreadExCallback:
    case IncludeThreadCallback:
    case IncludeModuleCallback:
        return TRUE;
    default:
        return FALSE;
    }
}

#endif

} // namespace

std::string bf::reborn::words_at_registers(const PPCContext &context, u8 *base)
{
    std::string out;
    std::array<u32, 28> seen{};
    std::size_t count = 0;
    for (const auto &[number, value] : registers_of(context))
    {
        const u32 address = value & ~u32(3);
        if (address < kFirstAddress || std::find(seen.begin(), seen.begin() + count, address) != seen.begin() + count)
            continue;
        seen[count++] = address;
        const u8 *const at = bf::runtime::guest_pointer(base, address);
        const std::size_t words = readable(at, kWordsShown * 4) / 4;
        if (!words)
            continue;
        out += std::format("  at r{} {:08X}:", number, value);
        for (std::size_t i = 0; i < words; ++i)
        {
            const u32 word = word_at(at + i * 4);
            out += reads_as_text(word) ? std::string(" text") : std::format(" {:08X}", word);
        }
        out += '\n';
    }
    return out.empty() ? out : "Game memory at the registers:\n" + out;
}

#if defined(_WIN32)
bool bf::reborn::write_crash_dump(void *file, void *exception)
{
    const auto type = MINIDUMP_TYPE(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory);
    MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), static_cast<EXCEPTION_POINTERS *>(exception), FALSE};
    MINIDUMP_EXCEPTION_INFORMATION *const about = exception ? &info : nullptr;
    const auto write = [&](MINIDUMP_CALLBACK_INFORMATION *more) {
        return MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, about, nullptr, more) != FALSE;
    };

    const char *const wish = std::getenv("BF_CRASH_MEMORY");
    const bool all = wish && std::string_view(wish) == "all";
    const bf::runtime::GuestThread thread = bf::runtime::current_thread();
    u8 *base = thread.base;
    if (const bf::runtime::FunctionTable *const table = bf::runtime::FunctionTable::current(); !base && table)
        base = table->base;
    if (!base || (!all && !thread.ctx))
        return write(nullptr);

    Parts parts(base);
    if (all)
        parts.add_all();
    else
    {
        // The nearest first, since there is an end to it.
        const u32 stack = thread.ctx->r1.u32;
        parts.add(stack, 0, kMostStack);
        for (const auto &[number, address] : registers_of(*thread.ctx))
            parts.add(address, 256, 1024);
        parts.follow(stack, 2048, 64, 256);
        for (const auto &[number, address] : registers_of(*thread.ctx))
            if (address >= kFirstAddress)
                parts.follow(address & ~u32(3), 512, 16, 128);
    }
    MINIDUMP_CALLBACK_INFORMATION more{on_dump, &parts};
    if (write(&more))
        return true;
    // Better a dump without the game's memory than none.
    return SetFilePointer(file, 0, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER && SetEndOfFile(file) && write(nullptr);
}
#endif
