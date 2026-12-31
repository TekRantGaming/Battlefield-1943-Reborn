// The guest memory side of WSARecvFrom and WSAGetOverlappedResult, as Reborn 0.4.8 answers them
// (`socket_overlapped.cpp`). ReXGlue's WSARecvFrom always fails and its WSAGetOverlappedResult is a stub, so
// DirtySock's UDP sockets (the client's VDP game socket among them) never received anything there (run join2).
//
// DirtySock's socket thread calls, per socket record:
//   WSARecvFrom(socket, &wsabuf, 1, &bytes, &flags, &from, &fromlen, &overlapped, 0)
//     0              data is in the buffer, bytes says how much
//     -1, error 997  WSA_IO_PENDING: it then waits for overlapped.hEvent with its other events
//   WSAGetOverlappedResult(socket, &overlapped, &bytes, wait 0, &flags)
//     1              done, bytes filled
//     0, error 996   WSA_IO_INCOMPLETE: still waiting
//
// Guest registers: r3 is the caller id, then the Winsock arguments from r4; WSARecvFrom's overlapped pointer
// is on the stack (layout::stack_args::ninth). This file reads and writes the guest structures; the host
// receive and the worker that completes a pending receive belong to the sockets task.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf::net {

struct GuestBuffer {
    uint32_t pointer = 0;
    uint32_t length = 0;
};

constexpr uint32_t max_wsabufs = 16;  // Reborn reads at most 16 buffers

// The guest's WSABUF array: `count` entries from `buffers`, at most 16.
std::vector<GuestBuffer> read_wsabufs(const uint8_t *base, uint32_t buffers, uint32_t count);

// The total length of the buffers.
size_t total_length(const std::vector<GuestBuffer> &buffers);

// Copies the first `length` bytes of `data` into the buffers in order, each filled before the next.
void scatter(uint8_t *base, const std::vector<GuestBuffer> &buffers, const uint8_t *data, size_t length);

// WSARecvFrom's overlapped pointer, read from the caller's frame at r1.
uint32_t recvfrom_overlapped(const uint8_t *base, uint32_t r1);

// The event handle of a guest WSAOVERLAPPED (0 when there is no overlapped).
uint32_t overlapped_event(const uint8_t *base, uint32_t overlapped);

// Marks a guest WSAOVERLAPPED done with `bytes`: status 0, bytes moved. The caller then sets the event.
void complete_overlapped(uint8_t *base, uint32_t overlapped, uint32_t bytes);

// WSARecvFrom that received at once: the byte count and the flags word (0), each when its pointer is set,
// and the overlapped completed. The caller sets the event and returns 0.
void recvfrom_done_now(uint8_t *base, uint32_t bytes_ptr, uint32_t flags_ptr, uint32_t overlapped, uint32_t bytes);

// WSAGetOverlappedResult for an overlapped that is not pending with us: the bytes the overlapped says, flags
// 0, result 1.
void overlapped_result_from_guest(uint8_t *base, uint32_t overlapped, uint32_t bytes_ptr, uint32_t flags_ptr);

// WSAGetOverlappedResult for a finished receive: `bytes`, flags 0, result 1.
void overlapped_result_done(uint8_t *base, uint32_t bytes_ptr, uint32_t flags_ptr, uint32_t bytes);

}  // namespace bf::net
