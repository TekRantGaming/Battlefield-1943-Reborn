#include "bind_render_stack.h"

#if defined(_WIN32)

#include <cstddef>

namespace bf::app::render
{
namespace
{

bool copy(DWORD64 address, void *to, SIZE_T size)
{
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(address), to, size, &got) && got == size;
}

// To the caller of the function that `at` stands in. A function of its own: beside __try there may be nothing with a
// destructor, and what it guards has to be a call.
__declspec(noinline) bool unwind(CONTEXT &at, bool &leaf)
{
    __try
    {
        DWORD64 image = 0;
        const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(at.Rip, &image, nullptr);
        leaf = !function;
        if (function)
        {
            void *data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, at.Rip, function, &at, &data, &frame, nullptr);
        }
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

} // namespace

HANDLE open_own_thread(DWORD id, DWORD access)
{
    const HANDLE thread = OpenThread(access | THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
    // While a thread is open its number stays its own, so this answer holds.
    if (!thread || GetProcessIdOfThread(thread) == GetCurrentProcessId())
        return thread;
    CloseHandle(thread);
    return nullptr;
}

const NT_TIB *thread_block(HANDLE thread)
{
    struct Basic
    {
        LONG status;
        const NT_TIB *block;
        HANDLE process, id;
        ULONG_PTR affinity;
        LONG priority, base;
    } basic{};
    using Ask = LONG(NTAPI *)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static const auto ask = reinterpret_cast<Ask>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    return ask && ask(thread, 0, &basic, sizeof(basic), nullptr) >= 0 ? basic.block : nullptr;
}

StackLimits stack_limits(const NT_TIB *block)
{
    NT_TIB limits{};
    if (!block || !copy(reinterpret_cast<DWORD64>(block), &limits, offsetof(NT_TIB, SubSystemTib)))
        return {};
    return {reinterpret_cast<DWORD64>(limits.StackLimit), reinterpret_cast<DWORD64>(limits.StackBase)};
}

int walk_stack(CONTEXT context, const StackLimits &stack, DWORD64 *out, int most)
{
    int count = 0;
    while (count < most && context.Rip)
    {
        out[count++] = context.Rip;
        const DWORD64 at = context.Rsp;
        if (at < stack.low || at >= stack.high || stack.high - at < 8 || (at & 7))
            break;
        bool leaf = false;
        if (!unwind(context, leaf))
            break;
        if (leaf) // it keeps nothing on the stack: the return address is all there is
        {
            if (!copy(at, &context.Rip, sizeof(context.Rip)))
                break;
            context.Rsp = at + 8;
        }
        if (context.Rsp <= at) // each call takes room
            break;
    }
    return count;
}

} // namespace bf::app::render

#endif
