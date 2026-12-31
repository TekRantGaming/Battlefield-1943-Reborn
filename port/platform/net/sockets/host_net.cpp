// See host_net.h.

#include "host_net.h"

#include <algorithm>
#include <cerrno>

#include "../common/wsa_error.h"

#if !defined(_WIN32)
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <chrono>
#endif

namespace bf::net::sockets {

int native_close(NativeSocket s)
{
#if defined(_WIN32)
    return closesocket(s);
#else
    return close(s);
#endif
}

int native_ioctl(NativeSocket s, uint32_t cmd, uint8_t *arg)
{
#if defined(_WIN32)
    return ioctlsocket(s, static_cast<long>(cmd), reinterpret_cast<u_long *>(arg));
#else
    // ReXGlue's src/core/socket_posix.cpp, written again.
    constexpr uint32_t winsock_fionbio = 0x8004667E;   // _IOW('f', 126, u_long)
    constexpr uint32_t winsock_fionread = 0x4004667F;  // _IOR('f', 127, u_long)
    switch (cmd) {
    case winsock_fionbio: {
        const bool on = arg && (arg[0] | arg[1] | arg[2] | arg[3]) != 0;
        const int flags = fcntl(s, F_GETFL, 0);
        if (flags < 0)
            return -1;
        return fcntl(s, F_SETFL, on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK));
    }
    case winsock_fionread: {
        int available = 0;
        if (ioctl(s, FIONREAD, &available) < 0)
            return -1;
        if (arg) {
            const uint32_t value = static_cast<uint32_t>(available);
            arg[0] = uint8_t(value >> 24);
            arg[1] = uint8_t(value >> 16);
            arg[2] = uint8_t(value >> 8);
            arg[3] = uint8_t(value);
        }
        return 0;
    }
    default:
        return ioctl(s, cmd, arg);
    }
#endif
}

uint32_t host_socket_error()
{
#if defined(_WIN32)
    return static_cast<uint32_t>(WSAGetLastError());
#else
    return wsa_error_from_errno(errno);
#endif
}

uint32_t host_send_error([[maybe_unused]] NativeSocket s)
{
#if !defined(_WIN32)
    if (errno == EPIPE) {
        sockaddr_storage peer{};
        socklen_t size = sizeof(peer);
        return ::getpeername(s, reinterpret_cast<sockaddr *>(&peer), &size) == 0 ? wsa::eshutdown : wsa::enotconn;
    }
#endif
    return host_socket_error();
}

void native_no_delay(NativeSocket s)
{
    const int on = 1;
    ::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&on), sizeof(on));
}

void native_set_nonblocking(NativeSocket s, bool on)
{
#if defined(_WIN32)
    u_long value = on ? 1 : 0;
    ioctlsocket(s, FIONBIO, &value);
#else
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags >= 0)
        fcntl(s, F_SETFL, on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK));
#endif
}

int native_wait(std::vector<NativeWait> &sockets, int64_t timeout_us)
{
    int answers = 0;
#if defined(_WIN32)
    fd_set read, write, except;
    FD_ZERO(&read);
    FD_ZERO(&write);
    FD_ZERO(&except);
    for (const NativeWait &w : sockets) {
        if (w.read)
            FD_SET(w.socket, &read);
        if (w.write)
            FD_SET(w.socket, &write);
        if (w.except)
            FD_SET(w.socket, &except);
    }
    timeval time{};
    time.tv_sec = static_cast<long>(timeout_us / 1000000);
    time.tv_usec = static_cast<long>(timeout_us % 1000000);
    if (::select(0, &read, &write, &except, timeout_us < 0 ? nullptr : &time) == SOCKET_ERROR)
        return -1;
    for (NativeWait &w : sockets) {
        w.can_read = w.read && FD_ISSET(w.socket, &read);
        w.can_write = w.write && FD_ISSET(w.socket, &write);
        w.is_except = w.except && FD_ISSET(w.socket, &except);
        answers += w.can_read + w.can_write + w.is_except;
    }
#else
    std::vector<pollfd> polls;
    polls.reserve(sockets.size());
    for (const NativeWait &w : sockets)
        polls.push_back({w.socket,
                         short((w.read ? POLLIN : 0) | (w.write ? POLLOUT : 0) | (w.except ? POLLPRI : 0)), 0});
    const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(std::max<int64_t>(timeout_us, 0));
    int ready;
    for (;;) {
        int64_t left_ms = -1;
        if (timeout_us >= 0) {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(end - std::chrono::steady_clock::now());
            left_ms = std::clamp<int64_t>(left.count(), 0, 0x7FFFFFFF);
        }
        ready = ::poll(polls.data(), static_cast<nfds_t>(polls.size()), static_cast<int>(left_ms));
        if (ready >= 0 || errno != EINTR)
            break;
    }
    if (ready < 0)
        return -1;
    for (size_t i = 0; i < sockets.size(); ++i) {
        NativeWait &w = sockets[i];
        const short got = polls[i].revents;
        w.can_read = w.read && (got & (POLLIN | POLLHUP | POLLERR));
        w.can_write = w.write && (got & POLLOUT);
        w.is_except = w.except && (got & (POLLPRI | POLLERR));
        answers += w.can_read + w.can_write + w.is_except;
    }
#endif
    return answers;
}

}  // namespace bf::net::sockets
