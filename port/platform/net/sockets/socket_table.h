// The socket table of the sockets group (task T-0049): host sockets by guest handle.
//
// ReXGlue keeps each socket as a kernel object (`XSocket`, handles from 0xF8000004 upward, docs/platform-net.md
// design rule 5). Ours are plain records here, with handles from our own block of the range of
// port/platform/core/README.md, so a call that takes a socket handle needs one lookup and nothing of
// ReXGlue's object table. A handle is never 0 and never 0xFFFFFFFF (the game's INVALID_SOCKET).
//
// The block: 0xF7800000 to 0xF7FFFFFC, the upper half of the block the README keeps for the time group's timers
// (0xF7000000 to 0xF7FFFFFC), which have not moved yet. The README lists no block for the net groups; this choice
// and the reason are in README.md here and in proposal swarm/proposed/T-0049-1.md.
//
// Handles are given in rising order and wrap at the end of the block, skipping any still in use, so a closed
// socket's handle comes back only after about two million other sockets. A stale handle (a double close) then
// finds nothing and gets WSAENOTSOCK, where ReXGlue's table gives the freed slot to the next kernel object of any
// kind (Reborn's run ded5: the FESL socket's handle came back as a thread).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>

#include "host_net.h"

namespace bf::net::sockets {

// One socket. closesocket ends the calls that other threads are in on it, and the host socket goes: on Windows at once,
// which is what ends them there, on Linux with the last of them (a close alone would leave them waiting, so a shutdown
// ends them). A record that is dropped without closesocket (accept without a free handle) closes its own.
struct SocketRecord {
    SocketRecord() = default;
    SocketRecord(const SocketRecord &) = delete;
    SocketRecord &operator=(const SocketRecord &) = delete;
    ~SocketRecord()
    {
        if (open)
            native_close(native);
    }
    // The host socket, once made.
    void take(NativeSocket s)
    {
        native = s;
        open = true;
    }
    // Ends the calls that are in it (closesocket).
    void end_calls();

    NativeSocket native{};
    std::atomic<bool> open{false};         // `native` is a socket of ours to close
    std::atomic<bool> closed{false};       // closesocket was called: a call still in it ends with WSAEINTR
    std::atomic<bool> nonblocking{false};  // the guest's FIONBIO
    std::atomic<bool> bound{false};        // it was seen to have a port (Linux, unbound_datagram)
    uint32_t family = 0;                   // the guest's af (2)
    uint32_t type = 0;                     // 1 stream, 2 datagram
    uint32_t protocol = 0;                 // the guest's protocol: 0, 6, 17 or 254 (VDP, a UDP socket on the host)
    bool secure = true;                    // ReXGlue's flag; setsockopt 0x5801 or 0x5802 clears it, nothing reads it
};

class SocketTable {
public:
    static constexpr uint32_t first_handle = 0xF7800000u;
    static constexpr uint32_t last_handle = 0xF7FFFFFCu;
    static constexpr uint32_t capacity = (last_handle - first_handle) / 4 + 1;

    // Whether the handle is in our block (it may be free).
    static constexpr bool in_block(uint32_t handle)
    {
        return handle >= first_handle && handle <= last_handle && (handle & 3) == 0;
    }

    // A new handle for the record, or 0 when every handle of the block is in use.
    uint32_t insert(std::shared_ptr<SocketRecord> record);

    // The record of a live handle, or nothing.
    std::shared_ptr<SocketRecord> find(uint32_t handle);

    // Takes the handle out of the table and gives its record (nothing when it was not live).
    std::shared_ptr<SocketRecord> remove(uint32_t handle);

    size_t size();

    // For the tests: the next handle the table will try.
    void set_next_for_test(uint32_t handle);

private:
    std::mutex mutex_;
    std::map<uint32_t, std::shared_ptr<SocketRecord>> records_;
    uint32_t next_ = first_handle;
};

}  // namespace bf::net::sockets
