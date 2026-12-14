// The game's own rules for its sockets' addresses (SDK v0.11+ port, phase 4).
//
// Under v0.10 this file replaced the runtime's recv, send, recvfrom, sendto, getpeername, getsockname and
// WSAWaitForMultipleEvents (socket_overlapped.cpp its WSARecvFrom and WSAGetOverlappedResult), because the runtime did
// not set the guest's last socket error, swapped ports, stubbed getpeername and overlapped receives, and waited for
// "all" where the guest asked for "any". v0.11 does all of that itself, and our SDK copy fixes the two it still had
// wrong (getpeername, the wait type: sdk/src-bf/src/xam/xam_net.cpp). What stays is the game's, applied through the
// SDK's net hooks (rex/xam/net_hooks.h, our SDK patch) in every path that reaches the host socket:
// - sends to a match this PC hosts go through 127.0.0.1 (private_match.h), and a reply reads as from the public
//   address again;
// - players accept packets only from addresses they sent to (bf_net_only_from_server);
// - Linux: ports below 1024 move up by kHostPortShift on the host, and back for the guest; macOS: as well, and a game's
//   127.0.0.N is 127.0.0.1 with a block of ports of its own (macOS's loopback has no other address);
// - test runs (BF_LOOPBACK_ONLY=1, tools\run_game.ps1) bind to 127.0.0.1, so Windows Firewall never asks.
// Addresses and ports below are the host's, in network byte order.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/xam/net_hooks.h>

#include "diagnostics.h"
#if !defined(_WIN32)
#include <arpa/inet.h>
#endif

#include "private_match.h"

REXCVAR_DEFINE_BOOL(bf_net_only_from_server, true, "BF1943",
                    "The game's network packets accepted only from addresses it sent to (the server it plays on); "
                    "off: from anyone, as before 0.2.3");
REXCVAR_DECLARE(bool, server);  // server_mode.cpp

namespace {

bool TraceOn() {
  static const bool on = [] {
    const char* v = std::getenv("BF_NET_TRACE");
    return v && *v && *v != '0';
  }();
  return on;
}

std::string FormatAddress(uint32_t ip, uint16_t port) {
  const auto* a = reinterpret_cast<const uint8_t*>(&ip);
  const auto* p = reinterpret_cast<const uint8_t*>(&port);
  return fmt::format("{}.{}.{}.{}:{}", a[0], a[1], a[2], a[3], p[0] << 8 | p[1]);
}

#if defined(BF_DEV_TOOLS)
// BF_DEV_SENDS=1 (tests): datagrams sent to each address, logged every 5 s (a dedicated server still sending to a
// player whose game is gone, or not). Counts the sends asked for (v0.10 counted the ones that succeeded).
void DevCountSend(uint32_t ip, uint16_t port) {
  static const bool sends = std::getenv("BF_DEV_SENDS") != nullptr;
  if (!sends) return;
  static std::mutex mutex;
  static std::map<std::string, uint32_t> counts;
  static auto since = std::chrono::steady_clock::now();
  std::lock_guard lock(mutex);
  ++counts[FormatAddress(ip, port)];
  const auto now = std::chrono::steady_clock::now();
  if (now - since > std::chrono::seconds(5)) {
    std::string line;
    for (const auto& [address, n] : counts) line += " " + address + " " + std::to_string(n);
    REXLOG_INFO("BF dev sends in 5 s:{}", line);
    counts.clear();
    since = now;
  }
}
#endif

}  // namespace

// Ports below 1024 moved on Linux and macOS (private_match.h). On Windows only in a developer build with
// BF_DEV_MOVE_LOW_PORTS=1 (tests, 0.4.8.6 horizon-0486: the Windows build under Wine or Proton on Linux, where a user
// cannot bind them either).
namespace bf1943 {
namespace {
[[maybe_unused]] uint16_t Swap16(uint16_t v) { return uint16_t(v >> 8 | v << 8); }
[[maybe_unused]] bool LoopbackIp(uint32_t ip) { return reinterpret_cast<const uint8_t*>(&ip)[0] == 127; }
bool MoveLowPorts() {
#if defined(_WIN32) && defined(BF_DEV_TOOLS)
  static const bool on = [] {
    const char* v = std::getenv("BF_DEV_MOVE_LOW_PORTS");
    return v && *v == '1';
  }();
  return on;
#elif defined(_WIN32)
  return false;
#else
  return true;
#endif
}
#if defined(__APPLE__)
// macOS has only 127.0.0.1 on its loopback interface (Linux and Windows answer all of 127/8): our private match's
// server could not bind its own 127.0.0.11, and died reading through the sockets it never got. Here a game's
// 127.0.0.N is 127.0.0.1 on the host, its ports below 1024 moved into a block of N's own, kHostPortShift + (N - 1) *
// 1024. N goes to 16, so every block stays below 49152, where macOS's ephemeral ports start.
constexpr uint32_t kLoopbackBlocks = 16;
uint32_t LoopbackBlock(uint32_t ip) {  // 127.0.0.N's N (network order), 0 for any other address
  const uint8_t* b = reinterpret_cast<const uint8_t*>(&ip);
  return b[0] == 127 && !b[1] && !b[2] && b[3] >= 1 && b[3] <= kLoopbackBlocks ? b[3] : 0;
}
uint32_t OwnBlock() {  // this game's own (BF_LOOPBACK_ADDR: our private match's server is 127.0.0.11), else 1
  static const uint32_t own = [] {
    const char* v = std::getenv("BF_LOOPBACK_ADDR");
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!v || std::sscanf(v, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return 1u;
    return a == 127 && !b && !c && d >= 1 && d <= kLoopbackBlocks ? d : 1u;
  }();
  return own;
}
uint16_t BlockStart(uint32_t block) { return uint16_t(kHostPortShift + (block - 1) * 1024); }
#endif
}  // namespace
uint16_t HostBindPort(uint16_t port) {
  if (!MoveLowPorts()) return port;
  const uint16_t p = Swap16(port);
#if defined(__APPLE__)
  return p > 0 && p < 1024 ? Swap16(uint16_t(p + BlockStart(OwnBlock()))) : port;
#else
  return p > 0 && p < 1024 ? Swap16(uint16_t(p + kHostPortShift)) : port;
#endif
}
uint16_t HostSendPort(uint32_t ip, uint16_t port) {
  if (!MoveLowPorts()) return port;
#if defined(__APPLE__)
  const uint32_t block = LoopbackBlock(ip);
  if (!block) return port;
  const uint16_t p = Swap16(port);
  return p > 0 && p < 1024 ? Swap16(uint16_t(p + BlockStart(block))) : port;
#else
  return LoopbackIp(ip) ? HostBindPort(port) : port;
#endif
}
uint16_t GuestOwnPort(uint16_t port) {
  if (!MoveLowPorts()) return port;
#if defined(__APPLE__)
  const uint16_t p = Swap16(port), start = BlockStart(OwnBlock());
  return p >= start && p < start + 1024 ? Swap16(uint16_t(p - start)) : port;
#else
  const uint16_t p = Swap16(port);
  return p > kHostPortShift && p < kHostPortShift + 1024 ? Swap16(uint16_t(p - kHostPortShift)) : port;
#endif
}
uint16_t GuestSourcePort(uint32_t ip, uint16_t port) {
  if (!MoveLowPorts()) return port;
#if defined(__APPLE__)
  const uint16_t p = Swap16(port);
  if (ip != htonl(INADDR_LOOPBACK) || p < kHostPortShift || p >= kHostPortShift + kLoopbackBlocks * 1024) return port;
  const uint32_t block = (p - kHostPortShift) / 1024 + 1;
  return Swap16(uint16_t(p - BlockStart(block)));
#else
  return LoopbackIp(ip) ? GuestOwnPort(port) : port;
#endif
}
uint32_t HostSendAddress(uint32_t ip) {
#if defined(__APPLE__)
  return LoopbackBlock(ip) ? htonl(INADDR_LOOPBACK) : ip;
#else
  return ip;
#endif
}
uint32_t GuestSourceAddress(uint32_t ip, uint16_t port) {
#if defined(__APPLE__)
  const uint16_t p = Swap16(port);
  if (ip != htonl(INADDR_LOOPBACK) || p < kHostPortShift || p >= kHostPortShift + kLoopbackBlocks * 1024) return ip;
  return htonl(INADDR_LOOPBACK + (p - kHostPortShift) / 1024);  // block N is 127.0.0.N
#else
  (void)port;
  return ip;
#endif
}

// Packets only from where the game sent (TekRantGaming, 11 Nov 2026): a packet reaches the game only from an address
// and port it sent to in the last 10 minutes (the server it plays on: players always speak first), and any other is
// dropped before the game sees it (socket_overlapped.cpp's WSARecvFrom, recvfrom below).
// Players only: a dedicated server answers whoever reaches it. Addresses and ports in network order, the host's.
namespace {
struct SentTo {
  std::mutex mutex;
  std::map<uint64_t, std::chrono::steady_clock::time_point> when;
  uint64_t dropped = 0;
  std::chrono::steady_clock::time_point logged{};
};
SentTo& sent_to() {
  static SentTo s;
  return s;
}
uint64_t AddressKey(uint32_t ip, uint16_t port) { return uint64_t(ip) << 16 | port; }
constexpr auto kAnswerWindow = std::chrono::minutes(10);
}  // namespace

void NoteSent(uint32_t ip, uint16_t port) {
  // A dedicated server takes every sender (SenderAllowed): nothing reads this there, so its lock and map insert on
  // every datagram are skipped (opt-server, 14 Dec 2026).
  static const bool server = REXCVAR_GET(server);
  if (server) return;
  SentTo& s = sent_to();
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock(s.mutex);
  s.when[AddressKey(ip, port)] = now;
  if (s.when.size() > 4096) {
    for (auto it = s.when.begin(); it != s.when.end();) it = now - it->second > kAnswerWindow ? s.when.erase(it) : ++it;
  }
}

bool SenderAllowed(uint32_t ip, uint16_t port) {
  static const bool server = REXCVAR_GET(server);
  if (server || !REXCVAR_GET(bf_net_only_from_server)) return true;
  SentTo& s = sent_to();
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock(s.mutex);
  const auto it = s.when.find(AddressKey(ip, port));
  if (it != s.when.end() && now - it->second < kAnswerWindow) return true;
  ++s.dropped;
  // The first one at once, then at most a line every 10 s while more come.
  if (s.dropped == 1 || now - s.logged > std::chrono::seconds(10)) {
    s.logged = now;
    const uint8_t* a = reinterpret_cast<const uint8_t*>(&ip);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&port);
    REXLOG_INFO("BF NET dropped {} packet(s) so far from addresses this game never sent to (this one from "
                "{}.{}.{}.{}:{})",
                s.dropped, a[0], a[1], a[2], a[3], p[0] << 8 | p[1]);
  }
  return false;
}

// A backend of the game's own ports moved (BF_BACKEND_PORTS=<FESL port>: Theater 5 above, the registry 9 above): the
// game's TCP connects to 127.x at 18241, 18246 or 18250 go to those instead (net_trace.cpp's connect). The game takes
// its sign in port from within itself (the service lookup's port, online_services.cpp, is not used for it), so a test
// backend or the map editor app's own backend beside a server package's backend could not be reached otherwise, and
// the game signed in to that other backend (the Hetzner box's live one, run me242, 25 Nov 2026). Loopback only.
uint16_t MovedBackendPort(uint32_t ip, uint16_t port_be) {
  static const int base = [] {
    const char* v = std::getenv("BF_BACKEND_PORTS");
    const int b = v && *v ? std::atoi(v) : 0;
    return b > 1023 && b < 65526 && b != 18241 ? b : 0;
  }();
  if (!base || reinterpret_cast<const uint8_t*>(&ip)[0] != 127) return port_be;
  const uint16_t p = uint16_t(port_be >> 8 | port_be << 8);
  const int moved = p == 18241 ? base : p == 18246 ? base + 5 : p == 18250 ? base + 9 : 0;
  return moved ? uint16_t(uint16_t(moved) >> 8 | uint16_t(moved) << 8) : port_be;
}
}  // namespace bf1943

namespace {

void OnSend(uint32_t& ip, uint16_t& port) {
  const uint32_t guest_ip = ip;
  const uint16_t guest_port = port;
  bf1943::SelfHostedSend(ip, port);        // a match this PC hosts: through 127.0.0.1
  port = bf1943::HostSendPort(ip, port);   // a moved port on this machine (Linux, macOS)
  ip = bf1943::HostSendAddress(ip);        // macOS: 127.0.0.N is 127.0.0.1
  bf1943::NoteSent(ip, port);              // it may answer (SenderAllowed)
  if (TraceOn()) {  // where each send went (the first 200)
    static std::atomic<int> traced{0};
    if (traced.fetch_add(1) < 200)
      REXLOG_INFO("BF NET send to {}{}", FormatAddress(guest_ip, guest_port),
                  ip != guest_ip || port != guest_port ? " as " + FormatAddress(ip, port) : std::string());
  }
#if defined(BF_DEV_TOOLS)
  DevCountSend(guest_ip, guest_port);
#endif
}

bool OnReceive(uint32_t& ip, uint16_t& port) {
  if (!bf1943::SenderAllowed(ip, port)) return false;
  const uint16_t from_port = port;
  port = bf1943::GuestSourcePort(ip, from_port);  // a moved port here (Linux, macOS)
  ip = bf1943::GuestSourceAddress(ip, from_port);  // macOS: its 127.0.0.N
  bf1943::SelfHostedReceive(ip, port);        // a match this PC hosts: its replies read as from its public address
  return true;
}

void OnBind(uint32_t& ip, uint16_t& port) {
  // Test runs (BF_LOOPBACK_ONLY=1): a bind to every interface goes to this client's loopback address instead,
  // BF_LOOPBACK_ADDR (join tests with two clients) or 127.0.0.1.
  static const bool loopback_only = [] {
    const char* v = std::getenv("BF_LOOPBACK_ONLY");
    return v && *v == '1';
  }();
#if defined(__APPLE__)
  static const uint32_t loopback = htonl(INADDR_LOOPBACK);  // always: the address's own block of ports (HostBindPort)
#else
  static const uint32_t loopback = [] {
    const char* v = std::getenv("BF_LOOPBACK_ADDR");
    unsigned a = 127, b = 0, c = 0, d = 1;
    if (v) std::sscanf(v, "%u.%u.%u.%u", &a, &b, &c, &d);
    uint32_t out = 0;
    auto* o = reinterpret_cast<uint8_t*>(&out);
    o[0] = uint8_t(a), o[1] = uint8_t(b), o[2] = uint8_t(c), o[3] = uint8_t(d);
    return out;
  }();
#endif
  const uint32_t guest_ip = ip;
  const uint16_t guest_port = port;
  if (loopback_only && ip == 0) ip = loopback;
  port = bf1943::HostBindPort(port);  // Linux and macOS: a port below 1024 moved up (private_match.h)
  if (port != guest_port) {
    const auto* g = reinterpret_cast<const uint8_t*>(&guest_port);
    const auto* h = reinterpret_cast<const uint8_t*>(&port);
    REXLOG_INFO("BF SOCKET bind: port {} is {} on this host (ports below 1024 need root)", g[0] << 8 | g[1],
                h[0] << 8 | h[1]);
  }
  REXLOG_INFO("BF SOCKET bind {}{}", FormatAddress(guest_ip, guest_port),
              ip != guest_ip ? " at " + FormatAddress(ip, port) : std::string());
}

// BF_NET_DUMP=1 with BF_NET_TRACE=1 (tests: tools/run_dedicated_test.ps1 -Dump, tools/tunnel_dump.py): every datagram
// sent or received, whole (up to 4096 bytes), in v0.10's line shape. The port's v0.11 socket code left this out.
bool DumpOn() {
  static const bool on = [] {
    const char* v = std::getenv("BF_NET_DUMP");
    return TraceOn() && v && *v && *v != '0';
  }();
  return on;
}

void OnData(bool sent, uint32_t ip, uint16_t port, const uint8_t* bytes, uint32_t length) {
  if (!DumpOn()) return;
  std::string hex;
  hex.reserve(size_t(std::min<uint32_t>(length, 4096)) * 2);
  for (uint32_t i = 0; i < length && i < 4096; ++i) hex += fmt::format("{:02X}", bytes[i]);
  if (sent)
    REXLOG_INFO("BF NET sendto socket host length {} to {} data {}", length, FormatAddress(ip, port), hex);
  else
    REXLOG_INFO("BF NET WSARecvFrom socket host {} bytes from {} data {}", length, FormatAddress(ip, port), hex);
}

void OnName(uint32_t& ip, uint16_t& port, bool peer) {
  const uint16_t host_port = port;
  port = peer ? bf1943::GuestSourcePort(ip, host_port) : bf1943::GuestOwnPort(host_port);
  if (peer) ip = bf1943::GuestSourceAddress(ip, host_port);  // macOS: its 127.0.0.N
}

// Settings > Diagnostics > Network: our sends (their gaps), the black box's packets out.
void OnSent(uint32_t ip, uint16_t port, int32_t bytes) { bf1943::diagnostics::NoteSend(ip, port, bytes); }

// Set when the program starts, before the title's first socket call (rexxam is loaded by then: the program links it).
const bool g_registered = [] {
  rex::xam::NetHooks hooks;
  hooks.send = OnSend;
  hooks.receive = OnReceive;
  hooks.bind = OnBind;
  hooks.name = OnName;
  hooks.sent = OnSent;
  hooks.data = OnData;
  rex::xam::SetNetHooks(hooks);
  return true;
}();

}  // namespace
