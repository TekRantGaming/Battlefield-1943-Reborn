// Host tests of port/platform/net/common, without the game. Each check states the Reborn 0.4.8 behaviour it
// holds the code to (the source file and function in the comment). Run: python -I port/platform/net/common/tests/run.py

#include <chrono>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../guest.h"
#include "../layout.h"
#include "../online_answers.h"
#include "../overlapped.h"
#include "../ports.h"
#include "../secure_address.h"
#include "../sender_filter.h"
#include "../sockaddr.h"
#include "../wsa_error.h"
#include "../wsa_wait.h"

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

// A small guest memory: guest address 0 is the start of the vector.
struct Guest {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(0x10000, 0xEE);
    uint8_t *base() { return bytes.data(); }
};

// A network order port as held in memory, from its number.
uint16_t net_port(uint16_t number)
{
    return swap16(number);
}

// A network order address as held in memory, from its four parts.
uint32_t net_ip(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    const uint8_t bytes[4] = {a, b, c, d};
    uint32_t ip;
    std::memcpy(&ip, bytes, 4);
    return ip;
}

void test_guest_memory()
{
    Guest g;
    store_be32(g.base(), 0x100, 0x11223344u);
    CHECK(g.bytes[0x100] == 0x11 && g.bytes[0x103] == 0x44);
    CHECK(load_be32(g.base(), 0x100) == 0x11223344u);
    store_be16(g.base(), 0x200, 0xA1B2);
    CHECK(g.bytes[0x200] == 0xA1 && g.bytes[0x201] == 0xB2);
    CHECK(load_be16(g.base(), 0x200) == 0xA1B2);
    CHECK(swap16(0x03EB) == 0xEB03);
}

void test_layouts()
{
    CHECK(layout::sockaddr_in::size == 16);
    CHECK(layout::fd_set::size == 260);
    CHECK(layout::overlapped::event == 16 && layout::overlapped::size == 20);
    CHECK(layout::xnaddr::size == 36 && layout::xnaddr::online + 20 == layout::xnaddr::size);
    CHECK(layout::xndns::size == 40);
    CHECK(layout::service_info::size == 12);
    CHECK(layout::signin_info::name + layout::signin_info::name_size == layout::signin_info::size);
    CHECK(layout::stack_args::tenth == layout::stack_args::ninth + 8);
}

void test_errors()
{
    // SDK 0.12's socket_posix.cpp, GetSocketError. A connection that has only begun is "would block", as Winsock says.
    CHECK(wsa_error_from_errno(EAGAIN) == 10035);
    CHECK(wsa_error_from_errno(EWOULDBLOCK) == 10035);
    CHECK(wsa_error_from_errno(EINPROGRESS) == 10035);
    CHECK(wsa_error_from_errno(EINTR) == 10004);
    CHECK(wsa_error_from_errno(EBADF) == 10009);
    CHECK(wsa_error_from_errno(EACCES) == 10013);
    CHECK(wsa_error_from_errno(EMFILE) == 10024);
    CHECK(wsa_error_from_errno(ENOPROTOOPT) == 10042);
    CHECK(wsa_error_from_errno(EOPNOTSUPP) == 10045);
    CHECK(wsa_error_from_errno(EAFNOSUPPORT) == 10047);
    CHECK(wsa_error_from_errno(EADDRNOTAVAIL) == 10049);
    CHECK(wsa_error_from_errno(ENETDOWN) == 10050);
    CHECK(wsa_error_from_errno(EPIPE) == 10058);
    CHECK(wsa_error_from_errno(EALREADY) == 10037);
    CHECK(wsa_error_from_errno(ENOTSOCK) == 10038);
    CHECK(wsa_error_from_errno(EMSGSIZE) == 10040);
    CHECK(wsa_error_from_errno(EADDRINUSE) == 10048);
    CHECK(wsa_error_from_errno(ENETUNREACH) == 10051);
    CHECK(wsa_error_from_errno(ECONNABORTED) == 10053);
    CHECK(wsa_error_from_errno(ECONNRESET) == 10054);
    CHECK(wsa_error_from_errno(ENOBUFS) == 10055);
    CHECK(wsa_error_from_errno(EISCONN) == 10056);
    CHECK(wsa_error_from_errno(ENOTCONN) == 10057);
    CHECK(wsa_error_from_errno(ETIMEDOUT) == 10060);
    CHECK(wsa_error_from_errno(ECONNREFUSED) == 10061);
    CHECK(wsa_error_from_errno(EHOSTUNREACH) == 10065);
    CHECK(wsa_error_from_errno(EPERM) == 10022);
    CHECK(wsa_error_from_errno(0) == 10022);
}

void test_sockaddr()
{
    Guest g;
    // A guest sockaddr_in for 127.0.0.1:1003 as the game writes it.
    const uint8_t guest_addr[16] = {0, 2, 0x03, 0xEB, 127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0};
    std::memcpy(g.base() + 0x300, guest_addr, 16);
    const InetAddress a = read_guest_inet(g.base(), 0x300);
    CHECK(a.port == net_port(1003));
    CHECK(a.ip == net_ip(127, 0, 0, 1));

    // recvfrom's write of the sender: 16 bytes, family 2 big endian, port and address bytes as they are.
    write_guest_inet(g.base(), 0x400, InetAddress{net_port(3659), net_ip(10, 1, 2, 3)});
    const uint8_t want[16] = {0, 2, 0x0E, 0x4B, 10, 1, 2, 3, 0, 0, 0, 0, 0, 0, 0, 0};
    CHECK(std::memcmp(g.base() + 0x400, want, 16) == 0);
    CHECK(g.bytes[0x410] == 0xEE);  // nothing past the 16 bytes
    write_guest_inet_length(g.base(), 0x420);
    CHECK(load_be32(g.base(), 0x420) == 16);

    CHECK(is_loopback(net_ip(127, 0, 0, 2)));
    CHECK(!is_loopback(net_ip(10, 0, 0, 127)));

    CHECK(parse_dotted("127.0.0.2").value_or(0) == 0x7F000002u);
    CHECK(!parse_dotted("localhost").has_value());
    CHECK(!parse_dotted(nullptr).has_value());
    CHECK(parse_dotted("300.1.1.1").value_or(0) == uint32_t(300u << 24 | 1u << 16 | 1u << 8 | 1u));  // no range check

    // socket_fixes.cpp NetDll_bind under BF_LOOPBACK_ONLY: only family 2 with address 0.0.0.0 is rewritten.
    const uint8_t any[16] = {0, 2, 0x03, 0xE8, 0, 0, 0, 0};
    std::memcpy(g.base() + 0x500, any, 16);
    CHECK(rewrite_bind_to_loopback(g.base(), 0x500, 0x7F000001u));
    CHECK(g.bytes[0x504] == 127 && g.bytes[0x505] == 0 && g.bytes[0x506] == 0 && g.bytes[0x507] == 1);
    CHECK(g.bytes[0x502] == 0x03 && g.bytes[0x503] == 0xE8);  // the port stays
    CHECK(!rewrite_bind_to_loopback(g.base(), 0x500, 0x7F000002u));  // now 127.0.0.1, not any
    const uint8_t other_family[16] = {0, 23, 0, 0, 0, 0, 0, 0};
    std::memcpy(g.base() + 0x520, other_family, 16);
    CHECK(!rewrite_bind_to_loopback(g.base(), 0x520, 0x7F000001u));
    CHECK(!rewrite_bind_to_loopback(g.base(), 0, 0x7F000001u));
}

void test_ports()
{
    const uint32_t local = net_ip(127, 0, 0, 1), remote = net_ip(192, 168, 1, 5);
    // Linux rule (private_match.h kHostPortShift, socket_fixes.cpp HostBindPort and friends).
    CHECK(host_bind_port_moved(host_port_shift, net_port(1003)) == net_port(31003));
    CHECK(host_bind_port_moved(host_port_shift, net_port(1)) == net_port(30001));
    CHECK(host_bind_port_moved(host_port_shift, net_port(1023)) == net_port(31023));
    CHECK(host_bind_port_moved(host_port_shift, net_port(0)) == net_port(0));
    CHECK(host_bind_port_moved(host_port_shift, net_port(1024)) == net_port(1024));
    CHECK(host_bind_port_moved(host_port_shift, net_port(3659)) == net_port(3659));
    CHECK(host_send_port_moved(host_port_shift, local, net_port(1003)) == net_port(31003));
    CHECK(host_send_port_moved(host_port_shift, remote, net_port(1003)) == net_port(1003));
    CHECK(guest_own_port_moved(host_port_shift, net_port(31003)) == net_port(1003));
    CHECK(guest_own_port_moved(host_port_shift, net_port(30000)) == net_port(30000));
    CHECK(guest_own_port_moved(host_port_shift, net_port(30001)) == net_port(1));
    CHECK(guest_own_port_moved(host_port_shift, net_port(31023)) == net_port(1023));
    CHECK(guest_own_port_moved(host_port_shift, net_port(31024)) == net_port(31024));
    CHECK(guest_source_port_moved(host_port_shift, local, net_port(31000)) == net_port(1000));
    CHECK(guest_source_port_moved(host_port_shift, remote, net_port(31000)) == net_port(31000));
    // Windows rule: nothing moves.
    CHECK(host_bind_port_moved(0, net_port(1003)) == net_port(1003));
    CHECK(host_send_port_moved(0, local, net_port(1003)) == net_port(1003));
    CHECK(guest_own_port_moved(0, net_port(31003)) == net_port(31003));
    CHECK(guest_source_port_moved(0, local, net_port(31000)) == net_port(31000));
    // A match's server beside a VPN, whose port 1003 is taken: another block, and the player's own port is not its own.
    CHECK(host_bind_port_moved(31024, net_port(1003)) == net_port(32027));
    CHECK(host_send_port_moved(31024, local, net_port(1003)) == net_port(32027));
    CHECK(guest_source_port_moved(31024, local, net_port(32027)) == net_port(1003));
    CHECK(guest_source_port_moved(31024, local, net_port(31000)) == net_port(31000));
#if defined(_WIN32)
    const uint16_t here = 0;
#else
    const uint16_t here = host_port_shift;
#endif
    for (const char *no : {"", "0", "1000", "60000", "-31024", "x"})
        CHECK(low_port_shift_from(no) == here);
    CHECK(low_port_shift_from(nullptr) == here);
    CHECK(low_port_shift_from("31024") == 31024);
    // This host's rule.
#if defined(_WIN32)
    CHECK(host_bind_port(net_port(1003)) == net_port(1003));
#else
    CHECK(host_bind_port(net_port(1003)) == net_port(31003));
#endif
}

void test_sender_filter()
{
    using namespace std::chrono;
    const SenderFilter::Clock::time_point t0{};
    const uint32_t server = net_ip(203, 0, 113, 7);
    const uint16_t port = net_port(1003);
    SenderFilter f;

    SenderFilter::Verdict v = f.allowed(server, port, t0 + seconds(1), false);
    CHECK(!v.allowed && v.log_drop && v.dropped == 1);  // the first drop is logged at once
    v = f.allowed(server, port, t0 + seconds(5), false);
    CHECK(!v.allowed && !v.log_drop && v.dropped == 2);  // then at most a line every 10 s
    v = f.allowed(server, port, t0 + seconds(12), false);
    CHECK(!v.allowed && v.log_drop && v.dropped == 3);
    CHECK(f.allowed(server, port, t0, true).allowed);  // a dedicated server takes everyone

    f.note_sent(server, port, t0 + seconds(20));
    CHECK(f.allowed(server, port, t0 + seconds(21), false).allowed);
    CHECK(!f.allowed(server, net_port(1004), t0 + seconds(21), false).allowed);  // another port
    CHECK(f.allowed(server, port, t0 + seconds(20) + minutes(10) - milliseconds(1), false).allowed);
    CHECK(!f.allowed(server, port, t0 + seconds(20) + minutes(10), false).allowed);  // the window is open below 10 min

    // Old entries are pruned only once more than 4096 are held.
    SenderFilter p;
    for (uint32_t i = 0; i < 4096; ++i)
        p.note_sent(i, 0, t0);
    CHECK(p.size() == 4096);
    p.note_sent(5000, 0, t0 + minutes(11));
    CHECK(p.size() == 1);
}

void test_wsa_wait()
{
    CHECK(plan_wsa_wait(0, 0x1000, 0, 100).invalid);
    CHECK(plan_wsa_wait(65, 0x1000, 0, 100).invalid);
    CHECK(plan_wsa_wait(1, 0, 0, 100).invalid);
    const WsaWaitPlan any = plan_wsa_wait(3, 0x1000, 0, 100);
    CHECK(!any.invalid && any.wait_type == 1 && any.wait_mode == 1 && any.has_timeout);
    CHECK(any.ticks == uint64_t(-int64_t(1000000)));
    const WsaWaitPlan all = plan_wsa_wait(64, 0x1000, 1, wsa_infinite);
    CHECK(!all.invalid && all.wait_type == 0 && !all.has_timeout);
    CHECK(plan_wsa_wait(1, 0x1000, 7, 0).wait_type == 0);  // any non zero wait_all is "all"
    CHECK(plan_wsa_wait(1, 0x1000, 0, 0).has_timeout && plan_wsa_wait(1, 0x1000, 0, 0).ticks == 0);

    CHECK(wsa_wait_again(wait_status::alerted, 0));
    CHECK(!wsa_wait_again(wait_status::alerted, 1));
    CHECK(!wsa_wait_again(0, 0));

    CHECK(wsa_wait_result(0, 3).r3 == 0 && !wsa_wait_result(0, 3).set_error);
    CHECK(wsa_wait_result(2, 3).r3 == 2);
    CHECK(wsa_wait_result(3, 3).set_error && wsa_wait_result(3, 3).r3 == 0xFFFFFFFFu);
    CHECK(wsa_wait_result(wait_status::timeout, 3).r3 == 0x102);
    CHECK(wsa_wait_result(wait_status::user_apc, 3).r3 == 0xC0);
    // An alerted wait of an alertable caller ends as an error, as in Reborn (the real Winsock would give 0xC0).
    CHECK(wsa_wait_result(wait_status::alerted, 3).set_error);
    CHECK(wsa_wait_result(0x80, 3).set_error);  // abandoned: an error too
}

void test_overlapped()
{
    Guest g;
    // Two WSABUFs: 4 bytes at 0x2000, 8 bytes at 0x3000.
    store_be32(g.base(), 0x1000, 4);
    store_be32(g.base(), 0x1004, 0x2000);
    store_be32(g.base(), 0x1008, 8);
    store_be32(g.base(), 0x100C, 0x3000);
    const std::vector<GuestBuffer> bufs = read_wsabufs(g.base(), 0x1000, 2);
    CHECK(bufs.size() == 2 && bufs[0].pointer == 0x2000 && bufs[0].length == 4 && bufs[1].pointer == 0x3000);
    CHECK(total_length(bufs) == 12);
    CHECK(read_wsabufs(g.base(), 0x1000, 40).size() == 16);  // at most 16 are read

    const uint8_t data[6] = {1, 2, 3, 4, 5, 6};
    scatter(g.base(), bufs, data, 6);
    CHECK(g.bytes[0x2000] == 1 && g.bytes[0x2003] == 4 && g.bytes[0x3000] == 5 && g.bytes[0x3001] == 6);
    CHECK(g.bytes[0x3002] == 0xEE);  // the rest of the second buffer untouched

    // The overlapped pointer at r1 + 0x54, its event at +0x10.
    store_be32(g.base(), 0x4000 + 0x54, 0x5000);
    CHECK(recvfrom_overlapped(g.base(), 0x4000) == 0x5000);
    store_be32(g.base(), 0x5010, 0xF8000224u);
    CHECK(overlapped_event(g.base(), 0x5000) == 0xF8000224u);
    CHECK(overlapped_event(g.base(), 0) == 0);

    recvfrom_done_now(g.base(), 0x6000, 0x6004, 0x5000, 42);
    CHECK(load_be32(g.base(), 0x6000) == 42 && load_be32(g.base(), 0x6004) == 0);
    CHECK(load_be32(g.base(), 0x5000) == 0 && load_be32(g.base(), 0x5004) == 42);
    recvfrom_done_now(g.base(), 0, 0, 0, 7);  // no pointers: nothing written, nothing breaks

    store_be32(g.base(), 0x5004, 99);
    overlapped_result_from_guest(g.base(), 0x5000, 0x6008, 0x600C);
    CHECK(load_be32(g.base(), 0x6008) == 99 && load_be32(g.base(), 0x600C) == 0);
    overlapped_result_done(g.base(), 0x6010, 0x6014, 12);
    CHECK(load_be32(g.base(), 0x6010) == 12 && load_be32(g.base(), 0x6014) == 0);
}

void test_secure_addresses()
{
    Guest g;
    SecureAddressTable t;
    CHECK(t.xnaddr_to_inaddr(g.base(), 0, 0x200, 0x300) == e_invalidarg);
    CHECK(t.xnaddr_to_inaddr(g.base(), 0x100, 0x200, 0) == e_invalidarg);
    CHECK(t.inaddr_to_xnaddr(g.base(), 0x0A000001u, 0x400, 0x500) == e_invalidarg);

    for (uint32_t i = 0; i < 36; ++i)
        g.bytes[0x100 + i] = uint8_t(i + 1);
    g.bytes[0x100] = 10, g.bytes[0x101] = 0, g.bytes[0x102] = 0, g.bytes[0x103] = 1;
    for (uint32_t i = 0; i < 8; ++i)
        g.bytes[0x200 + i] = uint8_t(0xA0 + i);
    CHECK(t.xnaddr_to_inaddr(g.base(), 0x100, 0x200, 0x300) == 0);
    CHECK(load_be32(g.base(), 0x300) == 0x0A000001u);  // the XNADDR's own address

    CHECK(t.inaddr_to_xnaddr(g.base(), 0x0A000001u, 0x400, 0x500) == 0);
    CHECK(std::memcmp(g.base() + 0x400, g.base() + 0x100, 36) == 0);
    CHECK(std::memcmp(g.base() + 0x500, g.base() + 0x200, 8) == 0);
    CHECK(t.inaddr_to_xnaddr(g.base(), 0x0A000001u, 0, 0) == 0);  // null outputs are skipped

    // Without a key id the earlier one stays.
    g.bytes[0x110] = 0x77;
    CHECK(t.xnaddr_to_inaddr(g.base(), 0x100, 0, 0x300) == 0);
    CHECK(t.inaddr_to_xnaddr(g.base(), 0x0A000001u, 0x600, 0x700) == 0);
    CHECK(g.bytes[0x610] == 0x77);
    CHECK(std::memcmp(g.base() + 0x700, g.base() + 0x200, 8) == 0);
}

ServiceAddress test_lookup(uint32_t id)
{
    return id == 0x45410004u ? ServiceAddress{0xC0A80102u, 18390} : ServiceAddress{};
}

void test_online_answers()
{
    Guest g;
    uint32_t r3 = 0xDEAD;
    CHECK(xlive_base_in_process(g.base(), 0xFC, 0x58007, 0x45410004u, 0x800, test_lookup, &r3));
    CHECK(r3 == 0);
    CHECK(load_be32(g.base(), 0x800) == 0x45410004u);
    const uint8_t ip[4] = {192, 168, 1, 2};
    CHECK(std::memcmp(g.base() + 0x804, ip, 4) == 0);  // network order
    CHECK(load_be16(g.base(), 0x808) == 18390 && load_be16(g.base(), 0x80A) == 0);
    CHECK(g.bytes[0x80C] == 0xEE);

    CHECK(xlive_base_in_process(g.base(), 0xFC, 0x58007, 0x45410805u, 0x900, test_lookup, &r3));
    CHECK(load_be32(g.base(), 0x904) == 0x7F000001u && load_be16(g.base(), 0x908) == 0);  // the defaults

    r3 = 0xDEAD;
    CHECK(!xlive_base_in_process(g.base(), 0xFC, 0x58007, 0x45410004u, 0, test_lookup, &r3));
    CHECK(r3 == 0xDEAD);
    CHECK(xlive_base_in_process(g.base(), 0xFC, 0x58003, 0, 0, test_lookup, &r3));
    CHECK(r3 == 0x001510F0u);
    CHECK(xlive_base_in_process(g.base(), 0xFC, 0x58006, 0xA00, 0, test_lookup, &r3));
    CHECK(r3 == 0 && load_be32(g.base(), 0xA00) == 1);
    CHECK(!xlive_base_in_process(g.base(), 0xFC, 0x58006, 0, 0, test_lookup, &r3));
    CHECK(!xlive_base_in_process(g.base(), 0xFB, 0x58007, 1, 0xB00, test_lookup, &r3));
    CHECK(!xlive_base_in_process(g.base(), 0xFC, 0x5000E, 1, 0xB00, test_lookup, &r3));
    CHECK(g.bytes[0xB00] == 0xEE);

    CHECK(title_xnaddr_status(0) == 0 && title_xnaddr_status(1) == 1);
    CHECK(title_xnaddr_status(4) == (4 | 0x02 | 0x08 | 0x20 | 0x40 | 0x80));
    CHECK(ethernet_link_status(0) == 0x0B && ethernet_link_status(0x05) == 0x05);
}

}  // namespace

int main()
{
    test_guest_memory();
    test_layouts();
    test_errors();
    test_sockaddr();
    test_ports();
    test_sender_filter();
    test_wsa_wait();
    test_overlapped();
    test_secure_addresses();
    test_online_answers();
    std::printf("net common tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
