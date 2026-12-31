// The small files between a server's tick and its host, on a thread of their own.
//
// A server tells its host (gmhost.py, or the game that hosts a match) in small files how the round goes, and reads a few
// that the host leaves for it. Reborn does that inside the server's tick. A file can hold whoever uses it for seconds: a
// slow or busy disk, or a scanner that looks at what was just written. An NVMe disk under load took up to 1.7 s for one
// rename (24 Dec 2026). No tick runs meanwhile, and the match stands still for every player.
//
// Here the tick only hands its text over, and gets what was read last. One thread uses the files. With the setting
// bf_tick_files_thread off the caller does it all at once, as Reborn does.
//
// The order: what is handed over for one file is written in that order, and nothing older ever follows something newer.
// What the thread has not written yet at the program's end is written then (finish_all).
//
// Reborn's code calls it by patches/0041-server-files-off-the-tick.patch. Any thread may. The careers' and the
// statistics' files have had a thread of their own in Reborn before and are not here (careers.cpp).
#pragma once

#include <chrono>
#include <filesystem>
#include <string>

namespace bf::reborn::tick_files
{

// The file holds this text soon: it is written beside the file and renamed over it, so a reader finds the old text or the
// new one. A newer text that comes before it is written takes its place. What a reader's open file refuses is tried
// again a second later. write_text ends its lines as the system does, write_bytes changes nothing. False only with the
// setting off: the file could not be written.
bool write_text(const std::filesystem::path &file, std::string text);
bool write_bytes(const std::filesystem::path &file, std::string bytes);

// These lines at the end of the file, after all that came before them. `anew`: the file begins with them. A file that
// does not open is tried again a second later, and the lines wait in their order.
bool append_text(const std::filesystem::path &file, std::string lines, bool anew);

// What the file holds, "" when there is none. The caller reads it itself the first time. From then on the thread looks
// every second.
std::string read(const std::filesystem::path &file);

// `work` on the thread of the files, from now on `every` so often. Calls after the first change nothing.
void repeat(void (*work)(), std::chrono::milliseconds every);

// Before the caller reads such a file itself: waits until its newest text is written, `most` at the longest.
void finish(const std::filesystem::path &file, std::chrono::milliseconds most = std::chrono::seconds(2));

// Before the program ends: waits until everything handed over so far is written, `most` at the longest. A disk that
// does not answer holds no end for longer. False: something was left, and the log says what.
bool finish_all(std::chrono::milliseconds most = std::chrono::seconds(3));

} // namespace bf::reborn::tick_files
