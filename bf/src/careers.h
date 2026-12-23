// Players' careers on our dedicated servers (stats and progression, 0.4.8.13; docs/STATS.md). The original game loads each
// joining player's saved values from EA's backend and changes them as they play: ranks, medals, stamps, counters. Ours come
// from the main backend (server/careers.py) in the "career" line that follows a player's join, and what changed goes back,
// numbered, kept on disk until it is confirmed.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

struct PPCContext;

namespace bf1943::careers {

// A line from the backend, or from the host for it: "career", "career_ok", "career_voucher" (the note a LAN match's player
// signed), "career_kind". Any other line is left alone. Any thread.
void HostLine(const std::string& line);
// The message to send the backend now, or "": sent again when no "career_ok" came. For the link that carries them (gm_host.cpp,
// or the stats file for gmhost.py). Any thread.
std::string NextMessage();
// That link is new: the message on its way is sent again at once.
void LinkIsNew();
// What the match is (gm_host.cpp): the original game's, or one its host changed. Once changed, its counts are for Reborn.
void WorldIs(bool original);
bool Reborn();
// True when the careers go by a link of their own (bf_careers_backend: a LAN match).
bool OwnLink();

// What a LAN match's backend tells its players' games: "yes", "later" (the main backend does not answer: what is played waits
// on this PC's disk) or "no" (nothing is recorded).
const char* LanCounts();
// Its answer to a player's note, as JSON: with the main backend's time once it is known, for a player's PC with a wrong clock.
std::string LanAnswer();

// The server's threads: the disk (nothing of the careers is written or read on the game's tick) and a LAN match's link.
void ServerStart();
// This PC's clock. (Tests: BF_DEV_CLOCK=<seconds> it is wrong by.)
int64_t UnixNow();
// The same process, as early as there is a settings line: the backend's lines from here on are this run's (server_stats.cpp).
void StatsFileFromHere();
// From the server's tick, once a second, with the players on it: gives a player their career, makes a message every 10 s.
void ServerTick(PPCContext& ctx, uint8_t* base, const std::vector<uint32_t>& players);
// This server is about to end: what was earned since the last message is on disk (2 s at the most).
void Flush();
// The same for servers of other processes, by their user folders (a file "careers/flush" that they take away when done).
void AskToFlush(const std::vector<std::filesystem::path>& user_dirs);

// The game itself. What a match hosted here could not send (no internet then, or its last seconds) goes to the backend: true
// when nothing is left. note: a fresh voucher when the key is this player's own, else ""; of the day it is at `now` (the
// backend's time, 0: this PC's).
bool Leftovers(const std::filesystem::path& server_user_dir);
bool TakeLeftovers(const std::filesystem::path& server_user_dir);  // no server runs there: what it left is the game's to send
bool SendLeftovers(const std::filesystem::path& server_user_dir, const std::string& backend,
                   const std::function<std::string(const std::string& key, int64_t now)>& note);
// This PC's copy of the player's career, as the backend last had it and with what matches here earned since: where a match
// without the internet goes on from, and what the menus show then. values: a JSON object.
void Keep(const std::filesystem::path& server_user_dir, const std::string& key, const std::string& kind, const std::string& values);
std::string Kept(const std::filesystem::path& server_user_dir, const std::string& key, const std::string& kind);

}  // namespace bf1943::careers
