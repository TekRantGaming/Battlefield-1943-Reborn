// See online_backend.h.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv, for the backend's variables
#endif

#include "online_backend.h"

#include <cstdlib>
#include <string_view>

#include <bf/runtime/log.h>

#include "platform/net/sockets/host_net.h"
#include "reborn_net.h"

#if !defined(_WIN32)
#include <netdb.h> // getaddrinfo
#endif

namespace
{

using bf::runtime::LogLevel;

std::string online_setting()
{
    auto *fn = bf::app::reborn_net().online_host;
    return fn ? fn() : std::string();
}

const char *environment(const char *name)
{
    return std::getenv(name);
}

bool resolve_name(const std::string &name, std::uint32_t *host)
{
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa); // counted: harmless when it is started already (Reborn)
#endif
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    if (getaddrinfo(name.c_str(), nullptr, &hints, &found) != 0 || !found)
        return false;
    *host = ntohl(reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(found);
    return true;
}

void online_log(bool info, const std::string &text)
{
    bf::runtime::write_log(info ? LogLevel::info : LogLevel::warn, "{}", std::string_view(text));
}

// Reborn's ResolveHost: 127.0.0.1 when the text is empty or its name is not found.
std::uint32_t address_of(const std::string &text)
{
    std::uint32_t host = 0;
    if (bf::net::xnet::OnlineConfig::parse_dotted(text, &host))
        return host;
    if (!text.empty() && resolve_name(text, &host))
    {
        bf::runtime::write_log(LogLevel::info, "BF online: the backend {} is {}.{}.{}.{}", std::string_view(text),
                               host >> 24, (host >> 16) & 255, (host >> 8) & 255, host & 255);
        return host;
    }
    bf::runtime::write_log(LogLevel::warn, "BF online: the backend '{}' was not found, using 127.0.0.1",
                           std::string_view(text));
    return 0x7F000001u;
}

std::int64_t ticks(bf::app::OnlineBackend::Clock::time_point time)
{
    return time.time_since_epoch().count();
}

template <typename Duration>
std::int64_t ticks(Duration duration)
{
    return std::chrono::duration_cast<bf::app::OnlineBackend::Clock::duration>(duration).count();
}

} // namespace

namespace bf::app
{

bf::net::xnet::OnlineConfig &online_config()
{
    static bf::net::xnet::OnlineConfig config(&online_setting, &environment, &resolve_name, &online_log);
    return config;
}

OnlineBackend &online_backend()
{
    static OnlineBackend backend;
    return backend;
}

std::uint32_t OnlineBackend::host()
{
    const std::uint32_t switched = switched_host();
    return switched ? switched : online_config().host();
}

void OnlineBackend::switch_to(const std::string &host)
{
    const std::uint32_t to = address_of(host), from = this->host();
    if (to == from)
        return;
    host_.store(to, std::memory_order_release);
    switched_at_ = ticks(Clock::now());
    cut_pending_ = true;
    bf::runtime::write_log(LogLevel::info,
                           "BF online: switching backends without a restart ({}.{}.{}.{} to {}), the game signs in "
                           "again",
                           from >> 24, (from >> 16) & 255, (from >> 8) & 255, from & 255, std::string_view(host));
}

void OnlineBackend::sign_in_again(const char *why)
{
    switched_at_ = ticks(Clock::now());
    cut_pending_ = true;
    bf::runtime::write_log(LogLevel::info, "BF online: the game signs in anew ({})", std::string_view(why));
}

void OnlineBackend::note_close(std::uint32_t socket)
{
    std::uint32_t theater = socket;
    if (socket && theater_socket_.compare_exchange_strong(theater, 0))
        bf::runtime::write_log(LogLevel::info, "BF online: the connection to Theater has ended");
}

void OnlineBackend::note_connect(std::uint32_t socket, std::uint16_t port, Clock::time_point now)
{
    if (port != kSignInPort && port != kTheaterPort)
        return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sockets_.insert(socket);
    }
    if (port == kTheaterPort)
    {
        theater_socket_ = socket;
        theater_at_ = ticks(now);
    }
}

std::vector<std::uint32_t> OnlineBackend::take_connections(bool *asked)
{
    *asked = cut_pending_.load(std::memory_order_relaxed) && cut_pending_.exchange(false);
    if (!*asked)
        return {};
    std::lock_guard<std::mutex> lock(mutex_);
    // A connection to Theater made since the switch was asked for ends here too, so it is no sign in after it.
    if (theater_at_.load() > switched_at_.load())
        switched_at_ = theater_at_.load();
    std::vector<std::uint32_t> out(sockets_.begin(), sockets_.end());
    sockets_.clear();
    return out;
}

bool OnlineBackend::ready(Clock::time_point now) const
{
    const std::int64_t switched = switched_at_.load(), theater = theater_at_.load();
    if (!switched)
        return true;
    return theater > switched && ticks(now) - theater > ticks(std::chrono::seconds(2));
}

bool OnlineBackend::switched_lately(Clock::time_point now) const
{
    const std::int64_t switched = switched_at_.load(), theater = theater_at_.load();
    const bool signed_in = theater > switched && theater - switched < ticks(std::chrono::minutes(2));
    const std::int64_t last = signed_in ? theater : switched;
    return switched && ticks(now) - last < ticks(std::chrono::seconds(20));
}

double OnlineBackend::sign_in_wait(std::int64_t *mark, Clock::time_point now) const
{
    const std::int64_t switched = switched_at_.load(), theater = theater_at_.load();
    if (mark)
        *mark = switched;
    if (!switched || theater > switched)
        return -1;
    return std::chrono::duration<double>(Clock::duration(ticks(now) - switched)).count();
}

std::uint16_t moved_backend_port(int base, std::uint32_t ip, std::uint16_t port)
{
    if (!base || (ntohl(ip) >> 24) != 127)
        return port;
    switch (ntohs(port))
    {
    case OnlineBackend::kSignInPort:
        return htons(static_cast<std::uint16_t>(base));
    case OnlineBackend::kTheaterPort:
        return htons(static_cast<std::uint16_t>(base + 5));
    case OnlineBackend::kRegistryPort:
        return htons(static_cast<std::uint16_t>(base + 9));
    default:
        return port;
    }
}

std::uint16_t moved_backend_port(std::uint32_t ip, std::uint16_t port)
{
    static const int base = []
    {
        const char *text = std::getenv("BF_BACKEND_PORTS");
        const int value = text && *text ? std::atoi(text) : 0;
        return value > 1023 && value < 65526 && value != OnlineBackend::kSignInPort ? value : 0;
    }();
    return moved_backend_port(base, ip, port);
}

} // namespace bf::app
