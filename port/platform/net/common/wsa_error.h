// Winsock error codes as the game reads them through WSAGetLastError, and the host's socket errors turned
// into them.
//
// On Windows the host's WSAGetLastError already gives these codes. On Linux errno is turned into them as SDK 0.12 of
// Reborn 0.4.8.12 does it (`src/base/socket_posix.cpp`, GetSocketError), one table for every call. Reborn 0.4.8 had
// two tables of its own, a shorter one for the receives.
#pragma once

#include <cstdint>

namespace bf::net {

namespace wsa {
constexpr uint32_t invalid_parameter = 87;  // ERROR_INVALID_PARAMETER
constexpr uint32_t io_incomplete = 996;     // WSA_IO_INCOMPLETE
constexpr uint32_t io_pending = 997;        // WSA_IO_PENDING
constexpr uint32_t eintr = 10004;
constexpr uint32_t ebadf = 10009;
constexpr uint32_t eacces = 10013;
constexpr uint32_t efault = 10014;
constexpr uint32_t einval = 10022;
constexpr uint32_t emfile = 10024;
constexpr uint32_t ewouldblock = 10035;
constexpr uint32_t ealready = 10037;
constexpr uint32_t enotsock = 10038;
constexpr uint32_t edestaddrreq = 10039;
constexpr uint32_t emsgsize = 10040;
constexpr uint32_t eprototype = 10041;
constexpr uint32_t enoprotoopt = 10042;
constexpr uint32_t eprotonosupport = 10043;
constexpr uint32_t esocktnosupport = 10044;
constexpr uint32_t eopnotsupp = 10045;
constexpr uint32_t epfnosupport = 10046;
constexpr uint32_t eafnosupport = 10047;
constexpr uint32_t eaddrinuse = 10048;
constexpr uint32_t eaddrnotavail = 10049;
constexpr uint32_t enetdown = 10050;
constexpr uint32_t enetunreach = 10051;
constexpr uint32_t enetreset = 10052;
constexpr uint32_t econnaborted = 10053;
constexpr uint32_t econnreset = 10054;
constexpr uint32_t enobufs = 10055;
constexpr uint32_t eisconn = 10056;
constexpr uint32_t enotconn = 10057;
constexpr uint32_t eshutdown = 10058;
constexpr uint32_t etoomanyrefs = 10059;
constexpr uint32_t etimedout = 10060;
constexpr uint32_t econnrefused = 10061;
constexpr uint32_t eloop = 10062;
constexpr uint32_t enametoolong = 10063;
constexpr uint32_t ehostdown = 10064;
constexpr uint32_t ehostunreach = 10065;
constexpr uint32_t ecancelled = 10103;      // WSAECANCELLED, 0x2777
}  // namespace wsa

// The result value of a failed socket call, as the guest's r3 holds it.
constexpr uint32_t socket_error = 0xFFFFFFFFu;

// errno to Winsock, SDK 0.12's table. Anything not listed is WSAEINVAL. A connect in progress (EINPROGRESS) is
// WSAEWOULDBLOCK, as Winsock says it: the game takes that one for "not yet" and any other for a failure.
uint32_t wsa_error_from_errno(int error);

}  // namespace bf::net
