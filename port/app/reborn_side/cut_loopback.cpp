// A VPN that lets nothing pass inside the PC but 127.0.0.1, for a test, in the developers' build alone.
// BF_DEV_LOOPBACK_CUT=1: a datagram of this program to any other address of 127.x is gone without an error, a connection
// to one is refused, as PIA for Windows does it (measured on 26 December 2026). Nothing of the PC changes. A match's server gets
// the variable too (patches/0093). The addresses of our own tests, 127.43.x, stay open (scripts/r2d/game_test.py).
//
// Windows: through the import table of the program, as slow_disk.cpp. Linux: the program's own sendto and connect stand
// before the C library's.
#if defined(BF_REBORN_LAYER) && defined(BF_DEV_TOOLS)

#include <bf/reborn/log.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <format>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <dlfcn.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace
{

bool is_cut(const sockaddr *to)
{
    if (!to || to->sa_family != AF_INET)
        return false;
    const std::uint32_t host = ntohl(reinterpret_cast<const sockaddr_in *>(to)->sin_addr.s_addr);
    if (host >> 24 != 127 || host == 0x7F000001 || (host >> 16 & 255) == 43)
        return false;
    static std::atomic<bool> told{false};
    if (!told.exchange(true))
        REXLOG_WARN("BF_DEV_LOOPBACK_CUT: nothing gets to 127.{}.{}.{}", host >> 16 & 255, host >> 8 & 255, host & 255);
    return true;
}

} // namespace

#if defined(_WIN32)
namespace
{

decltype(&::sendto) g_sendto = nullptr;
decltype(&::WSASendTo) g_wsa_sendto = nullptr;
decltype(&::connect) g_connect = nullptr;

int WSAAPI cut_sendto(SOCKET s, const char *bytes, int size, int flags, const sockaddr *to, int length)
{
    return is_cut(to) ? size : g_sendto(s, bytes, size, flags, to, length);
}

int WSAAPI cut_wsa_sendto(SOCKET s, WSABUF *parts, DWORD count, DWORD *sent, DWORD flags, const sockaddr *to, int length,
                          WSAOVERLAPPED *later, LPWSAOVERLAPPED_COMPLETION_ROUTINE done)
{
    if (!is_cut(to) || later)
        return g_wsa_sendto(s, parts, count, sent, flags, to, length, later, done);
    DWORD size = 0;
    for (DWORD i = 0; i < count; ++i)
        size += parts[i].len;
    if (sent)
        *sent = size;
    return 0;
}

int WSAAPI cut_connect(SOCKET s, const sockaddr *to, int length)
{
    if (!is_cut(to))
        return g_connect(s, to, length);
    WSASetLastError(WSAEACCES);
    return SOCKET_ERROR;
}

// Winsock's calls have numbers in place of names in the table, so the address says which one it is.
void turn(const void *from, void *to)
{
    auto *const base = reinterpret_cast<std::uint8_t *>(GetModuleHandleW(nullptr));
    const auto *const nt =
        reinterpret_cast<const IMAGE_NT_HEADERS *>(base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY &table = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT];
    auto **const calls = reinterpret_cast<void **>(base + table.VirtualAddress);
    for (std::size_t i = 0; from && i < table.Size / sizeof(void *); ++i)
    {
        DWORD before = 0;
        if (calls[i] != from || !VirtualProtect(&calls[i], sizeof(void *), PAGE_READWRITE, &before))
            continue;
        calls[i] = to;
        VirtualProtect(&calls[i], sizeof(void *), before, &before);
    }
}

template <class Call> void take(const char *name, Call &was, Call now)
{
    void *const from = reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ws2_32.dll"), name));
    was = reinterpret_cast<Call>(from);
    turn(from, reinterpret_cast<void *>(now));
}

const bool g_cut = [] {
    if (!std::getenv("BF_DEV_LOOPBACK_CUT") || !GetModuleHandleW(L"ws2_32.dll"))
        return false;
    take("sendto", g_sendto, &cut_sendto);
    take("WSASendTo", g_wsa_sendto, &cut_wsa_sendto);
    take("connect", g_connect, &cut_connect);
    return true;
}();

} // namespace
#else
namespace
{

bool cuts()
{
    static const bool on = std::getenv("BF_DEV_LOOPBACK_CUT") != nullptr;
    return on;
}

} // namespace

extern "C" ssize_t sendto(int s, const void *bytes, size_t size, int flags, const sockaddr *to, socklen_t length)
{
    static const auto real = reinterpret_cast<decltype(&::sendto)>(dlsym(RTLD_NEXT, "sendto"));
    return cuts() && is_cut(to) ? ssize_t(size) : real(s, bytes, size, flags, to, length);
}

extern "C" int connect(int s, const sockaddr *to, socklen_t length)
{
    static const auto real = reinterpret_cast<decltype(&::connect)>(dlsym(RTLD_NEXT, "connect"));
    if (!cuts() || !is_cut(to))
        return real(s, to, length);
    errno = EACCES;
    return -1;
}
#endif

#endif
