// A console's Ctrl+C or close, and SIGINT or SIGTERM on Linux and macOS, ask the program to end as its window's close
// does: Reborn's OnShutdown runs, the files are written, and the exit code is 0. SDK 0.12 does the same
// (src/app/lifecycle.cpp there). Without it a server that systemd, Docker or a game ends (private_match.cpp sends
// SIGTERM and waits for 5 s) was cut off in the middle of what it did.
#pragma once

namespace bf::reborn
{

// `ask` is called for each signal, on a thread of its own and never inside a handler. Once in a program.
void hear_stop_signals(void (*ask)());

// The program's own end is done. A console that closes waits for that, since Windows ends the program when its handler
// returns (after 5 s at the longest).
void stop_signals_done();

} // namespace bf::reborn
