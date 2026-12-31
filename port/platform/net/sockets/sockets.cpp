// See sockets.h. Every entry names the source whose answer it gives. README.md has the table.

#include "sockets.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "../common/guest.h"
#include "../common/layout.h"
#include "../common/overlapped.h"
#include "../common/ports.h"
#include "../common/sockaddr.h"
#include "../common/wsa_error.h"
#include "../common/wsa_wait.h"
#include "host_net.h"
#include "../../core/thread_name.h"

namespace bf::net::sockets {

namespace {

constexpr uint32_t guest_fionbio = 0x8004667Eu;  // ioctlsocket's "blocking or not"
constexpr uint32_t max_length = 0x7FFFFFFFu;     // the most bytes one call moves (SDK 0.12's kMaxSocketLength)

// ReXGlue's XFAILED: anything with either of the two top bits set.
constexpr bool xfailed(uint32_t status)
{
    return (status & 0xC0000000u) != 0;
}

// The r3 of an import that returns ReXGlue's i32: sign extended to 64 bits (HostToGuestFunction casts the int).
constexpr uint64_t r3_of_i32(int32_t v)
{
    return static_cast<uint64_t>(static_cast<int64_t>(v));
}

// The r3 of a u32 result: zero extended.
constexpr uint64_t r3_of_u32(uint32_t v)
{
    return v;
}

bool env_on(const char *name)
{
    const char *v = std::getenv(name);
    return v && *v && *v != '0';
}

std::string hex8(uint32_t v)
{
    char text[16];
    std::snprintf(text, sizeof text, "%08X", v);
    return text;
}

// Reborn's FormatAddress: the address and port of a guest sockaddr_in.
std::string format_address(const uint8_t *a)
{
    char text[32];
    std::snprintf(text, sizeof text, "%u.%u.%u.%u:%u", a[4], a[5], a[6], a[7], unsigned(a[2] << 8 | a[3]));
    return text;
}

std::string format_ip_port(uint32_t ip, uint16_t port)
{
    const uint8_t *a = reinterpret_cast<const uint8_t *>(&ip);
    const uint8_t *p = reinterpret_cast<const uint8_t *>(&port);
    char text[32];
    std::snprintf(text, sizeof text, "%u.%u.%u.%u:%u", a[0], a[1], a[2], a[3], unsigned(p[0] << 8 | p[1]));
    return text;
}

// Reborn's FormatData: the guest caller and the first bytes of a datagram (all of it, up to 4096, with BF_NET_DUMP).
std::string format_data(const uint8_t *data, int length, uint32_t lr, bool dump)
{
    const int limit = dump ? 4096 : 48;
    std::string text = " (lr " + hex8(lr) + ")";
    char byte[4];
    for (int i = 0; i < length && i < limit; ++i) {
        std::snprintf(byte, sizeof byte, "%02X", data[i]);
        text += (i ? "" : " data ");
        text += byte;
    }
    return text;
}

// A host sockaddr made from the guest's, as ReXGlue's N_XSOCKADDR_IN and N_XSOCKADDR copy it: the family read big
// endian, the 14 bytes after it as they are. Room for any length the guest passes.
struct HostAddress {
    sockaddr_storage storage{};
    sockaddr *get() { return reinterpret_cast<sockaddr *>(&storage); }
};

HostAddress host_address_from_guest(const uint8_t *base, uint32_t address)
{
    HostAddress out;
    auto *raw = reinterpret_cast<uint8_t *>(&out.storage);
    const uint16_t family = load_be16(base, address);
    std::memcpy(raw, &family, 2);
    std::memcpy(raw + 2, base + address + 2, 14);
    return out;
}

}  // namespace

const char *entry_name(Entry e)
{
    static const char *const names[entry_count] = {
        "WSAStartup", "WSACleanup", "socket", "closesocket", "shutdown", "ioctlsocket", "setsockopt", "getsockopt",
        "getsockname", "getpeername", "bind", "connect", "listen", "accept", "select", "WSAGetOverlappedResult",
        "recv", "WSARecv", "recvfrom", "WSARecvFrom", "send", "sendto", "inet_addr", "WSAGetLastError",
        "WSASetLastError", "WSACreateEvent", "WSACloseEvent", "WSASetEvent", "WSAResetEvent",
        "WSAWaitForMultipleEvents", "__WSAFDIsSet"};
    const int i = static_cast<int>(e);
    return i >= 0 && i < entry_count ? names[i] : "?";
}

Config config_from_environment(bool developer_build)
{
    Config c;
    c.loopback_only = [] {
        const char *v = std::getenv("BF_LOOPBACK_ONLY");
        return v && *v == '1';
    }();
    c.loopback = parse_dotted(std::getenv("BF_LOOPBACK_ADDR")).value_or(0x7F000001u);
    c.trace = env_on("BF_NET_TRACE");
    c.dump = env_on("BF_NET_DUMP");
    c.trace_calls = env_on("BF_NET_SOCKETS_TRACE");
    c.dev_sends = developer_build && std::getenv("BF_DEV_SENDS") != nullptr;
    return c;
}

// ---------------------------------------------------------------------------------------------------------------
// The overlapped receives (Reborn's socket_overlapped.cpp): a receive that would block goes to a host worker
// thread, which waits for the socket, receives into the guest's buffers, fills the sender and sets the event.
// One worker for each socket, made at its first receive that waits and ended when the socket closes, as SDK 0.12
// of Reborn 0.4.8.7 has it (socket_object.cpp, ReceiveWorker, row K16 of docs/move-0487.md). Reborn 0.4.8 had
// one worker for every socket, which saw a receive added for another socket only at its next 20 ms timeout.

namespace {

struct Receive {
    NativeSocket native{};
    uint32_t socket = 0;
    std::vector<GuestBuffer> buffers;
    uint32_t from = 0, from_length = 0, overlapped = 0, event = 0;
    bool done = false;
    uint32_t bytes = 0;
};

}  // namespace

struct Sockets::Worker {
    // The thread of one socket. `stop` is set when the socket closes or the sockets end.
    struct Thread {
        std::thread thread;
        bool stop = false;
    };
    std::mutex mutex;
    std::condition_variable wake;
    std::map<uint32_t, Receive> receives;                  // by guest WSAOVERLAPPED address
    std::map<uint32_t, std::unique_ptr<Thread>> threads;  // by guest socket handle
    uint8_t *base = nullptr;
    bool stop = false;
};

namespace {

// Reborn's ReceiveNow: one receive without blocking into the guest's buffers. The byte count, or -1 with the
// Winsock error. WSAECONNRESET (an ICMP port unreachable for an earlier send, on Windows) is read past, and a
// packet from an address the game never sent to is dropped and the next one read.
template <typename Allowed>
int receive_now(Receive &r, uint8_t *base, uint32_t *error, Platform &platform, const Config &config,
                Allowed &&allowed)
{
    const size_t total = total_length(r.buffers);
    std::vector<uint8_t> data(total ? total : 1);
    for (;;) {
        sockaddr_in host{};
        native_socklen size = sizeof(host);
        const int n = ::recvfrom(r.native, reinterpret_cast<char *>(data.data()), static_cast<int>(total), 0,
                                 reinterpret_cast<sockaddr *>(&host), &size);
        if (n < 0) {
            *error = host_socket_error();
            if (*error == wsa::econnreset)
                continue;
            return -1;
        }
        if (!allowed(host.sin_addr.s_addr, host.sin_port))
            continue;
        scatter(base, r.buffers, data.data(), static_cast<size_t>(n));
        host.sin_port = guest_source_port(host.sin_addr.s_addr, host.sin_port);
        uint32_t ip = host.sin_addr.s_addr;
        if (platform.self_hosted_receive(ip, host.sin_port))
            host.sin_addr.s_addr = ip;
        if (r.from)
            write_guest_inet(base, r.from, InetAddress{host.sin_port, host.sin_addr.s_addr});
        if (r.from_length)
            store_be32(base, r.from_length, layout::sockaddr_in::size);
        if (config.trace) {
            std::string bytes;
            if (config.dump) {
                char byte[4];
                for (int i = 0; i < n && i < 4096; ++i) {
                    std::snprintf(byte, sizeof byte, "%02X", data[size_t(i)]);
                    bytes += (i ? "" : " data ");
                    bytes += byte;
                }
            }
            platform.log("BF NET WSARecvFrom socket " + hex8(r.socket) + " " + std::to_string(n) + " bytes from " +
                         format_ip_port(host.sin_addr.s_addr, host.sin_port) + bytes);
        }
        return n;
    }
}

}  // namespace

Sockets::Sockets(Platform &platform, const Config &config)
    : platform_(platform), config_(config), worker_(std::make_unique<Worker>())
{
    for (auto &c : calls_)
        c.store(0);
}

Sockets::~Sockets()
{
    {
        std::lock_guard lock(worker_->mutex);
        worker_->stop = true;
    }
    worker_->wake.notify_all();
    for (auto &[socket, t] : worker_->threads)
        if (t->thread.joinable())
            t->thread.join();
}

size_t Sockets::receive_threads()
{
    std::lock_guard lock(worker_->mutex);
    return worker_->threads.size();
}

// The worker of one socket: waits for the socket while a receive of it is pending, then receives. The 20 ms timeout
// only makes it see `stop`; a receive added meanwhile is for this socket, so the select already waits for it.
// `ended` is the `stop` of its own Thread, which lives until it is joined. The thread must not look itself up in
// `threads`: a socket that closes before the thread had its first turn has taken it out of there.
void Sockets::receive_loop(uint32_t socket, NativeSocket native, const bool &ended)
{
    Worker &p = *worker_;
    std::unique_lock lock(p.mutex);
    std::vector<NativeWait> waits(1);
    waits[0].socket = native;
    waits[0].read = true;
    while (!p.stop && !ended) {
        bool waiting = false;
        for (auto &[ovl, rv] : p.receives)
            waiting = waiting || (rv.socket == socket && !rv.done);
        if (!waiting) {
            p.wake.wait(lock);
            continue;
        }
        lock.unlock();
        const int ready = native_wait(waits, 20000);
        lock.lock();
        if (ready <= 0 || p.stop || ended)
            continue;
        for (auto &[ovl, rv] : p.receives) {
            if (rv.socket != socket || rv.done)
                continue;
            uint32_t err = 0;
            const int got = receive_now(rv, p.base, &err, platform_, config_,
                                        [this](uint32_t ip, uint16_t port) { return sender_allowed(ip, port); });
            if (got >= 0) {
                rv.done = true;
                rv.bytes = static_cast<uint32_t>(got);
                complete_overlapped(p.base, rv.overlapped, rv.bytes);
                if (rv.event)
                    platform_.signal_event_from_host(rv.event);
            }
        }
    }
}

// The close of a socket: its pending receives end with WSAECANCELLED in their overlapped and their event set, as
// SDK 0.12's CancelReceive does them, and its worker ends before the host socket closes (so the worker never
// selects on a closed or reused host socket). A receive that finished and was not collected stays.
void Sockets::end_receives(uint32_t socket)
{
    Worker &p = *worker_;
    std::unique_ptr<Worker::Thread> thread;
    {
        std::lock_guard lock(p.mutex);
        for (auto it = p.receives.begin(); it != p.receives.end();) {
            Receive &rv = it->second;
            if (rv.socket != socket || rv.done) {
                ++it;
                continue;
            }
            store_be32(p.base, rv.overlapped + layout::overlapped::internal_high, 0);
            publish_be32(p.base, rv.overlapped + layout::overlapped::internal, wsa::ecancelled);
            if (rv.event)
                platform_.signal_event_from_host(rv.event);
            it = p.receives.erase(it);
        }
        auto t = p.threads.find(socket);
        if (t != p.threads.end()) {
            t->second->stop = true;
            thread = std::move(t->second);
            p.threads.erase(t);
        }
    }
    p.wake.notify_all();
    if (thread && thread->thread.joinable())
        thread->thread.join();
}

size_t Sockets::pending_receives()
{
    std::lock_guard lock(worker_->mutex);
    size_t n = 0;
    for (auto &[ovl, r] : worker_->receives)
        n += r.done ? 0 : 1;
    return n;
}

bool Sockets::sender_allowed(uint32_t ip, uint16_t port)
{
    const SenderFilter::Verdict v =
        filter_.allowed(ip, port, SenderFilter::Clock::now(), platform_.accept_all_senders());
    if (v.log_drop)
        platform_.log("BF NET dropped " + std::to_string(v.dropped) +
                      " packet(s) so far from addresses this game never sent to (this one from " +
                      format_ip_port(ip, port) + ")");
    return v.allowed;
}

// ---------------------------------------------------------------------------------------------------------------
// The trace and the call counts.

// Reborn's TraceResult (socket_fixes.cpp): every call that moved data or failed with something other than "would
// block", the first 200; would block results the first time per socket, then every 500th.
void Sockets::trace_result(const char *name, uint32_t socket, uint32_t length, const std::string &extra,
                           uint32_t result, uint32_t error)
{
    if (!config_.trace)
        return;
    if (error != wsa::ewouldblock) {
        if (traced_lines_.fetch_add(1) < 200)
            platform_.log(std::string("BF NET ") + name + " socket " + hex8(socket) + " length " +
                          std::to_string(length) + extra + " -> " + hex8(result) + " error " + std::to_string(error));
        return;
    }
    static std::mutex mutex;
    static std::map<uint32_t, uint32_t> counts;
    std::lock_guard lock(mutex);
    const uint32_t n = ++counts[socket];
    if (n == 1 || n % 500 == 0)
        platform_.log(std::string("BF NET ") + name + " socket " + hex8(socket) + " would block (x" +
                      std::to_string(n) + ")");
}

void Sockets::count(Entry e)
{
    const uint64_t n = calls_[static_cast<int>(e)].fetch_add(1) + 1;
    if (!config_.count_log)
        return;
    uint64_t m = n;
    while (m >= 10 && m % 10 == 0)
        m /= 10;
    if (m == 1)
        platform_.log(std::string("BF platform net sockets: ") + entry_name(e) +
                      " answered by our entry (T-0049), " + std::to_string(n) + " calls; " +
                      std::to_string(table_.size()) + " sockets open");
}

void Sockets::not_socket(Regs &r, uint32_t error)
{
    platform_.set_last_error(r, error);
    r.r3 = r3_of_u32(socket_error);
}

void Sockets::call(Entry e, Regs &r, uint8_t *base)
{
    const Regs in = r;
    switch (e) {
    case Entry::WSAStartup: wsa_startup(r, base); break;
    case Entry::WSACleanup: r.r3 = 0; break;  // ReXGlue: does nothing, the host's Winsock stays up
    case Entry::socket: socket(r); break;
    case Entry::closesocket: closesocket(r); break;
    case Entry::shutdown: shutdown(r); break;
    case Entry::ioctlsocket: ioctlsocket(r, base); break;
    case Entry::setsockopt: setsockopt(r, base); break;
    case Entry::getsockopt: getsockopt(r, base); break;
    case Entry::getsockname: socket_name(r, base, false); break;
    case Entry::getpeername: socket_name(r, base, true); break;
    case Entry::bind: bind(r, base); break;
    case Entry::connect: connect(r, base); break;
    case Entry::listen: listen(r); break;
    case Entry::accept: accept(r, base); break;
    case Entry::select: select(r, base); break;
    case Entry::WSAGetOverlappedResult: overlapped_result(r, base); break;
    case Entry::recv: recv(r, base); break;
    case Entry::WSARecv:  // ReXGlue's REX_EXPORT_STUB
        platform_.warn("__imp__NetDll_WSARecv STUB");
        break;
    case Entry::recvfrom: recvfrom(r, base); break;
    case Entry::WSARecvFrom: wsa_recvfrom(r, base); break;
    case Entry::send: send(r, base); break;
    case Entry::sendto: sendto(r, base); break;
    case Entry::inet_addr: inet_addr(r, base); break;
    case Entry::WSAGetLastError: r.r3 = r3_of_u32(platform_.last_error(r)); break;
    case Entry::WSASetLastError: platform_.set_last_error(r, r.r3_32()); break;  // void: r3 stays
    case Entry::WSACreateEvent: r.r3 = r3_of_u32(platform_.create_event(r)); break;
    case Entry::WSACloseEvent:
    case Entry::WSASetEvent:
    case Entry::WSAResetEvent: {
        // ReXGlue: ReleaseHandle, xeNtSetEvent(handle, nullptr), xeNtClearEvent; a failed status sets the DOS
        // error and gives 0, else 1.
        const uint32_t handle = r.r3_32();
        const uint32_t status = e == Entry::WSACloseEvent ? platform_.close_event(r, handle)
                                : e == Entry::WSASetEvent ? platform_.set_event(r, handle)
                                                          : platform_.reset_event(r, handle);
        if (xfailed(status)) {
            platform_.set_last_error(r, platform_.dos_error(status));
            r.r3 = 0;
        } else {
            r.r3 = 1;
        }
        break;
    }
    case Entry::WSAWaitForMultipleEvents: wait_events(r, base); break;
    case Entry::WSAFDIsSet: fd_is_set(r, base); break;
    case Entry::count: break;
    }
    count(e);
    if (config_.trace_calls) {
        platform_.log(std::string("BF NET SOCKETS ") + entry_name(e) + " (lr " + hex8(in.lr) + ") r3=" +
                      hex8(in.r3_32()) + " r4=" + hex8(in.r4) + " r5=" + hex8(in.r5) + " r6=" + hex8(in.r6) +
                      " r7=" + hex8(in.r7) + " r8=" + hex8(in.r8) + " r9=" + hex8(in.r9) + " r10=" + hex8(in.r10) +
                      " -> " + hex8(r.r3_32()) + (r.r3 >> 32 ? " (64 bit -1)" : "") + " error " +
                      std::to_string(platform_.last_error(r)));
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The entries, as SDK 0.12 answers them. Registers: r3 is the caller id where its entry takes one (all but the WSA
// event calls, WSAGetLastError, WSASetLastError, __WSAFDIsSet and inet_addr), then the Winsock arguments.

// WSAStartup(caller, version, data): ReXGlue's. Windows: the host's WSAStartup and its WSADATA copied; Linux:
// the version and two counts only.
void Sockets::wsa_startup(Regs &r, uint8_t *base)
{
    const uint16_t version = static_cast<uint16_t>(r.r4);
    const uint32_t data = r.r5;
    namespace w = layout::wsadata;
#if defined(_WIN32)
    WSADATA host;
    std::memset(&host, 0, sizeof host);
    const int ret = ::WSAStartup(version, &host);
    if (data) {
        store_be16(base, data + w::version, host.wVersion);
        store_be16(base, data + w::version_high, host.wHighVersion);
        std::memcpy(base + data + w::description, host.szDescription, w::description_copied);
        std::memcpy(base + data + w::system_status, host.szSystemStatus, w::system_status_copied);
        store_be16(base, data + w::max_sockets, host.iMaxSockets);
        store_be16(base, data + w::max_udpdg, host.iMaxUdpDg);
        // ReXGlue then loads the word at +0x190 and stores it back unchanged (a game that checks it): no change.
    }
    r.r3 = r3_of_u32(static_cast<uint32_t>(ret));
#else
    if (data) {
        store_be16(base, data + w::version, version);
        base[data + w::description] = 0;
        base[data + w::system_status] = 0;
        store_be16(base, data + w::max_sockets, 100);
        store_be16(base, data + w::max_udpdg, 1024);
    }
    r.r3 = 0;
#endif
}

namespace {

// The error of a call that the host refused, read before anything else can change it. WSAEINTR when the socket was
// closed under the call (SDK 0.12's CallError).
uint32_t call_error(const SocketRecord &s)
{
    const uint32_t host = host_socket_error();
    return s.closed ? wsa::eintr : host;
}

uint32_t send_error(const SocketRecord &s)
{
    const uint32_t host = host_send_error(s.native);
    return s.closed ? wsa::eintr : host;
}

// A datagram socket that was never bound has nothing to receive: Winsock says WSAEINVAL, Linux would wait or say
// "would block" (SDK 0.12's UnboundDatagram). Windows needs no help.
bool unbound_datagram([[maybe_unused]] SocketRecord &s)
{
#if !defined(_WIN32)
    if (s.type != 2 || s.bound)
        return false;
    sockaddr_in host{};
    native_socklen size = sizeof(host);
    if (::getsockname(s.native, reinterpret_cast<sockaddr *>(&host), &size) == 0 && host.sin_port != 0) {
        s.bound = true;
        return false;
    }
    errno = EINVAL;
    return true;
#else
    return false;
#endif
}

// The options the console knows, by its level and name, and the host's for them (SDK 0.12's kOptionRules). The
// guest's value is one big endian word in every case.
enum class OptionType { word, flag, linger, dont_linger, timeout, exclusive, no_delay };

struct Option {
    uint32_t level, name;
    OptionType type;
    bool read_only;
    int host_level, host_name;
};

#if defined(_WIN32)
constexpr int host_exclusive = SO_EXCLUSIVEADDRUSE;
#else
constexpr int host_exclusive = 0;
#endif

constexpr uint32_t guest_socket_level = 0xFFFF, guest_tcp_level = 6;

const Option *find_option(uint32_t level, uint32_t name)
{
    static constexpr Option options[] = {
        {guest_socket_level, 0x0002, OptionType::flag, true, SOL_SOCKET, SO_ACCEPTCONN},
        {guest_socket_level, 0x0004, OptionType::flag, false, SOL_SOCKET, SO_REUSEADDR},
        {guest_socket_level, 0x0020, OptionType::flag, false, SOL_SOCKET, SO_BROADCAST},
        {guest_socket_level, 0x0080, OptionType::linger, false, SOL_SOCKET, SO_LINGER},
        {guest_socket_level, ~0x0080u, OptionType::dont_linger, false, SOL_SOCKET, SO_LINGER},
        {guest_socket_level, ~0x0004u, OptionType::exclusive, false, SOL_SOCKET, host_exclusive},
        {guest_socket_level, 0x1001, OptionType::word, false, SOL_SOCKET, SO_SNDBUF},
        {guest_socket_level, 0x1002, OptionType::word, false, SOL_SOCKET, SO_RCVBUF},
        {guest_socket_level, 0x1005, OptionType::timeout, false, SOL_SOCKET, SO_SNDTIMEO},
        {guest_socket_level, 0x1006, OptionType::timeout, false, SOL_SOCKET, SO_RCVTIMEO},
        {guest_socket_level, 0x1008, OptionType::word, true, SOL_SOCKET, SO_TYPE},
        {guest_tcp_level, 0x0001, OptionType::no_delay, false, IPPROTO_TCP, TCP_NODELAY},
    };
    for (const Option &o : options)
        if (o.level == level && o.name == name)
            return &o;
    return nullptr;
}

template <typename T>
int host_set_option(NativeSocket s, const Option &o, const T &value)
{
    return ::setsockopt(s, o.host_level, o.host_name, reinterpret_cast<const char *>(&value), sizeof(value));
}

template <typename T>
int host_get_option(NativeSocket s, const Option &o, T &value)
{
    native_socklen size = sizeof(value);
    return ::getsockopt(s, o.host_level, o.host_name, reinterpret_cast<char *>(&value), &size);
}

}  // namespace

// socket(caller, af, type, protocol). VDP (254) is a UDP socket on the host. A stream socket sends at once, also
// small pieces. A failure gives the host's error and -1.
void Sockets::socket(Regs &r)
{
    const uint32_t af = r.r4, type = r.r5, protocol = r.r6;
    if (af > 0xFF)
        return not_socket(r, wsa::eafnosupport);
    if (type > 0xFF)
        return not_socket(r, wsa::esocktnosupport);
    if (protocol > 0xFF)
        return not_socket(r, wsa::eprotonosupport);
    const int host_protocol = protocol == 254 ? 17 : static_cast<int>(protocol);
    const NativeSocket native = ::socket(static_cast<int>(af), static_cast<int>(type), host_protocol);
    if (!native_valid(native))
        return not_socket(r, host_socket_error());
    auto record = std::make_shared<SocketRecord>();
    record->take(native);
    record->family = af;
    record->type = type;
    record->protocol = protocol;
    if (type == SOCK_STREAM)
        native_no_delay(native);
    const uint32_t handle = table_.insert(record);
    if (!handle)  // every handle of our block in use
        return not_socket(r, wsa::emfile);
    r.r3 = r3_of_u32(handle);
}

// closesocket(caller, socket): the handle is gone, a receive that waits is cancelled, and a call of another thread on
// the socket ends with WSAEINTR.
void Sockets::closesocket(Regs &r)
{
    const std::shared_ptr<SocketRecord> record = table_.remove(r.r4);
    if (!record)
        return not_socket(r, wsa::enotsock);
    record->closed = true;
    end_receives(r.r4);
    record->end_calls();
    r.r3 = 0;
}

// shutdown(caller, socket, how): an i32 result.
void Sockets::shutdown(Regs &r)
{
    const std::shared_ptr<SocketRecord> record = table_.find(r.r4);
    if (!record) {
        platform_.set_last_error(r, wsa::enotsock);
        r.r3 = r3_of_i32(-1);
        return;
    }
    const int ret = ::shutdown(record->native, static_cast<int32_t>(r.r5));
    if (ret == -1)
        platform_.set_last_error(r, call_error(*record));
    r.r3 = r3_of_i32(ret);
}

// ioctlsocket(caller, socket, cmd, arg): the host's ioctl (host_net.h).
void Sockets::ioctlsocket(Regs &r, uint8_t *base)
{
    const std::shared_ptr<SocketRecord> record = table_.find(r.r4);
    if (!record)
        return not_socket(r, wsa::enotsock);
    if (native_ioctl(record->native, r.r5, r.r6 ? base + r.r6 : nullptr) < 0)
        return not_socket(r, call_error(*record));
    if (r.r5 == guest_fionbio && r.r6)
        record->nonblocking = load_be32(base, r.r6) != 0;
    r.r3 = 0;
}

// setsockopt(caller, socket, level, name, value, length): the option and its value as the host has them. 0x5801 and
// 0x5802 (socket encryption) only clear a flag.
void Sockets::setsockopt(Regs &r, uint8_t *base)
{
    const std::shared_ptr<SocketRecord> record = table_.find(r.r4);
    if (!record)
        return not_socket(r, wsa::enotsock);
    const uint32_t level = r.r5, name = r.r6, value = r.r7, length = r.r8;
    if (level == guest_socket_level && (name == 0x5801 || name == 0x5802)) {
        record->secure = false;
        r.r3 = 0;
        return;
    }
    if (level != guest_socket_level && level != guest_tcp_level)
        return not_socket(r, wsa::einval);
    const Option *option = find_option(level, name);
    if (!option || option->read_only)
        return not_socket(r, wsa::enoprotoopt);
    if (!value || length < 4 || length > max_length)
        return not_socket(r, wsa::efault);
    const uint32_t word = load_be32(base, value);
    const NativeSocket s = record->native;
    int ret = 0;
    switch (option->type) {
    case OptionType::word: ret = host_set_option(s, *option, static_cast<int>(word)); break;
    case OptionType::flag: ret = host_set_option(s, *option, static_cast<int>(word != 0)); break;
    case OptionType::no_delay: break;  // it is always so
    case OptionType::linger:
    case OptionType::dont_linger: {
        linger v{};
        const bool plain = option->type == OptionType::linger;
        v.l_onoff = static_cast<decltype(v.l_onoff)>(plain ? word >> 16 : word == 0);
        v.l_linger = static_cast<decltype(v.l_linger)>(plain ? word & 0xFFFF : 0);
        ret = host_set_option(s, *option, v);
        break;
    }
    case OptionType::timeout: {
#if defined(_WIN32)
        ret = host_set_option(s, *option, static_cast<DWORD>(word));
#else
        timeval v{};
        v.tv_sec = word / 1000;
        v.tv_usec = (word % 1000) * 1000;
        ret = host_set_option(s, *option, v);
#endif
        break;
    }
    case OptionType::exclusive:
        if (host_exclusive)
            ret = host_set_option(s, *option, static_cast<int>(word != 0));
        break;
    }
    if (ret < 0)
        return not_socket(r, call_error(*record));
    r.r3 = 0;
}

// getsockopt(caller, socket, level, name, value, length): the same options, read.
void Sockets::getsockopt(Regs &r, uint8_t *base)
{
    const std::shared_ptr<SocketRecord> record = table_.find(r.r4);
    if (!record)
        return not_socket(r, wsa::enotsock);
    const uint32_t level = r.r5, name = r.r6, value = r.r7, length = r.r8;
    if (!value || !length)
        return not_socket(r, wsa::efault);
    if (level != guest_socket_level && level != guest_tcp_level)
        return not_socket(r, wsa::einval);
    const Option *option = find_option(level, name);
    if (!option)
        return not_socket(r, wsa::enoprotoopt);
    if (load_be32(base, length) < 4)
        return not_socket(r, wsa::efault);
    const NativeSocket s = record->native;
    uint32_t word = 0;
    int ret = 0;
    switch (option->type) {
    case OptionType::no_delay: word = 1; break;
    case OptionType::word:
    case OptionType::flag: {
        int v = 0;
        ret = host_get_option(s, *option, v);
        word = option->type == OptionType::word ? static_cast<uint32_t>(v) : v != 0;
        break;
    }
    case OptionType::linger:
    case OptionType::dont_linger: {
        linger v{};
        ret = host_get_option(s, *option, v);
        word = option->type == OptionType::linger
                   ? uint32_t(v.l_onoff != 0) << 16 | (static_cast<uint32_t>(v.l_linger) & 0xFFFF)
                   : v.l_onoff == 0;
        break;
    }
    case OptionType::timeout: {
#if defined(_WIN32)
        DWORD v = 0;
        ret = host_get_option(s, *option, v);
        word = v;
#else
        timeval v{};
        ret = host_get_option(s, *option, v);
        word = static_cast<uint32_t>(v.tv_sec * 1000 + v.tv_usec / 1000);
#endif
        break;
    }
    case OptionType::exclusive:
        if (host_exclusive) {
            int v = 0;
            ret = host_get_option(s, *option, v);
            word = v != 0;
        }
        break;
    }
    if (ret < 0)
        return not_socket(r, call_error(*record));
    store_be32(base, value, word);
    store_be32(base, length, 4);
    r.r3 = 0;
}

// getsockname and getpeername(caller, socket, name, length): the port as the guest knows it (the Linux move undone).
// Its own address is always 0.0.0.0, and a socket that has no port yet says WSAEINVAL.
void Sockets::socket_name(Regs &r, uint8_t *base, bool peer)
{
    const uint32_t name = r.r5, length_ptr = r.r6;
    const std::shared_ptr<SocketRecord> record = table_.find(r.r4);
    if (!record)
        return not_socket(r, wsa::enotsock);
    if (!name || !length_ptr || load_be32(base, length_ptr) < layout::sockaddr_in::size)
        return not_socket(r, wsa::efault);
    sockaddr_in host{};
    native_socklen size = sizeof(host);
    const int ret = peer ? ::getpeername(record->native, reinterpret_cast<sockaddr *>(&host), &size)
                         : ::getsockname(record->native, reinterpret_cast<sockaddr *>(&host), &size);
    if (ret != 0)
        return not_socket(r, call_error(*record));
    if (!peer && host.sin_port == 0)
        return not_socket(r, wsa::einval);
    const uint32_t ip = peer ? host.sin_addr.s_addr : 0;
    const uint16_t port = peer ? guest_source_port(ip, host.sin_port) : guest_own_port(host.sin_port);
    write_guest_inet(base, name, InetAddress{port, ip});
    write_guest_inet_length(base, length_ptr);
    r.r3 = 0;
}

// Whether the length a guest gives with an address is one (SDK 0.12's IsValidNameLength).
static bool valid_name_length(uint32_t length)
{
    return length >= layout::sockaddr_in::size && length <= max_length;
}

// bind(caller, socket, name, length): with Reborn's rules (the unattended loopback bind, the Linux port move) and its
// log lines.
void Sockets::bind(Regs &r, uint8_t *base)
{
    const uint32_t handle = r.r4, addr = r.r5, length = r.r6;
    if (config_.loopback_only)
        rewrite_bind_to_loopback(base, addr, config_.loopback);
    uint16_t guest_port = 0, host_port = 0;
    if (addr) {
        std::memcpy(&guest_port, base + addr + layout::sockaddr_in::port, 2);
        host_port = host_bind_port(guest_port);
        if (host_port != guest_port)
            std::memcpy(base + addr + layout::sockaddr_in::port, &host_port, 2);
    }

    const std::shared_ptr<SocketRecord> record = table_.find(handle);
    if (!record) {
        not_socket(r, wsa::enotsock);
    } else if (!valid_name_length(length)) {
        not_socket(r, wsa::efault);
    } else {
        HostAddress host;
        if (addr)
            host = host_address_from_guest(base, addr);
        if (::bind(record->native, addr ? host.get() : nullptr, sizeof(sockaddr_in)) < 0)
            not_socket(r, call_error(*record));
        else
            r.r3 = 0;
    }

    if (addr && host_port != guest_port) {
        std::memcpy(base + addr + layout::sockaddr_in::port, &guest_port, 2);
        platform_.log("BF SOCKET bind " + hex8(handle) + ": port " + std::to_string(swap16(guest_port)) + " is " +
                      std::to_string(swap16(host_port)) + " on this host (ports below 1024 need root)");
    }
    if (addr)
        platform_.log("BF SOCKET bind " + hex8(handle) + " to " + format_address(base + addr) + " -> " +
                      std::to_string(static_cast<int32_t>(r.r3_32())));
}

// connect(caller, socket, name, length): the guest's bytes as they are. A connection that a non blocking socket has
// only begun is WSAEWOULDBLOCK, which the game takes for "not yet".
void Sockets::connect(Regs &r, uint8_t *base)
{
    const std::shared_ptr<SocketRecord> record = table_.find(r.r4);
    if (!record)
        return not_socket(r, wsa::enotsock);
    if (!valid_name_length(r.r6))
        return not_socket(r, wsa::efault);
    HostAddress host;
    if (r.r5)
        host = host_address_from_guest(base, r.r5);
    if (::connect(record->native, r.r5 ? host.get() : nullptr, sizeof(sockaddr_in)) < 0)
        return not_socket(r, call_error(*record));
    r.r3 = 0;
}

// listen(caller, socket, backlog).
void Sockets::listen(Regs &r)
{
    const std::shared_ptr<SocketRecord> record = table_.find(r.r4);
    if (!record)
        return not_socket(r, wsa::enotsock);
    if (::listen(record->native, static_cast<int32_t>(r.r5)) < 0)
        return not_socket(r, call_error(*record));
    r.r3 = 0;
}

// accept(caller, socket, addr, addrlen): no address pointer is WSAEFAULT. The new socket is blocking or not as the
// listener is. The guest's address and length are written only when a connection came.
void Sockets::accept(Regs &r, uint8_t *base)
{
    const uint32_t addr = r.r5, addrlen = r.r6;
    if (!addr)
        return not_socket(r, wsa::efault);
    const std::shared_ptr<SocketRecord> record = table_.find(r.r4);
    if (!record)
        return not_socket(r, wsa::enotsock);
    const uint32_t guest_length = addrlen ? load_be32(base, addrlen) : 0;
    sockaddr_in host{};
    native_socklen host_length = sizeof(host);
    const NativeSocket native = ::accept(record->native, reinterpret_cast<sockaddr *>(&host), &host_length);
    if (!native_valid(native))
        return not_socket(r, call_error(*record));
    auto accepted = std::make_shared<SocketRecord>();
    accepted->take(native);
    accepted->family = record->family;
    accepted->type = record->type;
    accepted->protocol = record->protocol;
    accepted->nonblocking = record->nonblocking.load();
    native_set_nonblocking(native, accepted->nonblocking);
    if (accepted->type == SOCK_STREAM)
        native_no_delay(native);
    const uint32_t handle = table_.insert(accepted);
    if (!handle)
        return not_socket(r, wsa::emfile);
    store_be16(base, addr, host.sin_family);
    // SDK 0.12 writes the 16 bytes whatever room the guest names; ours no more than the room.
    const uint32_t copy = guest_length >= 2 ? std::min<uint32_t>(guest_length - 2, 14) : 0;
    std::memcpy(base + addr + 2, reinterpret_cast<const uint8_t *>(&host) + 2, copy);
    if (addrlen)
        store_be32(base, addrlen, layout::sockaddr_in::size);
    r.r3 = r3_of_u32(handle);
}

// select(caller, nfds, readfds, writefds, exceptfds, timeout): an i32 result. Every handle of the sets must be a
// socket of ours, or the call is WSAENOTSOCK; no socket at all is WSAEINVAL. Written back with only the ready
// sockets, the rest of each array left as it was. The timeout goes through ReXGlue's guest time scale.
void Sockets::select(Regs &r, uint8_t *base)
{
    struct Asked {
        std::shared_ptr<SocketRecord> socket;
        uint32_t handle;
    };
    const uint32_t guest_sets[3] = {r.r5, r.r6, r.r7};
    std::vector<Asked> asked;
    std::vector<NativeWait> waits;
    size_t counts[3] = {};
    for (int s = 0; s < 3; ++s) {
        if (!guest_sets[s])
            continue;
        const uint32_t count = std::min(load_be32(base, guest_sets[s] + layout::fd_set::count),
                                        layout::fd_set::capacity);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t handle = load_be32(base, guest_sets[s] + layout::fd_set::handles + 4 * i);
            std::shared_ptr<SocketRecord> record = table_.find(handle);
            if (!record) {
                platform_.set_last_error(r, wsa::enotsock);
                r.r3 = r3_of_i32(-1);
                return;
            }
            NativeWait w;
            w.socket = record->native;
            w.read = s == 0;
            w.write = s == 1;
            w.except = s == 2;
            waits.push_back(w);
            asked.push_back({std::move(record), handle});
        }
        counts[s] = count;
    }
    if (waits.empty()) {
        platform_.set_last_error(r, wsa::einval);
        r.r3 = r3_of_i32(-1);
        return;
    }
    int64_t timeout_us = -1;
    if (r.r8) {
        int32_t seconds = static_cast<int32_t>(load_be32(base, r.r8 + layout::timeval::seconds));
        int32_t micros = static_cast<int32_t>(load_be32(base, r.r8 + layout::timeval::micros));
        platform_.scale_timeval(seconds, micros);
        timeout_us = std::max<int64_t>(int64_t(seconds) * 1000000 + micros, 0);
    }
    int ret = native_wait(waits, timeout_us);
    uint32_t error = ret < 0 ? host_socket_error() : 0;
    for (const Asked &a : asked)
        if (a.socket->closed) {
            ret = -1;
            error = wsa::eintr;
        }
    if (ret < 0) {
        platform_.set_last_error(r, error);
        r.r3 = r3_of_i32(-1);
        return;
    }
    size_t at = 0;
    for (int s = 0; s < 3; ++s) {
        if (!guest_sets[s])
            continue;
        uint32_t ready = 0;
        for (size_t i = 0; i < counts[s]; ++i, ++at)
            if (waits[at].can_read || waits[at].can_write || waits[at].is_except)
                store_be32(base, guest_sets[s] + layout::fd_set::handles + 4 * ready++, asked[at].handle);
        store_be32(base, guest_sets[s] + layout::fd_set::count, ready);
    }
    r.r3 = r3_of_i32(ret);
}

// __WSAFDIsSet(socket, set): ReXGlue's. 1 when the handle is among the set's first entries (at most 64).
void Sockets::fd_is_set(Regs &r, uint8_t *base)
{
    const uint32_t handle = r.r3_32(), set = r.r4;
    const uint32_t count = std::min(load_be32(base, set + layout::fd_set::count), layout::fd_set::capacity);
    for (uint32_t i = 0; i < count; ++i) {
        if (load_be32(base, set + layout::fd_set::handles + 4 * i) == handle) {
            r.r3 = 1;
            return;
        }
    }
    r.r3 = 0;
}

// inet_addr(text): ReXGlue's. The host's inet_addr, byte swapped into the guest's order; a null pointer gives -1,
// an empty string 0 (the console's older inet_addr).
void Sockets::inet_addr(Regs &r, uint8_t *base)
{
    const uint32_t text = r.r3_32();
    if (!text) {
        r.r3 = r3_of_u32(0xFFFFFFFFu);
        return;
    }
    const char *s = reinterpret_cast<const char *>(base + text);
    const uint32_t addr = static_cast<uint32_t>(::inet_addr(s));
    if (addr == 0xFFFFFFFFu && !*s) {
        r.r3 = 0;
        return;
    }
    r.r3 = r3_of_u32(__builtin_bswap32(addr));
}

// recv(caller, socket, buffer, length, flags): Reborn's. The host error read right after the call.
void Sockets::recv(Regs &r, uint8_t *base)
{
    const uint32_t handle = r.r4, buf = r.r5, length = r.r6;
    const std::shared_ptr<SocketRecord> record = table_.find(handle);
    if (!record) {
        not_socket(r, wsa::enotsock);
        trace_result("recv", handle, length, " (not a socket)", r.r3_32(), wsa::enotsock);
        return;
    }
    if (length > max_length)
        return not_socket(r, wsa::efault);
    int result = unbound_datagram(*record) ? -1
                                           : ::recv(record->native, reinterpret_cast<char *>(base + buf),
                                                    static_cast<int>(length), static_cast<int>(r.r7));
    if (result == 0 && record->closed)
        result = -1;
    const uint32_t error = result < 0 ? call_error(*record) : 0;
    if (result < 0)
        platform_.set_last_error(r, error);
    r.r3 = r3_of_u32(static_cast<uint32_t>(result));
    trace_result("recv", handle, length, {}, r.r3_32(), error);
}

// send(caller, socket, buffer, length, flags): Reborn's.
void Sockets::send(Regs &r, uint8_t *base)
{
    const uint32_t handle = r.r4, buf = r.r5, length = r.r6;
    const std::shared_ptr<SocketRecord> record = table_.find(handle);
    if (!record) {
        not_socket(r, wsa::enotsock);
        trace_result("send", handle, length, " (not a socket)", r.r3_32(), wsa::enotsock);
        return;
    }
    if (length > max_length)
        return not_socket(r, wsa::efault);
    const int result = ::send(record->native, reinterpret_cast<const char *>(base + buf), static_cast<int>(length),
                              static_cast<int>(r.r7));
    const uint32_t error = result < 0 ? send_error(*record) : 0;
    if (result < 0)
        platform_.set_last_error(r, error);
    r.r3 = r3_of_u32(static_cast<uint32_t>(result));
    trace_result("send", handle, length, {}, r.r3_32(), error);
}

namespace {

// Reborn's DevCountSend (developer builds, BF_DEV_SENDS=1): datagrams sent to each address, logged every 5 s.
void dev_count_send(Platform &platform, const uint8_t *base, uint32_t to)
{
    if (!to)
        return;
    static std::mutex mutex;
    static std::map<std::string, uint32_t> counts;
    static auto since = std::chrono::steady_clock::now();
    std::lock_guard lock(mutex);
    ++counts[format_address(base + to)];
    const auto now = std::chrono::steady_clock::now();
    if (now - since > std::chrono::seconds(5)) {
        std::string line;
        for (const auto &[address, n] : counts)
            line += " " + address + " " + std::to_string(n);
        platform.log("BF dev sends in 5 s:" + line);
        counts.clear();
        since = now;
    }
}

}  // namespace

// sendto(caller, socket, buffer, length, flags, to, tolen): Reborn's. The guest's port and address bytes as they
// are, a match this PC hosts reached through 127.0.0.1, the Linux port move, and the destination noted for the
// sender filter. The guest's tolen is not read (16).
void Sockets::sendto(Regs &r, uint8_t *base)
{
    const uint32_t handle = r.r4, buf = r.r5, length = r.r6, to = r.r8;
    const std::shared_ptr<SocketRecord> record = table_.find(handle);
    if (!record) {
        if (config_.trace)
            platform_.log("BF NET handle " + hex8(handle) + " is not a socket: no socket of ours");
        return not_socket(r, wsa::enotsock);
    }
    if (length > max_length)
        return not_socket(r, wsa::efault);
    sockaddr_in host{};
    if (to) {
        host.sin_family = AF_INET;
        const InetAddress guest = read_guest_inet(base, to);
        host.sin_port = guest.port;
        host.sin_addr.s_addr = guest.ip;
        uint32_t ip = host.sin_addr.s_addr;
        if (platform_.self_hosted_send(ip, host.sin_port))
            host.sin_addr.s_addr = ip;
        host.sin_port = host_send_port(host.sin_addr.s_addr, host.sin_port);
        filter_.note_sent(host.sin_addr.s_addr, host.sin_port, SenderFilter::Clock::now());
    }
    const int result = ::sendto(record->native, reinterpret_cast<const char *>(base + buf), static_cast<int>(length),
                                static_cast<int>(r.r7), to ? reinterpret_cast<sockaddr *>(&host) : nullptr,
                                to ? static_cast<native_socklen>(sizeof(host)) : 0);
    uint32_t error = 0;
    if (result < 0) {
        error = send_error(*record);
        platform_.set_last_error(r, error);
    }
    r.r3 = r3_of_u32(static_cast<uint32_t>(result));
    if (config_.dev_sends && result >= 0)
        dev_count_send(platform_, base, to);
    if (config_.trace) {
        std::string extra = (to ? " to " + format_address(base + to) : std::string()) +
                            format_data(base + buf, static_cast<int>(length), r.lr, config_.dump);
        if (stacks_.fetch_add(1) < 3) {
            // Reborn's GuestStack: the saved link registers up the back chain, stack frames only.
            extra += " stack";
            uint32_t sp = r.r1;
            for (int i = 0; i < 14 && sp >= 0x70000000u && sp < 0x7FFFFFF0u; ++i) {
                const uint32_t back = platform_.guest_readable(base, sp, 4) ? load_be32(base, sp) : 0;
                if (back <= sp || back >= 0x80000000u)
                    break;
                extra += " " + hex8(platform_.guest_readable(base, back - 8, 4) ? load_be32(base, back - 8) : 0);
                sp = back;
            }
        }
        trace_result("sendto", handle, length, extra, r.r3_32(), error);
    }
}

// recvfrom(caller, socket, buffer, length, flags, from, fromlen): Reborn's. Into a buffer of ours first, so a
// datagram from an address the game never sent to is dropped unseen and the next one read (a peek takes the
// dropped one off the queue). The sender in network order as it is, the Linux port move undone, a match this PC
// hosts reading as from its public address.
void Sockets::recvfrom(Regs &r, uint8_t *base)
{
    const uint32_t handle = r.r4, buf = r.r5, length = r.r6, from = r.r8, from_length = r.r9;
    const std::shared_ptr<SocketRecord> record = table_.find(handle);
    if (!record) {
        if (config_.trace)
            platform_.log("BF NET handle " + hex8(handle) + " is not a socket: no socket of ours");
        return not_socket(r, wsa::enotsock);
    }
    if (length > max_length)
        return not_socket(r, wsa::efault);
    if (unbound_datagram(*record))
        return not_socket(r, call_error(*record));
    thread_local std::vector<uint8_t> data;
    data.resize(std::max<size_t>(length, 1));
    const int flags = static_cast<int>(r.r7);
    constexpr int msg_peek = 2;
    sockaddr_in host{};
    int result = -1;
    for (;;) {
        host = {};
        native_socklen size = sizeof(host);
        result = ::recvfrom(record->native, reinterpret_cast<char *>(data.data()), static_cast<int>(length), flags,
                            reinterpret_cast<sockaddr *>(&host), &size);
        if (result < 0 || sender_allowed(host.sin_addr.s_addr, host.sin_port))
            break;
        if (flags & msg_peek) {
            sockaddr_in junk{};
            native_socklen junk_size = sizeof(junk);
            ::recvfrom(record->native, reinterpret_cast<char *>(data.data()), static_cast<int>(length),
                       flags & ~msg_peek, reinterpret_cast<sockaddr *>(&junk), &junk_size);
        }
    }
    if (result == 0 && record->closed)
        result = -1;
    uint32_t error = 0;
    if (result < 0) {
        error = call_error(*record);
        platform_.set_last_error(r, error);
    } else {
        if (result > 0)
            std::memcpy(base + buf, data.data(), static_cast<size_t>(result));
        host.sin_port = guest_source_port(host.sin_addr.s_addr, host.sin_port);
        uint32_t ip = host.sin_addr.s_addr;
        if (platform_.self_hosted_receive(ip, host.sin_port))
            host.sin_addr.s_addr = ip;
        if (from)
            write_guest_inet(base, from, InetAddress{host.sin_port, host.sin_addr.s_addr});
        if (from_length)
            write_guest_inet_length(base, from_length);
    }
    r.r3 = r3_of_u32(static_cast<uint32_t>(result));
    if (config_.trace)
        trace_result("recvfrom", handle, length,
                     result >= 0 && from ? " from " + format_address(base + from) +
                                               format_data(base + buf, result, r.lr, config_.dump)
                                         : std::string(),
                     r.r3_32(), error);
}

// WSARecvFrom(caller, socket, buffers, count, bytes, flags, from, fromlen, overlapped, routine): Reborn's. Data now:
// 0, the byte count and flags written, the overlapped completed and its event set. Would block with an overlapped:
// -1 with WSA_IO_PENDING, and the worker completes it. Else -1 with the error.
void Sockets::wsa_recvfrom(Regs &r, uint8_t *base)
{
    const uint32_t handle = r.r4, buffers = r.r5, count = r.r6, bytes_ptr = r.r7, flags_ptr = r.r8;
    const uint32_t overlapped = recvfrom_overlapped(base, r.r1);
    const std::shared_ptr<SocketRecord> record = table_.find(handle);
    if (!record)
        return not_socket(r, wsa::enotsock);
    if (!buffers)
        return not_socket(r, wsa::efault);
    if (unbound_datagram(*record))
        return not_socket(r, call_error(*record));
    Receive rec;
    rec.native = record->native;
    rec.socket = handle;
    // SDK 0.12 receives into the first buffer only and does not read the count.
    (void)count;
    rec.buffers = read_wsabufs(base, buffers, 1);
    rec.from = r.r9;
    rec.from_length = r.r10;
    rec.overlapped = overlapped;
    rec.event = overlapped_event(base, overlapped);

    uint32_t error = 0;
    const int n = receive_now(rec, base, &error, platform_, config_,
                              [this](uint32_t ip, uint16_t port) { return sender_allowed(ip, port); });
    if (n >= 0) {
        recvfrom_done_now(base, bytes_ptr, flags_ptr, overlapped, static_cast<uint32_t>(n));
        if (overlapped && rec.event)
            platform_.signal_event_from_host(rec.event);
        r.r3 = 0;
        return;
    }
    if (error != wsa::ewouldblock || !overlapped)
        return not_socket(r, error);

    // SDK 0.12 marks the overlapped as not complete and clears its event before the worker takes it, so a wait on
    // an event left set by the last receive does not end at once. Reborn 0.4.8 left both as they were.
    store_be32(base, overlapped + layout::overlapped::internal_high, 0);
    publish_be32(base, overlapped + layout::overlapped::internal, wsa::io_incomplete);
    if (rec.event)
        platform_.reset_event(r, rec.event);

    Worker &w = *worker_;
    uint32_t refused = 0;
    {
        std::lock_guard lock(w.mutex);
        // Closed by another thread since the look above: end_receives has been here or waits for the lock. A worker made
        // behind it would never end.
        if (record->closed)
            refused = wsa::eintr;
        else if (!w.threads.contains(handle)) {
            auto t = std::make_unique<Worker::Thread>();
            const NativeSocket native = record->native;
            try {
                t->thread = platform_.begin_thread([this, handle, native, &ended = t->stop] {
                    name_this_thread("BF Receive");
                    receive_loop(handle, native, ended);
                });
                w.threads.emplace(handle, std::move(t));
            } catch (const std::system_error &) {
                refused = wsa::enobufs;
            }
        }
        if (!refused) {
            w.base = base;
            w.receives[overlapped] = std::move(rec);
        }
    }
    if (refused) {
        // The overlapped says so too: a game that asks for it all the same must not wait for good.
        publish_be32(base, overlapped + layout::overlapped::internal, refused);
        if (refused == wsa::enobufs)
            platform_.warn("BF net: the PC gives no more threads: a receive that would wait is refused");
        return not_socket(r, refused);
    }
    w.wake.notify_all();
    platform_.set_last_error(r, wsa::io_pending);
    r.r3 = r3_of_u32(socket_error);
}

// WSAGetOverlappedResult(caller, socket, overlapped, bytes, wait, flags): Reborn's. Not pending with us: what the
// overlapped says, 1, or 0 with the status as the error when its status is not 0 (SDK 0.12's rule). Done: the bytes, 1,
// and the receive forgotten. Still pending: 0 with WSA_IO_INCOMPLETE, after up to an hour of polling every 5 ms when
// asked to wait. The socket argument is not read.
void Sockets::overlapped_result(Regs &r, uint8_t *base)
{
    const uint32_t overlapped = r.r5, bytes_ptr = r.r6, wait = r.r7, flags_ptr = r.r8;
    Worker &p = *worker_;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(wait ? 3600 : 0);
    std::unique_lock lock(p.mutex);
    for (;;) {
        auto it = p.receives.find(overlapped);
        if (it == p.receives.end()) {
            overlapped_result_from_guest(base, overlapped, bytes_ptr, flags_ptr);
            // SDK 0.12: a status in the overlapped is the error and the result 0. Ours write 0 there, so this is
            // the receive a close ended (WSAECANCELLED), or a status the game wrote itself.
            const uint32_t status = load_be32(base, overlapped + layout::overlapped::internal);
            if (status) {
                platform_.set_last_error(r, status);
                r.r3 = 0;
                return;
            }
            r.r3 = 1;
            return;
        }
        if (it->second.done) {
            overlapped_result_done(base, bytes_ptr, flags_ptr, it->second.bytes);
            p.receives.erase(it);
            r.r3 = 1;
            return;
        }
        if (std::chrono::steady_clock::now() >= deadline)
            break;
        lock.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        lock.lock();
    }
    lock.unlock();
    platform_.set_last_error(r, wsa::io_incomplete);
    r.r3 = 0;
}

// WSAWaitForMultipleEvents(count, events, wait_all, timeout ms, alertable): Reborn's (common/wsa_wait.h). The wait
// is the kernel's, through the platform.
void Sockets::wait_events(Regs &r, uint8_t *base)
{
    (void)base;
    const uint32_t count = r.r3_32(), events = r.r4, wait_all = r.r5, timeout_ms = r.r6, alertable = r.r7;
    const WsaWaitPlan plan = plan_wsa_wait(count, events, wait_all, timeout_ms);
    if (plan.invalid) {
        platform_.set_last_error(r, wsa::invalid_parameter);
        r.r3 = r3_of_u32(socket_error);
        return;
    }
    uint32_t status;
    do {
        const uint64_t ticks = plan.ticks;
        status = platform_.wait_events(r, count, events, plan.wait_type, plan.wait_mode, alertable,
                                       plan.has_timeout ? &ticks : nullptr);
    } while (wsa_wait_again(status, alertable));
    const WsaWaitResult result = wsa_wait_result(status, count);
    if (result.set_error)
        platform_.set_last_error(r, platform_.dos_error(status));
    r.r3 = r3_of_u32(result.r3);
}

}  // namespace bf::net::sockets
