// See second_start.h. Windows alone: elsewhere two programs run, as in the original.
#include <bf/reborn/second_start.h>

#if defined(_WIN32)

#include <bf/reborn/scripted_run.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <shellapi.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <system_error>

namespace bf::reborn
{

namespace
{

// In memory that the programs of one folder share. Windows drops it with the last of them, so nothing old is in it.
struct Mark
{
    volatile LONG program; // the number of the process that runs with the folder
    volatile LONG leaves;  // it is about to end
};
Mark *g_mark = nullptr;

// BF_TWICE=1: as many programs as somebody starts, as in the original. 0: one alone, whatever its command line says.
bool one_alone()
{
    if (const char *const wanted = std::getenv("BF_TWICE"); wanted && *wanted)
        return *wanted == '0';
    int words = 0;
    if (LPWSTR *const list = CommandLineToArgvW(GetCommandLineW(), &words))
        LocalFree(list);
    return words <= 1; // a double click
}

// The same for each way to write the folder's path.
std::wstring name_of(const std::filesystem::path &folder)
{
    std::error_code error;
    std::filesystem::path whole = std::filesystem::weakly_canonical(folder, error);
    if (error)
        whole = folder;
    std::wstring letters = whole.native();
    CharLowerBuffW(letters.data(), DWORD(letters.size()));
    std::uint64_t sum = 14695981039346656037u; // FNV-1a
    for (const wchar_t letter : letters)
        sum = (sum ^ letter) * 1099511628211u;
    wchar_t name[64];
    std::swprintf(name, 64, L"Local\\Battlefield 1943 Reborn %016llx", static_cast<unsigned long long>(sum));
    return name;
}

// A window of the process that the player sees and that answers, a message's window too.
HWND window_of(DWORD program)
{
    struct Search
    {
        DWORD program;
        HWND found;
    } search{program, nullptr};
    EnumWindows(
        [](HWND window, LPARAM of) -> BOOL {
            auto &search = *reinterpret_cast<Search *>(of);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != search.program || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) ||
                !GetWindowTextLengthW(window) || IsHungAppWindow(window))
                return TRUE;
            search.found = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found;
}

void bring_to_front(HWND window, DWORD program)
{
    if (scripted_run()) // a test covers nobody's work with a window
    {
        std::fprintf(stderr, "a second start: the window of process %lu would come to the front\n", program);
        return;
    }
    if (IsIconic(window))
        ShowWindowAsync(window, SW_RESTORE);
    SetForegroundWindow(window); // Windows lets a program do it that the player has just started
}

// Waits a moment for the process. True when it has ended. One of whose threads the graphics driver never lets go stays in
// Windows' list for good and does not signal its end, but it has an exit code: that comes after its settings are saved.
bool has_ended(DWORD program)
{
    constexpr DWORD kMoment = 100;
    const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, program);
    if (!process)
    {
        const bool none = GetLastError() == ERROR_INVALID_PARAMETER;
        if (!none)
            Sleep(kMoment);
        return none;
    }
    DWORD code = STILL_ACTIVE;
    const bool ended = WaitForSingleObject(process, kMoment) == WAIT_OBJECT_0 ||
                       (GetExitCodeProcess(process, &code) && code != STILL_ACTIVE);
    CloseHandle(process);
    return ended;
}

} // namespace

bool runs_already(const std::filesystem::path &player_folder, std::chrono::milliseconds patience)
{
    if (!one_alone())
        return false;
    if (!g_mark)
    {
        const HANDLE shared = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Mark),
                                                 name_of(player_folder).c_str()); // open until the program ends
        g_mark = shared ? static_cast<Mark *>(MapViewOfFile(shared, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Mark))) : nullptr;
    }
    if (!g_mark) // one that an administrator started, for example
        return false;
    using Clock = std::chrono::steady_clock;
    const LONG me = LONG(GetCurrentProcessId());
    const auto takes_over_from = [&](LONG first) {
        if (InterlockedCompareExchange(&g_mark->program, me, first) != first)
            return false;
        InterlockedExchange(&g_mark->leaves, 0);
        return true;
    };
    for (const auto began = Clock::now();;)
    {
        const LONG first = g_mark->program;
        if (first == me)
            return false;
        if (!first || has_ended(DWORD(first)))
        {
            if (takes_over_from(first))
                return false;
            continue; // another one was quicker
        }
        if (const HWND window = g_mark->leaves ? nullptr : window_of(DWORD(first)))
        {
            bring_to_front(window, DWORD(first));
            return true;
        }
        if (Clock::now() - began > patience && takes_over_from(first))
            return false;
    }
}

void give_way_to_the_next_start()
{
    if (g_mark && g_mark->program == LONG(GetCurrentProcessId()))
        InterlockedExchange(&g_mark->leaves, 1);
}

} // namespace bf::reborn

#else

namespace bf::reborn
{

bool runs_already(const std::filesystem::path &, std::chrono::milliseconds)
{
    return false;
}

void give_way_to_the_next_start() {}

} // namespace bf::reborn

#endif
