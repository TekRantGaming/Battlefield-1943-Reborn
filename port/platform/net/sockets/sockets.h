// The sockets group (task T-0049): our answers to the game's 31 socket and Winsock imports, on guest memory, with
// no ReXGlue in this file. port/app/src/bind_sockets.cpp binds them to the game's imports. tests/sockets_tests.cpp drives
// them on a host buffer against loopback sockets.
//
// Each answer is the one Reborn 0.4.8.12 gives: SDK 0.12's (`src/xam/xam_net.cpp`, `src/xam/socket_object.cpp`) with
// Reborn's own rules for the addresses (`bf/src/socket_fixes.cpp`). README.md lists every entry and what differs.
//
// What the kernel owns stays behind `Platform`: the thread's last error, the Winsock events and their waits, the
// NT status table, ReXGlue's guest time scale, and the Reborn settings and functions the socket calls use.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include "../common/sender_filter.h"
#include "socket_table.h"

namespace bf::net::sockets {

// The guest registers an import reads and writes. r3 comes back as the import leaves it: an entry that does not
// set a result (WSASetLastError, the stubs) leaves the caller's r3 as it was, as ReXGlue does.
struct Regs {
    uint64_t r3 = 0;
    uint32_t r4 = 0, r5 = 0, r6 = 0, r7 = 0, r8 = 0, r9 = 0, r10 = 0;
    uint32_t r1 = 0;   // the guest stack: arguments past the eighth (layout::stack_args)
    uint32_t r13 = 0;  // the guest's processor control region
    uint32_t lr = 0;   // the guest caller, for the trace
    uint32_t r3_32() const { return static_cast<uint32_t>(r3); }
};

class Platform {
public:
    virtual ~Platform() = default;

    // The calling guest thread's last error (GetLastError, WSAGetLastError read the same word).
    virtual uint32_t last_error(const Regs &regs) = 0;
    virtual void set_last_error(const Regs &regs, uint32_t code) = 0;

    // Winsock events, kernel objects of the sync group or of ReXGlue (design rule 6). Each returns what the kernel
    // returns: a handle (0 on failure) or an NT status.
    virtual uint32_t create_event(Regs &regs) = 0;                   // manual reset, not signaled
    virtual uint32_t close_event(Regs &regs, uint32_t handle) = 0;   // release the handle
    virtual uint32_t set_event(Regs &regs, uint32_t handle) = 0;     // NtSetEvent(handle, 0)
    virtual uint32_t reset_event(Regs &regs, uint32_t handle) = 0;   // NtClearEvent(handle)
    // Sets an overlapped receive's event from the host worker thread (Reborn's SetGuestEvent).
    virtual void signal_event_from_host(uint32_t handle) = 0;
    // NtWaitForMultipleObjectsEx(count, handles at `events`, wait type, mode, alertable, timeout): `ticks` is
    // null for no timeout, else the 100 ns count as the kernel takes it (negative: relative).
    virtual uint32_t wait_events(Regs &regs, uint32_t count, uint32_t events, uint32_t wait_type, uint32_t wait_mode,
                                 uint32_t alertable, const uint64_t *ticks) = 0;
    // RtlNtStatusToDosError.
    virtual uint32_t dos_error(uint32_t status) = 0;

    // ReXGlue's `Clock::ScaleGuestDurationTimeval` (select's timeout).
    virtual void scale_timeval(int32_t &seconds, int32_t &micros) = 0;

    // Reborn: a dedicated server (`server`) or the setting `bf_net_only_from_server` off accepts every sender.
    virtual bool accept_all_senders() = 0;
    // Reborn's private_match.cpp: a match this PC hosts, reached through 127.0.0.1.
    virtual bool self_hosted_send(uint32_t &ip, uint16_t port) = 0;
    virtual bool self_hosted_receive(uint32_t &ip, uint16_t port) = 0;

    // The thread of a receive that waits. Throws std::system_error when the PC gives no more threads.
    virtual std::thread begin_thread(std::function<void()> run) { return std::thread(std::move(run)); }

    virtual void log(const std::string &line) = 0;
    virtual void warn(const std::string &line) = 0;
    // For the guest stack in the trace: whether `size` bytes at `address` can be read.
    virtual bool guest_readable(const uint8_t *base, uint32_t address, uint32_t size) = 0;
};

// What the environment asks for, read once (Reborn's variables, and ours for the trace).
struct Config {
    bool loopback_only = false;       // BF_LOOPBACK_ONLY=1: a bind to every interface goes to `loopback`
    uint32_t loopback = 0x7F000001u;  // BF_LOOPBACK_ADDR, host order
    bool trace = false;               // BF_NET_TRACE: Reborn's trace lines of the data calls
    bool dump = false;                // BF_NET_DUMP: whole datagrams in those lines
    bool trace_calls = false;         // BF_NET_SOCKETS_TRACE: one line for every call of every entry
    bool dev_sends = false;           // BF_DEV_SENDS (developer builds): sends per address every 5 s
    bool count_log = true;            // a line at the 1st, 10th, 100th ... call of each entry
};

Config config_from_environment(bool developer_build);

// The 31 imports, in the order of data/platform.tsv.
enum class Entry : int {
    WSAStartup, WSACleanup, socket, closesocket, shutdown, ioctlsocket, setsockopt, getsockopt, getsockname,
    getpeername, bind, connect, listen, accept, select, WSAGetOverlappedResult, recv, WSARecv, recvfrom,
    WSARecvFrom, send, sendto, inet_addr, WSAGetLastError, WSASetLastError, WSACreateEvent, WSACloseEvent,
    WSASetEvent, WSAResetEvent, WSAWaitForMultipleEvents, WSAFDIsSet, count
};
constexpr int entry_count = static_cast<int>(Entry::count);
const char *entry_name(Entry e);  // the import's name without NetDll_ (`__WSAFDIsSet` for WSAFDIsSet)

class Sockets {
public:
    Sockets(Platform &platform, const Config &config);
    ~Sockets();
    Sockets(const Sockets &) = delete;
    Sockets &operator=(const Sockets &) = delete;

    // One import call: the registers in, r3 out. `base` is the host address of guest address 0.
    void call(Entry e, Regs &regs, uint8_t *base);

    SocketTable &table() { return table_; }
    SenderFilter &filter() { return filter_; }
    uint64_t calls(Entry e) const { return calls_[static_cast<int>(e)].load(); }
    size_t pending_receives();  // overlapped receives the worker holds
    size_t receive_threads();   // receive workers running, one for each socket with a receive that waited

private:
    void wsa_startup(Regs &r, uint8_t *base);
    void socket(Regs &r);
    void closesocket(Regs &r);
    void shutdown(Regs &r);
    void ioctlsocket(Regs &r, uint8_t *base);
    void setsockopt(Regs &r, uint8_t *base);
    void getsockopt(Regs &r, uint8_t *base);
    void socket_name(Regs &r, uint8_t *base, bool peer);
    void bind(Regs &r, uint8_t *base);
    void connect(Regs &r, uint8_t *base);
    void listen(Regs &r);
    void accept(Regs &r, uint8_t *base);
    void select(Regs &r, uint8_t *base);
    void overlapped_result(Regs &r, uint8_t *base);
    void recv(Regs &r, uint8_t *base);
    void recvfrom(Regs &r, uint8_t *base);
    void wsa_recvfrom(Regs &r, uint8_t *base);
    void send(Regs &r, uint8_t *base);
    void sendto(Regs &r, uint8_t *base);
    void inet_addr(Regs &r, uint8_t *base);
    void wait_events(Regs &r, uint8_t *base);
    void fd_is_set(Regs &r, uint8_t *base);

    void receive_loop(uint32_t socket, NativeSocket native, const bool &ended);
    void end_receives(uint32_t socket);
    bool sender_allowed(uint32_t ip, uint16_t port);
    void not_socket(Regs &r, uint32_t error);
    void trace_result(const char *name, uint32_t socket, uint32_t length, const std::string &extra, uint32_t result,
                      uint32_t error);
    void count(Entry e);

    struct Worker;
    Platform &platform_;
    Config config_;
    SocketTable table_;
    SenderFilter filter_;
    std::unique_ptr<Worker> worker_;
    std::atomic<uint64_t> calls_[entry_count];
    std::atomic<int> traced_lines_{0};
    std::atomic<int> stacks_{0};
};

}  // namespace bf::net::sockets
