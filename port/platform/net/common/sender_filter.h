// Packets only from where the game sent, as Reborn 0.4.8 filters them (`socket_fixes.cpp` NoteSent and
// SenderAllowed, TekRantGaming's rule of 11 Nov 2026).
//
// A player's game accepts a datagram only from an address and port it sent to in the last 10 minutes (the
// server it plays on: players always speak first). Any other datagram is dropped before the game sees it. A
// dedicated server, or a player with the setting `bf_net_only_from_server` off, accepts every sender.
//
// Addresses and ports are network order values as held in memory, the host's (after the Linux port move and
// the self hosted match rewrite on the way out, before them on the way in), exactly as Reborn passes them.
// The time is an argument so the tests need no clock.
#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>

namespace bf::net {

class SenderFilter {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto answer_window = std::chrono::minutes(10);
    static constexpr size_t prune_above = 4096;  // entries kept before old ones are pruned

    // A datagram was sent to `ip`:`port` at `now`.
    void note_sent(uint32_t ip, uint16_t port, Clock::time_point now);

    // What `allowed` decided, and whether the caller should log the drop (the first one at once, then at most
    // one line every 10 seconds while more come).
    struct Verdict {
        bool allowed = true;
        bool log_drop = false;
        uint64_t dropped = 0;  // drops so far, for the log line
    };

    // May a datagram from `ip`:`port` reach the game at `now`? `accept_all` is true on a dedicated server or
    // when the player turned the filter off.
    Verdict allowed(uint32_t ip, uint16_t port, Clock::time_point now, bool accept_all);

    size_t size();

private:
    static uint64_t key(uint32_t ip, uint16_t port) { return uint64_t(ip) << 16 | port; }

    std::mutex mutex_;
    std::map<uint64_t, Clock::time_point> when_;
    uint64_t dropped_ = 0;
    Clock::time_point logged_{};
};

}  // namespace bf::net
