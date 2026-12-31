// What stood in the game's memory when the program died, for Reborn's crash reports (crash_report.cpp, patches/0074).
//
// A report had the registers of the game's thread and not what they lead to. On 24 December 2026 a second player's game
// ended while a level loaded, at a call through an object that was not there, and nobody could say whether that object had
// been freed, was only half made, or had never been one.
#pragma once

#include <cstdint>
#include <string>

#include "bf/runtime/context.h"

namespace bf::reborn
{

// The first words at every address that a register of the game's thread holds, a line for each. What reads as text is left
// out: the report goes into the log too, which players send, and a name in it is nobody's business.
std::string words_at_registers(const PPCContext &context, std::uint8_t *base);

#if defined(_WIN32)
// The memory dump beside the report, as Reborn wrote it. When a thread of the game died it also holds the game's stack and
// what lies round the addresses in its registers and in that stack, one step further too: up to 2 MB.
// BF_CRASH_MEMORY=all, for our own test runs: the game's whole memory, about half a gigabyte.
// `file` is a HANDLE open for writing, `exception` an EXCEPTION_POINTERS or null.
bool write_crash_dump(void *file, void *exception);
#endif

} // namespace bf::reborn
