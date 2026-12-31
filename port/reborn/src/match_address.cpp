#include <bf/reborn/match_address.h>

#include <bf/reborn/log.h>

#include <chrono>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace
{

#if defined(_WIN32)
using Socket = SOCKET;
using Length = int;
constexpr Socket kNone = INVALID_SOCKET;
constexpr std::uint16_t kShiftHere = 0;
#else
using Socket = int;
using Length = socklen_t;
constexpr Socket kNone = -1;
constexpr std::uint16_t kShiftHere = 30000; // ports below 1024 need root there (private_match.h, kHostPortShift)
#endif

constexpr std::uint32_t kPlayers = 0x7F000001; // 127.0.0.1
constexpr std::uint16_t kGamePort = 1003;
constexpr int kTries = 3;
constexpr auto kPatience = std::chrono::milliseconds(100); // for each try

sockaddr_in address_of(std::uint32_t host, std::uint16_t port)
{
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_port = htons(port);
    at.sin_addr.s_addr = htonl(host);
    return at;
}

// A socket for datagrams on an address of this PC that nobody else has. It ends with its name.
struct Bound
{
    Socket socket = kNone;
    bool good = false;

    Bound(std::uint32_t host, std::uint16_t port)
    {
        socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket == kNone)
            return;
#if defined(_WIN32)
        const BOOL alone = TRUE;
        setsockopt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&alone), sizeof(alone));
#endif
        const sockaddr_in at = address_of(host, port);
        good = bind(socket, reinterpret_cast<const sockaddr *>(&at), sizeof(at)) == 0;
    }
    ~Bound()
    {
        if (socket == kNone)
            return;
#if defined(_WIN32)
        closesocket(socket);
#else
        close(socket);
#endif
    }
    Bound(const Bound &) = delete;
    Bound &operator=(const Bound &) = delete;
};

bool port_is_free(std::uint16_t port)
{
    return Bound(kPlayers, port).good;
}

} // namespace

namespace bf::reborn
{

bool (*testing::comes_back)(std::uint32_t address) = datagram_comes_back;

bool datagram_comes_back(std::uint32_t address)
{
    const Bound to(address, 0), from(address, 0);
    if (to.socket == kNone || from.socket == kNone)
        return true; // no sockets at all: another address changes nothing
    sockaddr_in at{};
    Length length = sizeof(at);
    if (!to.good || !from.good || getsockname(to.socket, reinterpret_cast<sockaddr *>(&at), &length) != 0)
        return false;
#if !defined(_WIN32)
    if (to.socket >= FD_SETSIZE)
        return true;
#endif
    constexpr char kWord[] = "BF1943 asks itself";
    for (int i = 0; i < kTries; ++i)
    {
        sendto(from.socket, kWord, sizeof(kWord), 0, reinterpret_cast<const sockaddr *>(&at), sizeof(at));
        fd_set waits;
        FD_ZERO(&waits);
        FD_SET(to.socket, &waits);
        timeval time{};
        time.tv_usec = std::chrono::duration_cast<std::chrono::microseconds>(kPatience).count();
        if (select(int(to.socket) + 1, &waits, nullptr, nullptr, &time) <= 0)
            continue;
        char got[64] = {};
        if (recv(to.socket, got, sizeof(got), 0) == int(sizeof(kWord)) && !std::memcmp(got, kWord, sizeof(kWord)))
            return true;
    }
    return false;
}

MatchAddress match_address(const std::string &wanted)
{
    in_addr own{};
    if (const char *const asked = std::getenv("BF_MATCH_ADDRESS"); asked && inet_pton(AF_INET, asked, &own) == 1)
        return {asked};
    if (inet_pton(AF_INET, wanted.c_str(), &own) != 1 || testing::comes_back(ntohl(own.s_addr)))
        return {wanted};
    if (!testing::comes_back(kPlayers))
    {
        REXLOG_WARN("BF private match: this PC lets no datagram through to {}, and none to 127.0.0.1: another program "
                    "holds them back, and nobody will be able to join",
                    wanted);
        return {wanted};
    }
    // Ports that another server may hold already. A block has the 1,023 low ports and stays below 32768, where Linux
    // begins to give out ports of its own.
    for (const std::uint16_t shift : {kShiftHere, std::uint16_t(31024), std::uint16_t(28976), std::uint16_t(27952)})
        if (port_is_free(std::uint16_t(kGamePort + shift)))
        {
            REXLOG_WARN("BF private match: this PC lets no datagram through to {} (a VPN or a firewall?): our server takes "
                        "127.0.0.1, port {}",
                        wanted, kGamePort + shift);
            return {"127.0.0.1", std::uint16_t(shift == kShiftHere ? 0 : shift)};
        }
    REXLOG_WARN("BF private match: this PC lets no datagram through to {}, and no port of 127.0.0.1 is free", wanted);
    return {wanted};
}

} // namespace bf::reborn
