// The last words of a program that dies (bf/reborn/crash.h). The cases and the message are those of SDK 0.12's crash
// reporter (base/crash.cpp, base/crash_win.cpp), under which Reborn 0.4.8.12 runs.
//
// Windows: abort() at any time, in which an exception that nobody caught and a failed check of a library end too, and a
// fault before App::OnInit. Reborn's own handlers write their report first (crash_report.cpp, patches/0018), then the
// player is told. A fault later on is Reborn's alone, as in Reborn itself.
//
// Linux and macOS: the type and the text of an exception that nobody caught go into the log. abort() comes next, and
// the report of its signal is Reborn's (crash_posix.cpp).

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <csignal>
#else
#include <cxxabi.h>
#endif

#include <bf/reborn/crash.h>
#include <bf/reborn/log_sink.h>
#include <bf/reborn/player_file.h>
#include <bf/reborn/scripted_run.h>
#include <bf/reborn/shortcut_keys.h>
#include <bf/reborn/split_screen.h>
#include <bf/runtime/crash_room.h>

#include <atomic>
#include <cstdlib>
#include <exception>
#include <format>
#include <string>
#include <thread>
#include <typeinfo>
#include <utility>

namespace
{

constexpr std::chrono::milliseconds kDrainTime{500};

bf::reborn::LastWords g_words;

#if defined(_WIN32)

// Promised by Windows and never used until the end: a report and a message need memory, and a program that dies because
// Windows has none left would find none for them.
constexpr std::size_t kReserve = std::size_t(24) << 20;
std::atomic<void *> g_reserve{nullptr};

// A PC that has not this much for the game is full. A part of a level or a new list of pipelines asks for as much.
constexpr std::size_t kLittleMemory = std::size_t(256) << 20;

LPTOP_LEVEL_EXCEPTION_FILTER g_filter_before = nullptr;
_crt_signal_t g_abort_before = SIG_DFL;
std::atomic_flag g_told = ATOMIC_FLAG_INIT;

std::wstring wide(const std::string &text)
{
    const int length = static_cast<int>(text.size());
    std::wstring out(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), length, out.data(), static_cast<int>(out.size()));
    return out;
}

// Whether Windows had no more memory for this program at its end.
std::atomic<bool> g_memory_full{false};

// The first thing at the end: ask for a little more memory, then give the reserve back for what follows.
void open_reserve()
{
    void *const reserve = g_reserve.exchange(nullptr);
    if (!reserve)
        return;
    if (void *const more = VirtualAlloc(nullptr, kLittleMemory, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))
        VirtualFree(more, 0, MEM_RELEASE);
    else
        g_memory_full = true;
    VirtualFree(reserve, 0, MEM_RELEASE);
}

// Once. Another thread that dies meanwhile waits: the program ends with the first, when the message is read.
void tell_player()
{
    thread_local bool telling = false;
    if (g_told.test_and_set(std::memory_order_acq_rel))
    {
        while (!telling)
            std::this_thread::sleep_for(std::chrono::hours(1));
        return;
    }
    telling = true;
    bf::reborn::shortcut_keys().back(); // no window tells of the end any more
    bf::reborn::finish_player_files(std::chrono::seconds(2));
    // As Reborn's own boxes ask. The second game of a split screen has no window, and the first one says that it ended.
    const bool box = g_words.box && !bf::reborn::scripted_run() && !bf::reborn::split_screen::second();
    bf::reborn::log_line(bf::reborn::LogLevel::error, "core",
                         box             ? "the program crashed: the player is told"
                         : g_words.box ? "the program crashed: a scripted run, no message box"
                                       : "the program crashed");
    if (g_memory_full)
        bf::reborn::log_line(bf::reborn::LogLevel::error, "core",
                             std::format("the PC had no memory left: Windows refused {} MB", kLittleMemory >> 20));
    rex::DrainLogFile(kDrainTime);
    if (box)
        MessageBoxW(nullptr, wide(bf::reborn::end_message(g_words.app, g_memory_full)).c_str(),
                    wide(g_words.title).c_str(), MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
}

void on_abort(int signal_number)
{
    open_reserve();
    if (g_abort_before != SIG_DFL && g_abort_before != SIG_IGN)
        g_abort_before(signal_number);
    tell_player();
}

LONG WINAPI on_fault(EXCEPTION_POINTERS *info)
{
    open_reserve();
    const LONG answer = g_filter_before ? g_filter_before(info) : EXCEPTION_CONTINUE_SEARCH;
    tell_player();
    return answer;
}

#else

std::string name_of(const std::type_info &type)
{
    int status = 0;
    char *const plain = abi::__cxa_demangle(type.name(), nullptr, nullptr, &status);
    std::string name = status == 0 && plain ? plain : type.name();
    std::free(plain);
    return name;
}

std::string exception_text()
{
    const std::exception_ptr now = std::current_exception();
    if (!now)
        return "std::terminate with no active exception";
    try
    {
        std::rethrow_exception(now);
    }
    catch (const std::exception &error)
    {
        return "uncaught " + name_of(typeid(error)) + ": " + error.what();
    }
    catch (...)
    {
        return "uncaught exception of a type not derived from std::exception";
    }
}

[[noreturn]] void on_terminate()
{
    static std::atomic_flag once = ATOMIC_FLAG_INIT;
    if (!once.test_and_set())
    {
        bf::reborn::log_line(bf::reborn::LogLevel::critical, "core", exception_text());
        rex::DrainLogFile(kDrainTime);
    }
    std::abort();
}

#endif

} // namespace

std::string bf::reborn::end_message(const std::string &app, bool memory_full)
{
    if (memory_full)
        return "This PC has no memory left, so " + app +
               " had to end. Close other programs, a browser first, and start it again.";
    return app + " crashed. The log file has the details.";
}

void bf::reborn::set_last_words(LastWords words)
{
    static bool installed = false;
    g_words = std::move(words);
    if (std::exchange(installed, true))
        return;
    bf::runtime::keep_crash_room(); // for this thread, the main one
#if defined(_WIN32)
    g_reserve = VirtualAlloc(nullptr, kReserve, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_filter_before = SetUnhandledExceptionFilter(on_fault);
    g_abort_before = std::signal(SIGABRT, on_abort);
#else
    std::set_terminate(on_terminate);
#endif
}
