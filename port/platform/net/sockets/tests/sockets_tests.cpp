// Host tests of the sockets group (task T-0049), without the game: our entries on a guest memory buffer against
// loopback UDP and TCP sockets of this host. Each check names the Reborn 0.4.8 or ReXGlue answer it holds the code
// to. Run: python -I port/platform/net/sockets/tests/run.py (Windows), python3 -I ... (Linux, WSL Ubuntu-24.04).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#endif

#include "../../common/guest.h"
#include "../../common/layout.h"
#include "../../common/wsa_error.h"
#include "../host_net.h"
#include "../sockets.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char *what, int line)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, what);
    }
}

#define CHECK(x) check((x), #x, __LINE__)

using namespace bf::net;
using namespace bf::net::sockets;

constexpr uint32_t status_success = 0;
constexpr uint32_t status_invalid_parameter = 0xC000000Du;  // ReXGlue's wait on a handle it does not know
constexpr uint32_t status_invalid_handle = 0xC0000008u;
constexpr uint32_t status_alerted = 0x101;
constexpr uint32_t status_timeout = 0x102;

// The kernel side for the tests: a last error per host thread, events, waits and a small status table.
class FakePlatform final : public Platform {
public:
    uint32_t last_error(const Regs &) override { return error_; }
    std::thread begin_thread(std::function<void()> run) override
    {
        if (no_threads)
            throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
        return Platform::begin_thread(std::move(run));
    }
    bool no_threads = false;
    void set_last_error(const Regs &, uint32_t code) override { error_ = code; }

    uint32_t create_event(Regs &) override
    {
        std::lock_guard lock(mutex_);
        const uint32_t h = next_event_;
        next_event_ += 4;
        events_[h] = false;
        return h;
    }
    uint32_t close_event(Regs &, uint32_t handle) override
    {
        std::lock_guard lock(mutex_);
        return events_.erase(handle) ? status_success : status_invalid_handle;
    }
    uint32_t set_event(Regs &, uint32_t handle) override { return signal(handle, true); }
    uint32_t reset_event(Regs &, uint32_t handle) override { return signal(handle, false); }
    void signal_event_from_host(uint32_t handle) override
    {
        host_signals.fetch_add(1);  // first: who waits for the event reads it at once
        signal(handle, true);
    }

    uint32_t wait_events(Regs &, uint32_t count, uint32_t events, uint32_t wait_type, uint32_t, uint32_t,
                         const uint64_t *ticks) override
    {
        waits.fetch_add(1);
        last_wait_type = wait_type;
        last_had_timeout = ticks != nullptr;
        if (ticks)
            last_ticks = *ticks;
        if (alert_once.exchange(false))
            return status_alerted;
        std::vector<uint32_t> handles;
        for (uint32_t i = 0; i < count; ++i)
            handles.push_back(load_be32(base, events + 4 * i));
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(ticks ? -static_cast<int64_t>(*ticks) / 10000 : 3600000);
        std::unique_lock lock(mutex_);
        for (;;) {
            bool all = true;
            for (uint32_t i = 0; i < count; ++i) {
                const auto it = events_.find(handles[i]);
                if (it == events_.end())
                    return status_invalid_parameter;
                if (it->second && wait_type == 1)
                    return i;
                all = all && it->second;
            }
            if (wait_type == 0 && all)
                return 0;
            if (wake_.wait_until(lock, deadline) == std::cv_status::timeout)
                return status_timeout;
        }
    }

    uint32_t dos_error(uint32_t status) override
    {
        switch (status) {
        case 0xC0000001u: return 31;
        case status_invalid_parameter: return 87;
        case status_invalid_handle: return 6;
        default: return 317;  // ERROR_MR_MID_NOT_FOUND, as ReXGlue for a status it does not list
        }
    }

    void scale_timeval(int32_t &, int32_t &) override {}
    bool accept_all_senders() override { return accept_all; }
    bool self_hosted_send(uint32_t &ip, uint16_t) override
    {
        if (!self_hosted_ip || ip != self_hosted_ip)
            return false;
        ip = loopback_ip();
        return true;
    }
    bool self_hosted_receive(uint32_t &ip, uint16_t) override
    {
        if (!self_hosted_ip || ip != loopback_ip())
            return false;
        ip = self_hosted_ip;
        return true;
    }
    void log(const std::string &line) override
    {
        std::lock_guard lock(log_mutex_);
        lines.push_back(line);
    }
    void warn(const std::string &line) override { log("WARN " + line); }
    bool guest_readable(const uint8_t *, uint32_t, uint32_t) override { return true; }

    bool logged(const std::string &part)
    {
        std::lock_guard lock(log_mutex_);
        for (const std::string &l : lines)
            if (l.find(part) != std::string::npos)
                return true;
        return false;
    }
    bool signaled(uint32_t handle)
    {
        std::lock_guard lock(mutex_);
        const auto it = events_.find(handle);
        return it != events_.end() && it->second;
    }
    static uint32_t loopback_ip()
    {
        const uint8_t b[4] = {127, 0, 0, 1};
        uint32_t ip;
        std::memcpy(&ip, b, 4);
        return ip;
    }

    uint8_t *base = nullptr;
    bool accept_all = false;
    uint32_t self_hosted_ip = 0;
    std::atomic<bool> alert_once{false};
    std::atomic<int> waits{0};
    std::atomic<int> host_signals{0};
    uint32_t last_wait_type = 0;
    bool last_had_timeout = false;
    uint64_t last_ticks = 0;
    std::vector<std::string> lines;

private:
    uint32_t signal(uint32_t handle, bool on)
    {
        {
            std::lock_guard lock(mutex_);
            const auto it = events_.find(handle);
            if (it == events_.end())
                return status_invalid_handle;
            it->second = on;
        }
        wake_.notify_all();
        return status_success;
    }

    thread_local static uint32_t error_;
    std::mutex mutex_, log_mutex_;
    std::condition_variable wake_;
    std::map<uint32_t, bool> events_;
    uint32_t next_event_ = 0xF8001000u;
};
thread_local uint32_t FakePlatform::error_ = 0;

// Guest memory: 1 MB, guest address 0 at the start. Areas used: strings 0x1000, sockaddrs 0x2000, lengths
// 0x3000, data 0x10000, fd_sets 0x20000, overlapped 0x30000, stack 0x40000.
struct Guest {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(0x100000, 0xEE);
    uint8_t *base() { return bytes.data(); }
};

constexpr uint32_t caller = 1;
constexpr uint64_t minus_one_32 = 0xFFFFFFFFull;
constexpr uint64_t minus_one_64 = ~0ull;

struct Env {
    Guest g;
    FakePlatform platform;
    Config config;
    Sockets *s = nullptr;
    explicit Env(Config c = {})
    {
        c.count_log = true;
        config = c;
        platform.base = g.base();
        s = new Sockets(platform, config);
    }
    ~Env() { delete s; }
    uint8_t *base() { return g.base(); }

    Regs call(Entry e, uint64_t r3, uint32_t r4 = 0, uint32_t r5 = 0, uint32_t r6 = 0, uint32_t r7 = 0,
              uint32_t r8 = 0, uint32_t r9 = 0, uint32_t r10 = 0)
    {
        Regs r;
        r.r3 = r3;
        r.r4 = r4;
        r.r5 = r5;
        r.r6 = r6;
        r.r7 = r7;
        r.r8 = r8;
        r.r9 = r9;
        r.r10 = r10;
        r.r1 = 0x40000;
        r.lr = 0x82000000;
        s->call(e, r, g.base());
        return r;
    }
    uint32_t error() { return platform.last_error(Regs{}); }
    void set_error(uint32_t e) { platform.set_last_error(Regs{}, e); }

    uint32_t socket(uint32_t type, uint32_t protocol)
    {
        return static_cast<uint32_t>(call(Entry::socket, caller, 2, type, protocol).r3);
    }
    // A guest sockaddr_in at `at` for 127.0.0.1:port.
    void sockaddr(uint32_t at, uint16_t port, uint8_t a = 127, uint8_t b = 0, uint8_t c = 0, uint8_t d = 1)
    {
        const uint8_t bytes[16] = {0, 2, uint8_t(port >> 8), uint8_t(port), a, b, c, d, 0, 0, 0, 0, 0, 0, 0, 0};
        std::memcpy(g.base() + at, bytes, 16);
    }
    uint16_t port_at(uint32_t at) { return load_be16(g.base(), at + 2); }
    // getsockname into 0x2100: the guest port number.
    uint16_t own_port(uint32_t handle)
    {
        store_be32(g.base(), 0x3100, 16);
        const Regs r = call(Entry::getsockname, caller, handle, 0x2100, 0x3100);
        return r.r3 == 0 ? port_at(0x2100) : 0;
    }
    void nonblocking(uint32_t handle)
    {
        store_be32(g.base(), 0x3200, 1);
        call(Entry::ioctlsocket, caller, handle, 0x8004667Eu, 0x3200);
    }
    // Bind to 127.0.0.1:port; the result r3.
    uint64_t bind(uint32_t handle, uint16_t port)
    {
        sockaddr(0x2200, port);
        return call(Entry::bind, caller, handle, 0x2200, 16).r3;
    }
    uint64_t sendto(uint32_t handle, const char *text, uint16_t port, uint8_t d = 1)
    {
        std::memcpy(g.base() + 0x10000, text, std::strlen(text));
        sockaddr(0x2300, port, 127, 0, 0, d);
        return call(Entry::sendto, caller, handle, 0x10000, uint32_t(std::strlen(text)), 0, 0x2300, 16).r3;
    }
};

void sleep_ms(int ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

void test_table()
{
    SocketTable t;
    auto rec = std::make_shared<SocketRecord>();
    const uint32_t a = t.insert(rec), b = t.insert(rec);
    CHECK(a == SocketTable::first_handle);
    CHECK(b == a + 4);
    CHECK(SocketTable::in_block(a) && !SocketTable::in_block(0) && !SocketTable::in_block(0xFFFFFFFFu));
    CHECK(!SocketTable::in_block(0xF8000004u) && !SocketTable::in_block(0xF77FFFFCu));
    CHECK(!SocketTable::in_block(a + 1));
    CHECK(t.find(a) == rec);
    CHECK(t.remove(a) == rec);
    CHECK(t.find(a) == nullptr);
    CHECK(t.remove(a) == nullptr);
    // Rising handles: the freed one is not given again at once.
    CHECK(t.insert(rec) == b + 4);
    // At the end of the block it wraps and skips handles still in use.
    t.set_next_for_test(SocketTable::last_handle);
    CHECK(t.insert(rec) == SocketTable::last_handle);
    CHECK(t.insert(rec) == a);  // a was freed, b is live
    CHECK(t.insert(rec) == b + 8);
    CHECK(t.size() == 5);
    CHECK(SocketTable::capacity == 0x200000u);
}

void test_startup_and_errors()
{
    Env e;
    const Regs r = e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    CHECK(r.r3 == 0);
#if defined(_WIN32)
    CHECK(load_be16(e.base(), 0x5000) == 0x0202);           // wVersion
    CHECK(load_be16(e.base(), 0x5002) == 0x0202);           // wHighVersion
    CHECK(std::strncmp(reinterpret_cast<char *>(e.base() + 0x5004), "WinSock", 7) == 0);
    CHECK(e.base()[0x5000 + layout::wsadata::vendor_info] == 0xEE);  // not written
#else
    CHECK(load_be16(e.base(), 0x5000) == 0x0202);
    CHECK(load_be16(e.base(), 0x5002) == 0xEEEE);  // left as it was
    CHECK(e.base()[0x5004] == 0 && e.base()[0x5000 + 261] == 0);
    CHECK(load_be16(e.base(), 0x5000 + 390) == 100 && load_be16(e.base(), 0x5000 + 392) == 1024);
#endif
    CHECK(e.call(Entry::WSACleanup, caller).r3 == 0);

    // WSASetLastError(code): the error set, r3 left as it was. WSAGetLastError reads it back.
    const Regs set = e.call(Entry::WSASetLastError, 1234);
    CHECK(set.r3 == 1234);
    CHECK(e.call(Entry::WSAGetLastError, 0x55).r3 == 1234);

    // The stub: a warning, r3 left as it was.
    CHECK(e.call(Entry::WSARecv, 0x78).r3 == 0x78);
    CHECK(e.platform.logged("WARN __imp__NetDll_WSARecv STUB"));

    // inet_addr: the guest's order; empty text 0, no pointer -1, bad text -1.
    std::strcpy(reinterpret_cast<char *>(e.base() + 0x1000), "127.0.0.1");
    CHECK(e.call(Entry::inet_addr, 0x1000).r3 == 0x7F000001u);
    std::strcpy(reinterpret_cast<char *>(e.base() + 0x1000), "10.1.2.3");
    CHECK(e.call(Entry::inet_addr, 0x1000).r3 == 0x0A010203u);
    e.base()[0x1000] = 0;
    CHECK(e.call(Entry::inet_addr, 0x1000).r3 == 0);
    CHECK(e.call(Entry::inet_addr, 0).r3 == minus_one_32);
    std::strcpy(reinterpret_cast<char *>(e.base() + 0x1000), "server.example");
    CHECK(e.call(Entry::inet_addr, 0x1000).r3 == minus_one_32);

    // Calls on a handle that is not one of our sockets: WSAENOTSOCK. shutdown and select give the 64 bit -1 of
    // ReXGlue's i32 entries, the others the 32 bit one.
    const uint32_t bad = 0xF8000010u;
    e.set_error(0);
    CHECK(e.call(Entry::closesocket, caller, bad).r3 == minus_one_32 && e.error() == 10038);
    e.set_error(0);
    CHECK(e.call(Entry::shutdown, caller, bad, 2).r3 == minus_one_64 && e.error() == 10038);
    e.set_error(0);
    CHECK(e.call(Entry::recv, caller, bad, 0x10000, 16, 0).r3 == minus_one_32 && e.error() == 10038);
    e.set_error(0);
    CHECK(e.call(Entry::send, caller, bad, 0x10000, 16, 0).r3 == minus_one_32 && e.error() == 10038);
    e.set_error(0);
    CHECK(e.call(Entry::sendto, caller, bad, 0x10000, 16, 0, 0x2000, 16).r3 == minus_one_32 && e.error() == 10038);
    e.set_error(0);
    CHECK(e.call(Entry::recvfrom, caller, bad, 0x10000, 16, 0, 0x2000, 0x3000).r3 == minus_one_32 &&
          e.error() == 10038);
    e.set_error(0);
    CHECK(e.call(Entry::bind, caller, bad, 0x2000, 16).r3 == minus_one_32 && e.error() == 10038);
    CHECK(e.call(Entry::connect, caller, bad, 0x2000, 16).r3 == minus_one_32);
    CHECK(e.call(Entry::listen, caller, bad, 5).r3 == minus_one_32);
    CHECK(e.call(Entry::ioctlsocket, caller, bad, 0x8004667Eu, 0x3200).r3 == minus_one_32);
    CHECK(e.call(Entry::setsockopt, caller, bad, 0xFFFF, 0x20, 0x3200, 4).r3 == minus_one_32);
    CHECK(e.call(Entry::getsockname, caller, bad, 0x2000, 0x3000).r3 == minus_one_32 && e.error() == 10038);
    CHECK(e.call(Entry::WSARecvFrom, caller, bad, 0x6000, 1, 0x3000, 0x3004, 0, 0).r3 == minus_one_32 &&
          e.error() == 10038);
    e.set_error(0);
    CHECK(e.call(Entry::accept, caller, bad, 0x2000, 0x3000).r3 == minus_one_32 && e.error() == 10038);
    CHECK(e.call(Entry::accept, caller, bad, 0, 0x3000).r3 == minus_one_32 && e.error() == 10014);

    // socket: a family the host does not have gives the host's error, and numbers over 255 are refused before it.
    e.set_error(0);
    CHECK(e.call(Entry::socket, caller, 99, 2, 0).r3 == minus_one_32 && e.error() == 10047);
    CHECK(e.call(Entry::socket, caller, 0x102, 2, 0).r3 == minus_one_32 && e.error() == 10047);
    CHECK(e.call(Entry::socket, caller, 2, 0x102, 0).r3 == minus_one_32 && e.error() == 10044);
    CHECK(e.call(Entry::socket, caller, 2, 2, 0x111).r3 == minus_one_32 && e.error() == 10043);
    // The counted log line of our entries.
    CHECK(e.platform.logged("BF platform net sockets: socket answered by our entry (T-0049), 1 calls"));
}

void test_udp()
{
    Env e;
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    e.platform.accept_all = true;  // the filter is checked on its own below
    const uint32_t a = e.socket(2, 17), b = e.socket(2, 254);  // UDP and VDP (a UDP socket on the host)
    CHECK(SocketTable::in_block(a) && SocketTable::in_block(b) && a != b);
    // A socket that has no port yet: no name, and nothing to receive.
    store_be32(e.base(), 0x3000, 16);
    CHECK(e.call(Entry::getsockname, caller, a, 0x2100, 0x3000).r3 == minus_one_32 && e.error() == 10022);
    e.set_error(0);
    CHECK(e.call(Entry::recvfrom, caller, a, 0x11000, 64, 0, 0x2400, 0x3000).r3 == minus_one_32 && e.error() == 10022);
    e.set_error(0);
    CHECK(e.call(Entry::recv, caller, a, 0x11000, 64, 0).r3 == minus_one_32 && e.error() == 10022);
    // An address of 15 bytes is none.
    CHECK(e.call(Entry::bind, caller, a, 0x2200, 15).r3 == minus_one_32 && e.error() == 10014);
    CHECK(e.bind(a, 0) == 0 && e.bind(b, 0) == 0);
    // Bound already: Winsock's own error, which the game takes for "go on".
    CHECK(e.bind(a, 0) == minus_one_32 && e.error() == 10022);
    const uint16_t pa = e.own_port(a), pb = e.own_port(b);
    CHECK(pa != 0 && pb != 0);
    // getsockname: 16 bytes, family 2 big endian, length 16. The address is always 0.0.0.0.
    CHECK(e.base()[0x2100] == 0 && e.base()[0x2101] == 2 && load_be32(e.base(), 0x3100) == 16);
    CHECK(load_be32(e.base(), 0x2104) == 0);
    CHECK(e.platform.logged("BF SOCKET bind"));

    // sendto from a to b: the address bytes as they are (ReXGlue swapped them).
    CHECK(e.sendto(a, "hello vdp", pb) == 9);
    sleep_ms(50);
    store_be32(e.base(), 0x3000, 16);
    std::memset(e.base() + 0x2400, 0xEE, 16);
    Regs r = e.call(Entry::recvfrom, caller, b, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == 9);
    CHECK(std::memcmp(e.base() + 0x11000, "hello vdp", 9) == 0);
    CHECK(e.base()[0x2401] == 2 && e.port_at(0x2400) == pa);
    CHECK(e.base()[0x2404] == 127 && e.base()[0x2407] == 1);
    CHECK(load_be32(e.base(), 0x3000) == 16);

    // Non blocking with nothing waiting: -1 and WSAEWOULDBLOCK (Reborn reads the host error at once).
    e.nonblocking(b);
    r = e.call(Entry::recvfrom, caller, b, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e.error() == 10035);
    r = e.call(Entry::recv, caller, b, 0x11000, 64, 0);
    CHECK(r.r3 == minus_one_32 && e.error() == 10035);

    e.platform.accept_all = false;
    // The sender filter (one for the process, by remote address and port): c's address was never a destination,
    // so a datagram from c reaching a is dropped unseen.
    e.nonblocking(a);
    const uint32_t c0 = e.socket(2, 17);
    CHECK(e.bind(c0, 0) == 0);
    const uint16_t pc0 = e.own_port(c0);
    CHECK(e.sendto(c0, "unasked", pa) == 7);
    sleep_ms(50);
    r = e.call(Entry::recvfrom, caller, a, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e.error() == 10035);
    CHECK(e.platform.logged("BF NET dropped 1 packet(s) so far"));
    // a sends to c, then c's answer is accepted.
    CHECK(e.sendto(a, "ask", pc0) == 3);
    CHECK(e.sendto(c0, "answer", pa) == 6);
    sleep_ms(50);
    r = e.call(Entry::recvfrom, caller, a, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == 6 && std::memcmp(e.base() + 0x11000, "answer", 6) == 0);
    CHECK(e.port_at(0x2400) == pc0);
    CHECK(e.call(Entry::closesocket, caller, c0).r3 == 0);
    // A peek of a dropped datagram takes it off the queue (MSG_PEEK, 2).
    Env e2;
    const uint32_t c = e2.socket(2, 17), d = e2.socket(2, 17);
    e2.bind(c, 0);
    e2.bind(d, 0);
    const uint16_t pc = e2.own_port(c);
    e2.nonblocking(c);
    e2.sendto(d, "drop me", pc);
    sleep_ms(50);
    r = e2.call(Entry::recvfrom, caller, c, 0x11000, 64, 2, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e2.error() == 10035);
    e2.platform.accept_all = true;  // a dedicated server: everyone
    r = e2.call(Entry::recvfrom, caller, c, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32);  // the peeked datagram was taken off
    e2.sendto(d, "server takes all", pc);
    sleep_ms(50);
    r = e2.call(Entry::recvfrom, caller, c, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == 16);

    // closesocket: 0, then the handle is gone.
    CHECK(e.call(Entry::closesocket, caller, a).r3 == 0);
    CHECK(e.call(Entry::closesocket, caller, a).r3 == minus_one_32 && e.error() == 10038);
    CHECK(e.s->table().size() == 1);
}

void test_options()
{
    Env e;
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    const uint32_t a = e.socket(2, 17);
    // setsockopt(0xFFFF, SO_BROADCAST, big endian 1): on for the host's socket on both systems, no error set.
    // getsockopt reads it back.
    store_be32(e.base(), 0x3200, 1);
    e.set_error(4321);
    CHECK(e.call(Entry::setsockopt, caller, a, 0xFFFF, 0x20, 0x3200, 4).r3 == 0);
    const auto read_option = [&](uint32_t socket, uint32_t level, uint32_t name) {
        store_be32(e.base(), 0x3400, 0xEEEEEEEEu);
        store_be32(e.base(), 0x3404, 4);
        const Regs got = e.call(Entry::getsockopt, caller, socket, level, name, 0x3400, 0x3404);
        return got.r3 == 0 && load_be32(e.base(), 0x3404) == 4 ? int64_t(load_be32(e.base(), 0x3400)) : int64_t(-1);
    };
    CHECK(read_option(a, 0xFFFF, 0x20) == 1);
    CHECK(e.error() == 4321);
    store_be32(e.base(), 0x3200, 0);
    CHECK(e.call(Entry::setsockopt, caller, a, 0xFFFF, 0x20, 0x3200, 4).r3 == 0 && read_option(a, 0xFFFF, 0x20) == 0);
    store_be32(e.base(), 0x3200, 1);
    // The kind of the socket can be read and not set. A timeout goes over in milliseconds, a buffer in bytes.
    CHECK(read_option(a, 0xFFFF, 0x1008) == 2);
    CHECK(e.call(Entry::setsockopt, caller, a, 0xFFFF, 0x1008, 0x3200, 4).r3 == minus_one_32 && e.error() == 10042);
    store_be32(e.base(), 0x3210, 2500);
    CHECK(e.call(Entry::setsockopt, caller, a, 0xFFFF, 0x1006, 0x3210, 4).r3 == 0);
    CHECK(read_option(a, 0xFFFF, 0x1006) == 2500);
    store_be32(e.base(), 0x3210, 65536);
    CHECK(e.call(Entry::setsockopt, caller, a, 0xFFFF, 0x1002, 0x3210, 4).r3 == 0);
    CHECK(read_option(a, 0xFFFF, 0x1002) >= 65536);  // Linux keeps twice as much
    // What is no option of the console's, no level of its, or no word.
    CHECK(e.call(Entry::setsockopt, caller, a, 0xFFFF, 0x7777, 0x3200, 4).r3 == minus_one_32 && e.error() == 10042);
    CHECK(e.call(Entry::setsockopt, caller, a, 1, 0x20, 0x3200, 4).r3 == minus_one_32 && e.error() == 10022);
    CHECK(e.call(Entry::setsockopt, caller, a, 0xFFFF, 0x20, 0x3200, 3).r3 == minus_one_32 && e.error() == 10014);
    CHECK(e.call(Entry::getsockopt, caller, a, 0xFFFF, 0x20, 0, 0x3404).r3 == minus_one_32 && e.error() == 10014);
    // A stream socket sends at once, and lingers as it is told.
    const uint32_t t = e.socket(1, 6);
    CHECK(read_option(t, 6, 1) == 1);
    int no_delay = 0;
    native_socklen no_delay_size = sizeof(no_delay);
    ::getsockopt(e.s->table().find(t)->native, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char *>(&no_delay),
                 &no_delay_size);
    CHECK(no_delay != 0);
    store_be32(e.base(), 0x3210, 0x00010005);
    CHECK(e.call(Entry::setsockopt, caller, t, 0xFFFF, 0x80, 0x3210, 4).r3 == 0);
    CHECK(read_option(t, 0xFFFF, 0x80) == 0x00010005 && read_option(t, 0xFFFF, ~0x80u) == 0);
    CHECK(e.call(Entry::closesocket, caller, t).r3 == 0);
    // 0x5801: socket encryption off, nothing asked of the host.
    CHECK(e.call(Entry::setsockopt, caller, a, 0xFFFF, 0x5801, 0x3200, 4).r3 == 0);
    CHECK(!e.s->table().find(a)->secure);
    // ioctlsocket FIONBIO with the big endian 1: works on both hosts.
    CHECK(e.call(Entry::ioctlsocket, caller, a, 0x8004667Eu, 0x3200).r3 == 0);
    // FIONREAD: Linux writes the count big endian (ReXGlue's socket_posix.cpp), Windows host order.
    const uint32_t b = e.socket(2, 17);
    e.bind(a, 0);
    e.bind(b, 0);
    e.sendto(b, "12345", e.own_port(a));
    sleep_ms(50);
    store_be32(e.base(), 0x3300, 0);
    CHECK(e.call(Entry::ioctlsocket, caller, a, 0x4004667Fu, 0x3300).r3 == 0);
#if defined(_WIN32)
    uint32_t host_order;
    std::memcpy(&host_order, e.base() + 0x3300, 4);
    CHECK(host_order >= 5);
#else
    CHECK(load_be32(e.base(), 0x3300) >= 5);
#endif
    // A command the host refuses: the host's error.
    e.set_error(0);
    CHECK(e.call(Entry::ioctlsocket, caller, a, 0x12345678u, 0x3300).r3 == minus_one_32 && e.error() >= 10000);
    // getsockname with no name pointer: WSAEFAULT.
    CHECK(e.call(Entry::getsockname, caller, a, 0, 0x3000).r3 == minus_one_32 && e.error() == 10014);
    e.set_error(0);
    store_be32(e.base(), 0x3000, 15);
    CHECK(e.call(Entry::getsockname, caller, a, 0x2000, 0x3000).r3 == minus_one_32 && e.error() == 10014);
    // getpeername of an unconnected UDP socket: the host's error.
    store_be32(e.base(), 0x3000, 16);
    CHECK(e.call(Entry::getpeername, caller, a, 0x2000, 0x3000).r3 == minus_one_32 && e.error() == 10057);
}

void test_low_ports()
{
    // A bind below 1024: on Linux the host gets the port 30000 higher (Reborn's HostBindPort), the guest's bytes
    // are put back and getsockname gives the guest's port; sends to 127.x on such a port go to the moved one, and
    // a datagram from the moved port reads as from the guest's port. Windows: no move.
    Env e;
    e.platform.accept_all = true;
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    const uint32_t a = e.socket(2, 17), b = e.socket(2, 17);
    uint16_t low = 0;
    for (uint16_t p = 951; p < 1000 && !low; ++p) {
        if (e.bind(a, p) == 0)
            low = p;
    }
    CHECK(low != 0);
    CHECK(e.port_at(0x2200) == low);  // the guest's bytes as they were
    CHECK(e.own_port(a) == low);
#if !defined(_WIN32)
    CHECK(e.platform.logged("is " + std::to_string(low + 30000) + " on this host"));
#endif
    CHECK(e.bind(b, 0) == 0);
    const uint16_t pb = e.own_port(b);
    CHECK(e.sendto(b, "to low", low) == 6);  // b notes 127.0.0.1:low (moved on Linux)
    sleep_ms(50);
    Regs r = e.call(Entry::recvfrom, caller, a, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == 6 && e.port_at(0x2400) == pb);
    CHECK(e.sendto(a, "from low", pb) == 8);
    sleep_ms(50);
    r = e.call(Entry::recvfrom, caller, b, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == 8 && e.port_at(0x2400) == low);  // as the guest knows a's port

    // The unattended bind (BF_LOOPBACK_ONLY): 0.0.0.0 becomes the loopback address, and stays so in the guest.
    Config c;
    c.loopback_only = true;
    c.loopback = 0x7F000001u;
    Env l(c);
    const uint32_t s = l.socket(2, 17);
    l.sockaddr(0x2200, 0, 0, 0, 0, 0);
    CHECK(l.call(Entry::bind, caller, s, 0x2200, 16).r3 == 0);
    CHECK(l.base()[0x2204] == 127 && l.base()[0x2207] == 1);
    CHECK(l.own_port(s) != 0 && load_be32(l.base(), 0x2104) == 0);

    // A match this PC hosts (Reborn's SelfHostedSend): a send to the public address goes to 127.0.0.1 and the
    // answer reads as from the public address.
    Env h;
    const uint32_t x = h.socket(2, 17), y = h.socket(2, 17);
    h.bind(x, 0);
    h.bind(y, 0);
    const uint16_t py = h.own_port(y), px = h.own_port(x);
    const uint8_t pub[4] = {203, 0, 113, 7};
    std::memcpy(&h.platform.self_hosted_ip, pub, 4);
    std::memcpy(h.base() + 0x10000, "hosted", 6);
    h.sockaddr(0x2300, py, 203, 0, 113, 7);
    CHECK(h.call(Entry::sendto, caller, x, 0x10000, 6, 0, 0x2300, 16).r3 == 6);
    CHECK(h.base()[0x2304] == 203);  // the guest's address untouched
    sleep_ms(50);
    h.platform.accept_all = true;
    r = h.call(Entry::recvfrom, caller, y, 0x11000, 64, 0, 0x2400, 0x3000);
    CHECK(r.r3 == 6 && h.base()[0x2404] == 203 && h.port_at(0x2400) == px);
}

void test_overlapped()
{
    Env e;
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    const uint32_t a = e.socket(2, 254), b = e.socket(2, 17);
    e.bind(a, 0);
    e.bind(b, 0);
    const uint16_t pa = e.own_port(a), pb = e.own_port(b);
    e.nonblocking(a);
    e.sendto(a, "x", pb);  // a may now hear from b

    const uint32_t ev = static_cast<uint32_t>(e.call(Entry::WSACreateEvent, 0).r3);
    CHECK(ev != 0);
    // WSABUF { length, pointer } at 0x6000, the overlapped at 0x30000 with its event, the 9th argument on the stack.
    auto arm = [&](uint32_t ovl) {
        store_be32(e.base(), 0x6000, 32);
        store_be32(e.base(), 0x6004, 0x12000);
        std::memset(e.base() + ovl, 0, layout::overlapped::size);
        store_be32(e.base(), ovl + layout::overlapped::event, ev);
        store_be32(e.base(), 0x40000 + layout::stack_args::ninth, ovl);
        store_be32(e.base(), 0x3000, 16);
    };

    // Nothing waiting: WSA_IO_PENDING, the worker holds it.
    arm(0x30000);
    Regs r = e.call(Entry::WSARecvFrom, caller, a, 0x6000, 1, 0x3010, 0x3014, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e.error() == 997);
    CHECK(e.s->pending_receives() == 1);
    // Still pending: WSAGetOverlappedResult without wait gives 0 and WSA_IO_INCOMPLETE.
    r = e.call(Entry::WSAGetOverlappedResult, caller, a, 0x30000, 0x3018, 0, 0x301C);
    CHECK(r.r3 == 0 && e.error() == 996);

    // b sends: the worker receives into the guest's buffer, completes the overlapped and sets the event.
    store_be32(e.base(), 0x20000, ev);
    e.sendto(b, "late datagram", pa);
    r = e.call(Entry::WSAWaitForMultipleEvents, 1, 0x20000, 0, 2000, 0);
    CHECK(r.r3 == 0);  // WSA_WAIT_EVENT_0
    CHECK(e.platform.last_wait_type == 1 && e.platform.last_had_timeout);  // "any", the timeout in ticks
    CHECK(e.platform.last_ticks == static_cast<uint64_t>(-int64_t(2000) * 10000));
    CHECK(e.platform.host_signals.load() == 1);
    CHECK(load_be32(e.base(), 0x30000) == 0 && load_be32(e.base(), 0x30004) == 13);
    CHECK(std::memcmp(e.base() + 0x12000, "late datagram", 13) == 0);
    CHECK(e.port_at(0x2400) == pb && load_be32(e.base(), 0x3000) == 16);
    store_be32(e.base(), 0x301C, 0xEEEEEEEEu);
    r = e.call(Entry::WSAGetOverlappedResult, caller, a, 0x30000, 0x3018, 0, 0x301C);
    CHECK(r.r3 == 1 && load_be32(e.base(), 0x3018) == 13 && load_be32(e.base(), 0x301C) == 0);
    // Collected: the next call reads the overlapped itself.
    store_be32(e.base(), 0x30004, 77);
    r = e.call(Entry::WSAGetOverlappedResult, caller, a, 0x30000, 0x3018, 0, 0x301C);
    CHECK(r.r3 == 1 && load_be32(e.base(), 0x3018) == 77);

    // Data already waiting: 0 at once, the counts written, the overlapped done and the event set.
    CHECK(e.call(Entry::WSAResetEvent, ev).r3 == 1);
    CHECK(!e.platform.signaled(ev));
    e.sendto(b, "now", pa);
    sleep_ms(50);
    arm(0x30100);
    r = e.call(Entry::WSARecvFrom, caller, a, 0x6000, 1, 0x3010, 0x3014, 0x2400, 0x3000);
    CHECK(r.r3 == 0 && load_be32(e.base(), 0x3010) == 3 && load_be32(e.base(), 0x3014) == 0);
    CHECK(load_be32(e.base(), 0x30104) == 3 && e.platform.signaled(ev));
    // No overlapped and nothing waiting: the error itself.
    store_be32(e.base(), 0x40000 + layout::stack_args::ninth, 0);
    r = e.call(Entry::WSARecvFrom, caller, a, 0x6000, 1, 0x3010, 0x3014, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e.error() == 10035);

    // Two buffers: SDK 0.12 receives into the first only (Reborn 0.4.8 filled them in order).
    e.sendto(b, "abcdefgh", pa);
    sleep_ms(50);
    std::memset(e.base() + 0x13100, 0, 16);
    store_be32(e.base(), 0x6000, 10);
    store_be32(e.base(), 0x6004, 0x13000);
    store_be32(e.base(), 0x6008, 10);
    store_be32(e.base(), 0x600C, 0x13100);
    r = e.call(Entry::WSARecvFrom, caller, a, 0x6000, 2, 0x3010, 0, 0, 0);
    CHECK(r.r3 == 0 && load_be32(e.base(), 0x3010) == 8);
    CHECK(std::memcmp(e.base() + 0x13000, "abcdefgh", 8) == 0 && e.base()[0x13100] == 0);

    // The events: set, reset, close; a closed handle fails with its DOS error and 0.
    CHECK(e.call(Entry::WSASetEvent, ev).r3 == 1 && e.platform.signaled(ev));
    CHECK(e.call(Entry::WSACloseEvent, ev).r3 == 1);
    e.set_error(0);
    CHECK(e.call(Entry::WSASetEvent, ev).r3 == 0 && e.error() == 6);
    CHECK(e.call(Entry::WSACloseEvent, ev).r3 == 0);
}

// SDK 0.12's workers (row K16): one for each socket that has a receive waiting, ended by its close, which ends
// the socket's pending receive with WSAECANCELLED in the overlapped and the event set.
void test_receive_workers()
{
    Env e;
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    const uint32_t a = e.socket(2, 254), c = e.socket(2, 254), b = e.socket(2, 17);
    e.bind(a, 0);
    e.bind(c, 0);
    e.bind(b, 0);
    const uint16_t pc = e.own_port(c), pb = e.own_port(b);
    e.nonblocking(a);
    e.nonblocking(c);
    e.sendto(a, "x", pb);
    e.sendto(c, "x", pb);
    CHECK(e.s->receive_threads() == 0);

    const uint32_t ev_a = static_cast<uint32_t>(e.call(Entry::WSACreateEvent, 0).r3);
    const uint32_t ev_c = static_cast<uint32_t>(e.call(Entry::WSACreateEvent, 0).r3);
    auto arm = [&](uint32_t ovl, uint32_t ev, uint32_t buf) {
        store_be32(e.base(), 0x6000, 32);
        store_be32(e.base(), 0x6004, buf);
        std::memset(e.base() + ovl, 0, layout::overlapped::size);
        store_be32(e.base(), ovl + layout::overlapped::event, ev);
        store_be32(e.base(), 0x40000 + layout::stack_args::ninth, ovl);
        store_be32(e.base(), 0x3000, 16);
    };
    arm(0x30000, ev_a, 0x12000);
    // An event left set and an overlapped that says done: the pending receive clears both (SDK 0.12).
    CHECK(e.call(Entry::WSASetEvent, ev_a).r3 == 1 && e.platform.signaled(ev_a));
    store_be32(e.base(), 0x30004, 55);
    Regs r = e.call(Entry::WSARecvFrom, caller, a, 0x6000, 1, 0x3010, 0x3014, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e.error() == 997);
    CHECK(e.s->receive_threads() == 1);
    CHECK(!e.platform.signaled(ev_a));
    CHECK(load_be32(e.base(), 0x30000) == 996 && load_be32(e.base(), 0x30004) == 0);
    arm(0x30100, ev_c, 0x12100);
    r = e.call(Entry::WSARecvFrom, caller, c, 0x6000, 1, 0x3010, 0x3014, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e.error() == 997);
    CHECK(e.s->receive_threads() == 2 && e.s->pending_receives() == 2);

    // c's worker receives what b sends it; a's receive still waits.
    store_be32(e.base(), 0x20000, ev_c);
    e.sendto(b, "to c", pc);
    r = e.call(Entry::WSAWaitForMultipleEvents, 1, 0x20000, 0, 2000, 0);
    CHECK(r.r3 == 0);
    CHECK(load_be32(e.base(), 0x30104) == 4 && std::memcmp(e.base() + 0x12100, "to c", 4) == 0);
    CHECK(e.s->pending_receives() == 1 && !e.platform.signaled(ev_a));

    // a closes: its receive ends with WSAECANCELLED, 0 bytes, the event set, and its worker is gone.
    store_be32(e.base(), 0x30004, 99);
    CHECK(e.call(Entry::closesocket, caller, a).r3 == 0);
    CHECK(e.platform.signaled(ev_a));
    CHECK(load_be32(e.base(), 0x30000) == 0x2777 && load_be32(e.base(), 0x30004) == 0);
    CHECK(e.s->receive_threads() == 1 && e.s->pending_receives() == 0);
    store_be32(e.base(), 0x3018, 0xEEEEEEEEu);
    r = e.call(Entry::WSAGetOverlappedResult, caller, a, 0x30000, 0x3018, 0, 0x301C);
    CHECK(r.r3 == 0 && e.error() == 0x2777 && load_be32(e.base(), 0x3018) == 0);
    // c's finished receive is still collected as before.
    r = e.call(Entry::WSAGetOverlappedResult, caller, c, 0x30100, 0x3018, 0, 0x301C);
    CHECK(r.r3 == 1 && load_be32(e.base(), 0x3018) == 4);
    CHECK(e.call(Entry::closesocket, caller, c).r3 == 0);
    CHECK(e.s->receive_threads() == 0);
}

// A PC that gives no more threads: the receive that would wait is refused, and the next one is as ever. Until 25 Dec 2026
// the program ended.
void test_no_more_threads()
{
    Env e;
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    const uint32_t a = e.socket(2, 254), ev = static_cast<uint32_t>(e.call(Entry::WSACreateEvent, 0).r3);
    e.bind(a, 0);
    e.nonblocking(a);
    store_be32(e.base(), 0x6000, 32);
    store_be32(e.base(), 0x6004, 0x12000);
    store_be32(e.base(), 0x40000 + layout::stack_args::ninth, 0x30000);
    store_be32(e.base(), 0x3000, 16);
    std::memset(e.base() + 0x30000, 0, layout::overlapped::size);
    store_be32(e.base(), 0x30000 + layout::overlapped::event, ev);
    e.platform.no_threads = true;
    Regs r = e.call(Entry::WSARecvFrom, caller, a, 0x6000, 1, 0x3010, 0x3014, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e.error() == wsa::enobufs);
    CHECK(e.s->receive_threads() == 0 && e.s->pending_receives() == 0);
    r = e.call(Entry::WSAGetOverlappedResult, caller, a, 0x30000, 0x3018, 0, 0x301C);
    CHECK(r.r3 == 0 && e.error() == wsa::enobufs);
    e.platform.no_threads = false;
    r = e.call(Entry::WSARecvFrom, caller, a, 0x6000, 1, 0x3010, 0x3014, 0x2400, 0x3000);
    CHECK(r.r3 == minus_one_32 && e.error() == wsa::io_pending);
    CHECK(e.s->receive_threads() == 1 && e.s->pending_receives() == 1);
    CHECK(e.call(Entry::closesocket, caller, a).r3 == 0 && e.s->receive_threads() == 0);
}

// A socket that closes right behind its first receive that waits, before the worker had its first turn, and one that
// another thread closes while the receive begins. A worker that looked for itself in the list of the workers did not find
// itself any more and ended the whole program (25 Dec 2026, this test program on a full PC).
void test_closed_at_once()
{
    Env e;
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    const uint32_t ev = static_cast<uint32_t>(e.call(Entry::WSACreateEvent, 0).r3);
    store_be32(e.base(), 0x6000, 32);
    store_be32(e.base(), 0x6004, 0x12000);
    store_be32(e.base(), 0x40000 + layout::stack_args::ninth, 0x30000);
    store_be32(e.base(), 0x3000, 16);
    const auto receive = [&](uint32_t socket) {
        return e.call(Entry::WSARecvFrom, caller, socket, 0x6000, 1, 0x3010, 0x3014, 0x2400, 0x3000);
    };
    int wrong = 0, waited = 0, refused = 0;
    const int rounds = std::getenv("BF_DEV_THREADS_LATE") ? 100 : 2000; // each waits for its late threads
    for (int round = 0; round < rounds; ++round) {
        const bool by_another = round % 2 != 0;
        const uint32_t a = e.socket(2, 254);
        e.bind(a, 0);
        e.nonblocking(a);
        std::memset(e.base() + 0x30000, 0, layout::overlapped::size);
        store_be32(e.base(), 0x30000 + layout::overlapped::event, ev);
        std::atomic<bool> ready{false}, go{false};
        // Both begin at once, and by turns the one or the other a little later.
        const auto later = [&](int by) {
            volatile int i = 0;
            while (i < by) i = i + 1;
        };
        std::thread other;
        if (by_another)
            other = std::thread([&] {
                ready = true;
                while (!go.load()) {
                }
                later(round % 97 * 60);
                e.call(Entry::closesocket, caller, a);
            });
        while (by_another && !ready.load())
            std::this_thread::yield();
        go = true;
        later(by_another ? round % 89 * 20 : 0);
        const Regs r = receive(a);
        const uint32_t error = e.error();
        if (by_another)
            other.join();
        else
            wrong += e.call(Entry::closesocket, caller, a).r3 != 0;
        waited += error == wsa::io_pending;
        refused += error != wsa::io_pending;
        const bool met_the_close = by_another && (error == wsa::eintr || error == wsa::enotsock);
        wrong += r.r3 != minus_one_32 || (error != wsa::io_pending && !met_the_close);
        wrong += error == wsa::io_pending && load_be32(e.base(), 0x30000) != wsa::ecancelled;
        wrong += e.s->receive_threads() != 0 || e.s->pending_receives() != 0;
    }
    std::printf("closed at once: %d receives waited, %d met the close, %d wrong\n", waited, refused, wrong);
    CHECK(wrong == 0);
}

void test_wait()
{
    Env e;
    // Bad arguments: 87 and -1, no wait.
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 0, 0x20000, 0, 10, 0).r3 == minus_one_32 && e.error() == 87);
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 65, 0x20000, 0, 10, 0).r3 == minus_one_32);
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 1, 0, 0, 10, 0).r3 == minus_one_32);
    CHECK(e.platform.waits.load() == 0);
    const uint32_t e1 = static_cast<uint32_t>(e.call(Entry::WSACreateEvent, 0).r3);
    const uint32_t e2 = static_cast<uint32_t>(e.call(Entry::WSACreateEvent, 0).r3);
    store_be32(e.base(), 0x20000, e1);
    store_be32(e.base(), 0x20004, e2);
    // Timeout: 0x102 as the result.
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 2, 0x20000, 0, 20, 0).r3 == 0x102);
    // The second event set: index 1 with "any".
    e.call(Entry::WSASetEvent, e2);
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 2, 0x20000, 0, 20, 0).r3 == 1);
    // wait_all: wait type 0, so the wait times out until both are set.
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 2, 0x20000, 1, 20, 0).r3 == 0x102);
    CHECK(e.platform.last_wait_type == 0);
    e.call(Entry::WSASetEvent, e1);
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 2, 0x20000, 1, 20, 0).r3 == 0);
    // Infinite: no timeout pointer.
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 1, 0x20000, 0, 0xFFFFFFFFu, 0).r3 == 0);
    CHECK(!e.platform.last_had_timeout);
    // Alerted while not alertable: waited again.
    const int before = e.platform.waits.load();
    e.platform.alert_once = true;
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 1, 0x20000, 0, 20, 0).r3 == 0);
    CHECK(e.platform.waits.load() == before + 2);
    // Alerted and alertable: Reborn gives -1 with the DOS error of the status (not WSA_WAIT_IO_COMPLETION).
    e.platform.alert_once = true;
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 1, 0x20000, 0, 20, 1).r3 == minus_one_32);
    CHECK(e.error() == 317);
    // A handle the kernel does not know: -1 with its DOS error.
    store_be32(e.base(), 0x20008, 0xF8009990u);
    CHECK(e.call(Entry::WSAWaitForMultipleEvents, 1, 0x20008, 0, 20, 0).r3 == minus_one_32 && e.error() == 87);
}

void test_tcp()
{
    Env e;
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    const uint32_t listener = e.socket(1, 6);
    CHECK(e.bind(listener, 0) == 0);
    const uint16_t port = e.own_port(listener);
    CHECK(e.call(Entry::listen, caller, listener, 4).r3 == 0);

    // A non blocking accept with nothing waiting: "would block", the guest's address as it was.
    e.nonblocking(listener);
    e.set_error(4242);
    store_be32(e.base(), 0x3000, 16);
    CHECK(e.call(Entry::accept, caller, listener, 0x2500, 0x3000).r3 == minus_one_32 && e.error() == 10035);
    CHECK(e.base()[0x2500] == 0xEE && load_be32(e.base(), 0x3000) == 16);

    const uint32_t client = e.socket(1, 6);
    e.sockaddr(0x2600, port);
    CHECK(e.call(Entry::connect, caller, client, 0x2600, 16).r3 == 0);
    sleep_ms(50);

    // select on the listener: readable (a connection waits). The set keeps only the ready handles.
    store_be32(e.base(), 0x20000, 2);
    store_be32(e.base(), 0x20004, client);
    store_be32(e.base(), 0x20008, listener);
    store_be32(e.base(), 0x28000, 0);
    store_be32(e.base(), 0x28004, 0);
    Regs r = e.call(Entry::select, caller, 0, 0x20000, 0, 0, 0x28000);
    CHECK(r.r3 == 1);
    CHECK(load_be32(e.base(), 0x20000) == 1 && load_be32(e.base(), 0x20004) == listener);
    CHECK(load_be32(e.base(), 0x20008) == listener);  // the rest of the array as it was
    CHECK(e.call(Entry::WSAFDIsSet, listener, 0x20000).r3 == 1);
    CHECK(e.call(Entry::WSAFDIsSet, client, 0x20000).r3 == 0);

    store_be32(e.base(), 0x3000, 16);
    std::memset(e.base() + 0x2500, 0xEE, 16);
    r = e.call(Entry::accept, caller, listener, 0x2500, 0x3000);
    const uint32_t server = static_cast<uint32_t>(r.r3);
    CHECK(SocketTable::in_block(server));
    CHECK(e.base()[0x2500] == 0 && e.base()[0x2501] == 2 && e.base()[0x2504] == 127);
    CHECK(load_be32(e.base(), 0x3000) == 16);
    CHECK(e.base()[0x2510] == 0xEE);
    // It blocks no more than its listener does, and nothing has come yet.
    CHECK(e.call(Entry::recv, caller, server, 0x11000, 64, 0).r3 == minus_one_32 && e.error() == 10035);

    // getpeername after connect (DirtySock's HTTP client): the listener's port.
    store_be32(e.base(), 0x3000, 16);
    CHECK(e.call(Entry::getpeername, caller, client, 0x2700, 0x3000).r3 == 0 && e.port_at(0x2700) == port);

    // send and recv.
    std::memcpy(e.base() + 0x10000, "FESL hello", 10);
    CHECK(e.call(Entry::send, caller, client, 0x10000, 10, 0).r3 == 10);
    sleep_ms(50);
    // A -1 among the handles of a set is no socket. With the right ones: the client is writable.
    store_be32(e.base(), 0x20000, 2);
    store_be32(e.base(), 0x20004, server);
    store_be32(e.base(), 0x20008, 0xFFFFFFFFu);
    e.set_error(0);
    CHECK(e.call(Entry::select, caller, 0, 0x20000, 0, 0, 0x28000).r3 == minus_one_64 && e.error() == 10038);
    store_be32(e.base(), 0x20000, 1);
    store_be32(e.base(), 0x21000, 1);
    store_be32(e.base(), 0x21004, client);
    r = e.call(Entry::select, caller, 0, 0x20000, 0x21000, 0, 0x28000);
    CHECK(r.r3 == 2);
    CHECK(load_be32(e.base(), 0x20000) == 1 && load_be32(e.base(), 0x21000) == 1);
    r = e.call(Entry::recv, caller, server, 0x11000, 64, 0);
    CHECK(r.r3 == 10 && std::memcmp(e.base() + 0x11000, "FESL hello", 10) == 0);
    // Nothing more: a select with a zero timeout gives 0 and an empty set.
    store_be32(e.base(), 0x20000, 1);
    store_be32(e.base(), 0x20004, server);
    CHECK(e.call(Entry::select, caller, 0, 0x20000, 0, 0, 0x28000).r3 == 0);
    CHECK(load_be32(e.base(), 0x20000) == 0);
    // No socket at all to wait for.
    e.set_error(0);
    CHECK(e.call(Entry::select, caller, 0, 0x20000, 0, 0, 0x28000).r3 == minus_one_64 && e.error() == 10022);
    CHECK(e.call(Entry::select, caller, 0, 0, 0, 0, 0x28000).r3 == minus_one_64 && e.error() == 10022);
    // A handle that is not ours in a set: -1 (64 bit) and WSAENOTSOCK.
    store_be32(e.base(), 0x20000, 1);
    store_be32(e.base(), 0x20004, 0xF8000123u);
    CHECK(e.call(Entry::select, caller, 0, 0x20000, 0, 0, 0x28000).r3 == minus_one_64 && e.error() == 10038);

    // A non blocking connect: "would block", and soon the socket is writable. The game's own way to connect.
    const uint32_t nb = e.socket(1, 6);
    e.nonblocking(nb);
    e.set_error(0);
    r = e.call(Entry::connect, caller, nb, 0x2600, 16);
    CHECK((r.r3 == minus_one_32 && e.error() == 10035) || r.r3 == 0);
    store_be32(e.base(), 0x28000, 2);
    const auto wait_connected = [&](uint32_t socket) {
        store_be32(e.base(), 0x21000, 1);
        store_be32(e.base(), 0x21004, socket);
        store_be32(e.base(), 0x22000, 1);
        store_be32(e.base(), 0x22004, socket);
        return e.call(Entry::select, caller, 0, 0, 0x21000, 0x22000, 0x28000).r3;
    };
    CHECK(wait_connected(nb) == 1 && load_be32(e.base(), 0x21000) == 1 && load_be32(e.base(), 0x22000) == 0);
    // To a port where nobody listens: an exception, on both systems.
    const uint32_t taken = e.socket(1, 6);
    CHECK(e.bind(taken, 0) == 0);
    e.sockaddr(0x2620, e.own_port(taken));
    const uint32_t refused = e.socket(1, 6);
    e.nonblocking(refused);
    e.call(Entry::connect, caller, refused, 0x2620, 16);
    store_be32(e.base(), 0x28000, 5);
    CHECK(wait_connected(refused) >= 1 && load_be32(e.base(), 0x22000) == 1);
    CHECK(e.call(Entry::closesocket, caller, refused).r3 == 0 && e.call(Entry::closesocket, caller, taken).r3 == 0);

    // A receive that waits ends when another thread closes the socket: WSAEINTR.
    const uint32_t waits = e.socket(1, 6);
    CHECK(e.call(Entry::connect, caller, waits, 0x2600, 16).r3 == 0);
    std::atomic<bool> ended{false};
    std::atomic<uint32_t> ended_error{0};
    std::thread waiter([&] {
        const Regs got = e.call(Entry::recv, caller, waits, 0x12000, 64, 0);
        ended_error = got.r3 == minus_one_32 ? e.error() : 1;
        ended = true;
    });
    sleep_ms(100);
    CHECK(!ended);
    CHECK(e.call(Entry::closesocket, caller, waits).r3 == 0);
    for (int i = 0; i < 200 && !ended; ++i)
        sleep_ms(10);
    CHECK(ended && ended_error == 10004);
    if (!ended)
        std::_Exit(1);
    waiter.join();

    // shutdown and close: the peer reads 0.
    CHECK(e.call(Entry::shutdown, caller, client, 1).r3 == 0);
    sleep_ms(50);
    CHECK(e.call(Entry::recv, caller, server, 0x11000, 64, 0).r3 == 0);
    CHECK(e.call(Entry::closesocket, caller, client).r3 == 0);
    CHECK(e.call(Entry::closesocket, caller, server).r3 == 0);
    CHECK(e.call(Entry::closesocket, caller, listener).r3 == 0);
    CHECK(e.call(Entry::closesocket, caller, nb).r3 == 0);
    CHECK(e.s->table().size() == 0);
}

void test_trace()
{
    Config c;
    c.trace_calls = true;
    c.trace = true;
    Env e(c);
    e.call(Entry::WSAStartup, caller, 0x0202, 0x5000);
    e.call(Entry::WSAGetLastError, 0);
    e.call(Entry::WSAGetLastError, 0);
    int lines = 0;
    for (const std::string &l : e.platform.lines)
        lines += l.rfind("BF NET SOCKETS WSAGetLastError", 0) == 0;
    CHECK(lines == 2);  // every call, not only the first 30
    CHECK(e.platform.logged("BF NET SOCKETS WSAStartup (lr 82000000) r3=00000001 r4=00000202"));
    CHECK(e.s->calls(Entry::WSAGetLastError) == 2);
    // Reborn's data trace: recv on a bad handle.
    e.call(Entry::recv, caller, 0xF8000004u, 0x11000, 8, 0);
    CHECK(e.platform.logged("BF NET recv socket F8000004 length 8 (not a socket) -> FFFFFFFF error 10038"));
}

}  // namespace

void run(const char *name, void (*test)())
{
    const int failures = g_failures;
    test();
    std::printf("%s: %s\n", name, g_failures == failures ? "ok" : "FAILED");
    std::fflush(stdout);
}

int main()
{
#if !defined(_WIN32)
    std::signal(SIGPIPE, SIG_IGN);
#endif
    run("table", test_table);
    run("startup_and_errors", test_startup_and_errors);
    run("udp", test_udp);
    run("options", test_options);
    run("low_ports", test_low_ports);
    run("overlapped", test_overlapped);
    run("receive workers", test_receive_workers);
    run("no more threads", test_no_more_threads);
    run("closed at once", test_closed_at_once);
    run("wait", test_wait);
    run("tcp", test_tcp);
    run("trace", test_trace);
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
