// What the layer does when the program dies, beside Reborn's own crash reports (crash_report.cpp).
//
// The second part is SDK 0.12's fatal signal hook (rex/platform/exception_handler.h of SDK 0.12, a patch of Reborn's SDK
// copy) for those reports on Linux and macOS (task T-0243). On Windows they use handlers of their own.
#pragma once

#include <string>

namespace bf::reborn
{

struct LastWords
{
    std::string app;   // the program's name in the message
    std::string title; // of the message's window
    bool box = false;  // a person is there to read it. A dedicated server has nobody
};

// From now on the player is told that the program crashed and where to look, when it ends by abort() or, before
// App::OnInit, by a fault (Windows). Elsewhere an exception that nobody caught leaves its text in the log. As SDK 0.12's
// crash reporter does it, which its app installs once the log is open. Reborn's own handlers, set before this call,
// write their report first. A second call only changes the words.
void set_last_words(LastWords words);

// What the player reads at the end. On a PC whose memory is full that is what helps them, the log does not.
std::string end_message(const std::string &app, bool memory_full);

} // namespace bf::reborn

#if !defined(_WIN32)

#include <signal.h>

namespace rex::platform
{

// Called once on the first fatal signal, in the signal handler, with the handler's arguments (info and signal_context
// null when there are none): the game's crash report. Null: none.
using FatalSignalHook = void (*)(int signal_number, void *info, void *signal_context);

// Sets the hook. The first call also puts our reporter on SIGSEGV, SIGILL, SIGBUS, SIGFPE and SIGABRT, each only where
// the action is still the default one, as SDK 0.12's crash reporter does: the reporter calls ReportFatalSignal, then
// ends the process by the signal's default action.
void SetFatalSignalHook(FatalSignalHook hook);

// The hook (once; a second fatal signal finds none), then what was logged is drained into the log file for at most
// 0.5 s. A watchdog ends the process if they hang for 15 s (a lock the crashed thread held). SDK 0.12 then writes a
// raw report of its own; our layer has none.
void ReportFatalSignal(int signal_number, siginfo_t *info, void *signal_context);

} // namespace rex::platform

#endif
