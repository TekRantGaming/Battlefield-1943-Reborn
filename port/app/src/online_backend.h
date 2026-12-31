// The backend the game signs in to, and the change to another one while the game runs, as Reborn 0.4.8.12 does it
// (online_services.cpp, which is left out: port/reborn/src/compat_files.tsv).
//
// The game signs in to EA once and keeps that session. When its connections to sign in (TCP 18241) and to Theater
// (TCP 18246) end, it asks for the service addresses again and signs in again. So a switch changes the address and
// then shuts those connections down. That happens on a guest thread, in the game's next call of XNotifyGetNext.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "platform/net/xnet/online_config.h"

namespace bf::app
{

class OnlineBackend
{
public:
    using Clock = std::chrono::steady_clock;

    static constexpr std::uint16_t kSignInPort = 18241;
    static constexpr std::uint16_t kTheaterPort = 18246;
    static constexpr std::uint16_t kRegistryPort = 18250;

    // The backend's address now, host order: the one of the settings until the first switch.
    std::uint32_t host();
    // The address of a switch, or 0 while there was none.
    std::uint32_t switched_host() const { return host_.load(std::memory_order_acquire); }

    // Another backend: a name or an address in dots. Nothing happens when it is the one of now.
    void switch_to(const std::string &host);
    // The game signs in anew where it is. The backend at this address can be another one than the last time: each
    // custom match of the player's has its own, all at the same address, and it ends with its match.
    void sign_in_again(const char *why);

    // The game made a connection to this port (host order). Its sign in and Theater connections are kept for the
    // next switch.
    void note_connect(std::uint32_t socket, std::uint16_t port, Clock::time_point now = Clock::now());
    // The game closed a connection.
    void note_close(std::uint32_t socket);
    // The connection to Theater stands, as far as the game knows. True too before the first one.
    bool connected() const { return !theater_at_.load() || theater_socket_.load() != 0; }
    // The connections to end for a switch: once after each switch, else empty. `asked` says that a switch waits.
    std::vector<std::uint32_t> take_connections(bool *asked);

    // Signed in again since the last switch, for more than two seconds. True when there was no switch.
    bool ready(Clock::time_point now = Clock::now()) const;
    // A switch in the last 20 seconds, or in the last 20 seconds a sign in that came within two minutes of one.
    bool switched_lately(Clock::time_point now = Clock::now()) const;
    // Seconds since the last switch while the game has not reached Theater since. -1 when no switch waits for it.
    // `mark` names the switch.
    double sign_in_wait(std::int64_t *mark, Clock::time_point now = Clock::now()) const;

private:
    std::atomic<std::uint32_t> host_{0};
    std::atomic<bool> cut_pending_{false};
    std::atomic<std::int64_t> switched_at_{0}; // ticks of Clock, 0 for never
    std::atomic<std::int64_t> theater_at_{0};
    std::atomic<std::uint32_t> theater_socket_{0};
    std::mutex mutex_;
    std::set<std::uint32_t> sockets_;
};

OnlineBackend &online_backend();

// The backend of Reborn's settings (bf_online_host, BF_ONLINE_HOST, BF_ONLINE_PORT), for the XNet group.
bf::net::xnet::OnlineConfig &online_config();

// A backend on this PC with ports of its own (BF_BACKEND_PORTS=<sign in port>, Theater 5 above it, the registry 9
// above it): where a connect to 127.x at one of the three known ports goes. Address and port in network order. Any
// other port comes back as it is.
std::uint16_t moved_backend_port(std::uint32_t ip, std::uint16_t port);
// The same for a given sign in port. 0 is no move.
std::uint16_t moved_backend_port(int base, std::uint32_t ip, std::uint16_t port);

} // namespace bf::app
