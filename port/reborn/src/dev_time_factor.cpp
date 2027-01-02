// A test's clock (a developers' build only): BF_DEV_TIME_FACTOR=3 lets a server without players live through three seconds in each
// second, so that rounds of bots are measured in a third of the time. The program's own calls for the time are answered with the
// faster one and its waits are shortened to match, and nothing else of the PC is touched. The world's hour (the calendar) stays.
// Not for a game with a picture, and no measure of speed: a server that cannot keep up lives slower than asked.
#if defined(BF_DEV_TOOLS) && defined(_WIN32)

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <type_traits>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace
{

double factor = 1;
LONGLONG first_count = 0;
ULONGLONG first_tick = 0;

// The system's own, by their addresses: a plain call from here would go through the table that is changed below.
struct
{
    decltype(&QueryPerformanceCounter) counter;
    decltype(&GetTickCount64) ticks;
    decltype(&Sleep) sleep;
    decltype(&SleepEx) sleep_ex;
    decltype(&WaitForSingleObject) wait_one;
    decltype(&WaitForSingleObjectEx) wait_one_ex;
    decltype(&WaitForMultipleObjects) wait_many;
    decltype(&SleepConditionVariableSRW) wait_condition;
    decltype(&SetWaitableTimer) set_timer;
} real;

LONGLONG count()
{
    LARGE_INTEGER now;
    real.counter(&now);
    return first_count + static_cast<LONGLONG>(static_cast<double>(now.QuadPart - first_count) * factor);
}
DWORD less(DWORD ms) { return ms == INFINITE || ms == 0 ? ms : static_cast<DWORD>((static_cast<double>(ms) + factor - 0.01) / factor); }

BOOL WINAPI counter(LARGE_INTEGER *out)
{
    out->QuadPart = count();
    return TRUE;
}
long long __cdecl standard_counter() { return count(); }
ULONGLONG WINAPI ticks() { return first_tick + static_cast<ULONGLONG>(static_cast<double>(real.ticks() - first_tick) * factor); }
void WINAPI sleep(DWORD ms) { real.sleep(less(ms)); }
DWORD WINAPI sleep_ex(DWORD ms, BOOL alert) { return real.sleep_ex(less(ms), alert); }
DWORD WINAPI wait_one(HANDLE h, DWORD ms) { return real.wait_one(h, less(ms)); }
DWORD WINAPI wait_one_ex(HANDLE h, DWORD ms, BOOL alert) { return real.wait_one_ex(h, less(ms), alert); }
DWORD WINAPI wait_many(DWORD n, const HANDLE *h, BOOL all, DWORD ms) { return real.wait_many(n, h, all, less(ms)); }
BOOL WINAPI wait_condition(PCONDITION_VARIABLE c, PSRWLOCK l, DWORD ms, ULONG flags) { return real.wait_condition(c, l, less(ms), flags); }
BOOL WINAPI set_timer(HANDLE h, const LARGE_INTEGER *due, LONG period, PTIMERAPCROUTINE done, LPVOID with, BOOL resume)
{
    LARGE_INTEGER sooner = *due;
    if (sooner.QuadPart < 0)
        sooner.QuadPart = static_cast<LONGLONG>(static_cast<double>(sooner.QuadPart) / factor);
    return real.set_timer(h, &sooner, period ? static_cast<LONG>(less(static_cast<DWORD>(period))) : 0, done, with, resume);
}

struct Answer
{
    const char *name;
    void *with;
};
const Answer answers[] = {
    {"QueryPerformanceCounter", reinterpret_cast<void *>(&counter)},
    {"_Query_perf_counter", reinterpret_cast<void *>(&standard_counter)},
    {"GetTickCount64", reinterpret_cast<void *>(&ticks)},
    {"Sleep", reinterpret_cast<void *>(&sleep)},
    {"SleepEx", reinterpret_cast<void *>(&sleep_ex)},
    {"WaitForSingleObject", reinterpret_cast<void *>(&wait_one)},
    {"WaitForSingleObjectEx", reinterpret_cast<void *>(&wait_one_ex)},
    {"WaitForMultipleObjects", reinterpret_cast<void *>(&wait_many)},
    {"SleepConditionVariableSRW", reinterpret_cast<void *>(&wait_condition)},
    {"SetWaitableTimer", reinterpret_cast<void *>(&set_timer)},
};

void change_table()
{
    auto *image = reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(image);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(image + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress)
        return;
    for (const auto *d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(image + dir.VirtualAddress); d->Name; ++d)
    {
        const auto *names = reinterpret_cast<const IMAGE_THUNK_DATA64 *>(image + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        auto *table = reinterpret_cast<IMAGE_THUNK_DATA64 *>(image + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++table)
        {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal))
                continue;
            const auto *by = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(image + names->u1.AddressOfData);
            for (const Answer &a : answers)
                if (std::strcmp(by->Name, a.name) == 0)
                {
                    DWORD was = 0;
                    if (VirtualProtect(&table->u1.Function, sizeof(void *), PAGE_READWRITE, &was))
                    {
                        table->u1.Function = reinterpret_cast<ULONGLONG>(a.with);
                        VirtualProtect(&table->u1.Function, sizeof(void *), was, &was);
                    }
                }
        }
    }
}

struct Begin
{
    Begin()
    {
        char text[32];
        const DWORD n = GetEnvironmentVariableA("BF_DEV_TIME_FACTOR", text, sizeof text);
        if (n == 0 || n >= sizeof text)
            return;
        const double asked = std::atof(text);
        if (asked < 1.01 || asked > 16)
            return;
        const HMODULE system = GetModuleHandleW(L"kernel32.dll");
        const auto take = [&](auto &out, const char *name) { return (out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(GetProcAddress(system, name))) != nullptr; };
        if (!take(real.counter, "QueryPerformanceCounter") || !take(real.ticks, "GetTickCount64") || !take(real.sleep, "Sleep") || !take(real.sleep_ex, "SleepEx") ||
            !take(real.wait_one, "WaitForSingleObject") || !take(real.wait_one_ex, "WaitForSingleObjectEx") || !take(real.wait_many, "WaitForMultipleObjects") ||
            !take(real.wait_condition, "SleepConditionVariableSRW") || !take(real.set_timer, "SetWaitableTimer"))
            return;
        LARGE_INTEGER v;
        real.counter(&v), first_count = v.QuadPart;
        first_tick = real.ticks();
        factor = asked;
        change_table();
    }
};
#pragma warning(suppress : 4073)
#pragma init_seg(lib)
Begin begin; // before anything of the program asks for the time

} // namespace

#endif
