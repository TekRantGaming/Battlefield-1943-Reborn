// The host's sockets, in one place for the sockets group (task T-0049).
//
// Windows: Winsock 2 (ws2_32). Linux: the BSD socket calls. The rest of the group sees only the names below, so
// the host differences stay here: the native socket type, closing, the ioctl that ReXGlue's runtime makes, the wait for
// a set of sockets, and the host error turned into the Winsock code the guest reads.
#pragma once

#include <cstdint>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS  // inet_addr, as ReXGlue uses it
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#endif

namespace bf::net::sockets {

#if defined(_WIN32)
using NativeSocket = SOCKET;
using native_socklen = int;
#else
using NativeSocket = int;
using native_socklen = socklen_t;
#endif

// ReXGlue keeps a host socket as a 64 bit value and takes -1 as "none" (`XSocket::native_handle_`).
constexpr uint64_t no_native_socket = ~uint64_t(0);

inline bool native_valid(NativeSocket s)
{
    return static_cast<uint64_t>(s) != no_native_socket && static_cast<int64_t>(s) != -1;
}

// `rex::net::socket_close`: closesocket on Windows, close on Linux. Returns 0 on success.
int native_close(NativeSocket s);

// `rex::net::socket_ioctl` as ReXGlue has it on each host. Windows: ioctlsocket with the guest's command and the
// guest's argument word as it is (FIONBIO works in either byte order, FIONREAD would write a host order count).
// Linux: FIONBIO through fcntl, FIONREAD written big endian, any other command passed to ioctl as it is.
int native_ioctl(NativeSocket s, uint32_t cmd, uint8_t *arg);

// The last host socket error as a Winsock code. Windows: WSAGetLastError. Linux: errno through wsa_error_from_errno.
uint32_t host_socket_error();

// The same right after a failed send: Linux says EPIPE both for a connection that ended and for a socket that never had
// one, Winsock tells them apart (SDK 0.12's SetSendError).
uint32_t host_send_error(NativeSocket s);

// Whether a connection's data goes out at once, also in small pieces (TCP_NODELAY): SDK 0.12 sets it for every stream
// socket, made or accepted, as the console's network has it.
void native_no_delay(NativeSocket s);

// Blocking or not, as the guest's FIONBIO sets it. A Winsock socket that accept makes has the listener's, a Linux one
// has not.
void native_set_nonblocking(NativeSocket s, bool on);

// One socket to wait for, and what came of it.
struct NativeWait {
    NativeSocket socket{};
    bool read = false, write = false, except = false;                    // asked
    bool can_read = false, can_write = false, is_except = false;         // the answer
};

// Waits until one of the sockets is ready, `timeout_us` at most (below 0: for ever). The number of answers, 0 when the
// time is over, or -1 with the host's error. Windows: select. Linux: poll with the rules of SDK 0.12's PollSockets,
// where a connection that failed is an exception, as Winsock has it; select there would call it writable, and could not
// take a descriptor of 1024 or more.
int native_wait(std::vector<NativeWait> &sockets, int64_t timeout_us);

}  // namespace bf::net::sockets
