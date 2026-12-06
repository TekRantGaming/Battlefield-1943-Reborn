// Answer the Xbox LIVE base service (XAM app 0xFC) as a logged on console that knows EA's servers.
//
// Battlefield 1943 reached EA's servers through Xbox LIVE Server Platform: at start it asks
// XOnlineGetServiceInfo for two EA services, 0x45410004 and 0x45410805 ("EA" in the high word; the executable also
// has a "360FeslServiceId" setting), through XMsgInProcessCall(0xFC, 0x58007, service id, &XONLINE_SERVICE_INFO).
// The runtime answers X_ONLINE_E_LOGON_NOT_LOGGED_ON (0x80151802) like Xenia, the game then knows no EA server, and
// Multiplayer fails with reason 14 ("Failed to connect to Xbox LIVE") about 6 s after it is chosen.
//
// Answered here (messages as named in Xenia's xlivebase_app.cc):
//   0x00058007 XOnlineGetServiceInfo(id, &info)  -> the service at BF_ONLINE_HOST (default 127.0.0.1), port
//                                                   BF_ONLINE_PORT_<id in hex> or BF_ONLINE_PORT (default 0)
//   0x00058003 XLiveBaseLogonGetHR               -> XONLINE_S_LOGON_CONNECTION_ESTABLISHED
//   0x00058006 XLiveBaseGetNatType(&type)        -> open NAT (1)
// Everything else goes to the runtime. Each answer is logged the first time.
//
// The game then opens an Xbox secure connection to that address. On PC there is no Xbox security gateway: plain
// IP needs no key exchange, so
//   XNetConnect(caller, address)                  -> success
//   XNetGetConnectStatus(caller, address)         -> XNET_CONNECT_STATUS_CONNECTED (2)
// (the runtime stubs both: XNetConnect fails, the status stays pending).
// Peer to peer (a console hosted private match) gives each player's XNADDR through Theater; the game turns it into
// an address with the session key id, and back again for what it receives. The runtime stubs both to fail (the
// host then drops every joiner with "XNetXnAddrToInAddr failed", run duo8). Without a gateway the XNADDR's own IP
// is the address:
//   XNetXnAddrToInAddr(caller, &xnaddr, &xnkid, &address)   -> xnaddr.ina (the first 4 bytes)
//   XNetInAddrToXnAddr(caller, address, &xnaddr, &xnkid)    -> the XNADDR and key id seen with that address
//
// XONLINE_SERVICE_INFO: DWORD dwServiceID, IN_ADDR serviceIP (network order), WORD wServicePort, WORD wReserved.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#endif

#include <rex/cvar.h>
#include "compat/sdk_module.h"
REXCVAR_DECLARE(std::string, bf_online_host);  // game_menu.cpp: the main backend

namespace {

constexpr uint32_t kAppXLiveBase = 0xFC;
constexpr uint32_t kGetServiceInfo = 0x00058007;
constexpr uint32_t kLogonGetHR = 0x00058003;
constexpr uint32_t kGetNatType = 0x00058006;
constexpr uint32_t kLogonConnectionEstablished = 0x001510F0;  // XONLINE_S_LOGON_CONNECTION_ESTABLISHED

PPCFunc* RuntimeExport(const char* name) {
#if defined(_WIN32)
  static HMODULE runtime = bf1943::SdkModule("rexkernel");  // v0.11: the kernel and XAM exports (__imp__*) are rexkernel's
  return reinterpret_cast<PPCFunc*>(GetProcAddress(runtime, name));
#else
  return reinterpret_cast<PPCFunc*>(dlsym(RTLD_NEXT, name));
#endif
}

uint32_t Load32(const uint8_t* base, uint32_t address) {
  const uint8_t* p = base + address;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

void Store32(uint8_t* base, uint32_t address, uint32_t value) {
  uint8_t* p = base + address;
  p[0] = uint8_t(value >> 24);
  p[1] = uint8_t(value >> 16);
  p[2] = uint8_t(value >> 8);
  p[3] = uint8_t(value);
}

void Store16(uint8_t* base, uint32_t address, uint16_t value) {
  base[address] = uint8_t(value >> 8);
  base[address + 1] = uint8_t(value);
}

// A backend's address (an IPv4 address or a name) as a host order number; 127.0.0.1 when empty or not found.
uint32_t ResolveHost(const std::string& v) {
  unsigned x[4];
  if (std::sscanf(v.c_str(), "%u.%u.%u.%u", &x[0], &x[1], &x[2], &x[3]) == 4 && x[0] < 256 && x[1] < 256 &&
      x[2] < 256 && x[3] < 256) {
    return uint32_t(x[0] << 24 | x[1] << 16 | x[2] << 8 | x[3]);
  }
#if defined(_WIN32)
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);  // counted: harmless when the runtime has it started already
#endif
  addrinfo hints{}, *found = nullptr;
  hints.ai_family = AF_INET;
  if (!v.empty() && getaddrinfo(v.c_str(), nullptr, &hints, &found) == 0 && found) {
    const uint32_t a = ntohl(reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(found);
    REXLOG_INFO("BF online: the backend {} is {}.{}.{}.{}", v, a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255);
    return a;
  }
  REXLOG_WARN("BF online: the backend '{}' was not found, using 127.0.0.1", v);
  return 0x7F000001u;
}

// The backend the game signs in to (bf_online_host, or BF_ONLINE_HOST for tests), resolved at the game's first
// question; SwitchOnlineBackend changes it while the game runs.
std::atomic<uint32_t> g_host{0};
uint32_t OnlineHost() {
  if (const uint32_t h = g_host.load(std::memory_order_acquire)) return h;
  std::string v = REXCVAR_GET(bf_online_host);
  if (const char* e = std::getenv("BF_ONLINE_HOST"); e && *e) v = e;
  uint32_t expected = 0;
  g_host.compare_exchange_strong(expected, ResolveHost(v));
  return g_host.load(std::memory_order_acquire);
}

uint16_t OnlinePort(uint32_t service) {
  char name[40];
  std::snprintf(name, sizeof(name), "BF_ONLINE_PORT_%08X", service);
  for (const char* key : {static_cast<const char*>(name), "BF_ONLINE_PORT"}) {
    if (const char* v = std::getenv(key); v && *v) return static_cast<uint16_t>(std::strtoul(v, nullptr, 0));
  }
  return 0;
}

bool FirstTime(uint32_t key) {
  static std::mutex mutex;
  static std::set<uint32_t> seen;
  std::lock_guard<std::mutex> lock(mutex);
  return seen.insert(key).second;
}

}  // namespace

extern "C" REX_FUNC(__imp__XMsgInProcessCall) {
  const uint32_t app = ctx.r3.u32, message = ctx.r4.u32, param1 = ctx.r5.u32, param2 = ctx.r6.u32;
  if (app == kAppXLiveBase && message == kGetServiceInfo && param2) {
    const uint32_t host = OnlineHost();
    const uint16_t port = OnlinePort(param1);
    Store32(base, param2, param1);
    Store32(base, param2 + 4, host);
    Store16(base, param2 + 8, port);
    Store16(base, param2 + 10, 0);
    ctx.r3.u64 = 0;
    if (FirstTime(param1))
      REXLOG_INFO("BF online: service {:08X} is at {}.{}.{}.{} port {}", param1, host >> 24, (host >> 16) & 0xFF,
                  (host >> 8) & 0xFF, host & 0xFF, port);
    return;
  }
  if (app == kAppXLiveBase && message == kLogonGetHR) {
    ctx.r3.u64 = kLogonConnectionEstablished;
    if (FirstTime(message)) REXLOG_INFO("BF online: Xbox LIVE logon answered as connected");
    return;
  }
  if (app == kAppXLiveBase && message == kGetNatType && param1) {
    Store32(base, param1, 1);  // XONLINE_NAT_OPEN
    ctx.r3.u64 = 0;
    if (FirstTime(message)) REXLOG_INFO("BF online: NAT type answered as open");
    return;
  }
  static PPCFunc* original = RuntimeExport("__imp__XMsgInProcessCall");
  if (original) original(ctx, base);
}

// Another backend without starting the game again (1 Dec 2026, replacing 0.4.2's restart to leave a LAN match, and
// "Restart to join" for a server on its own backend). The game signs in to EA once and keeps that session: a lost
// Xbox LIVE connection changes nothing (its notice is taken and ignored), and the address is asked only at a sign in.
// When its connections to sign in (FESL, TCP 18241) and Theater (TCP 18246) end, it says the connection to EA was
// lost, asks the service addresses again at once and signs in again (run of 1 Dec 2026: the new questions 15 ms after
// the cut, Theater again 2.7 s later). So the switch is: the address changed, then those two connections shut down.
// That run had played a match: right after the game starts it does not sign in again by itself (4 Dec 2026, every
// platform, 0.4.8.7 too), so after the cut the sign in is asked for as the game's menu asks (sub_824EBA48 below).
namespace {
constexpr uint16_t kFeslPort = 18241, kTheaterPort = 18246;
std::mutex g_ea_mutex;
std::set<uint32_t> g_ea_sockets;  // guest handles of the connections to sign in and Theater (ponytail: never pruned:
                                  // the guest's handles go up, a cut clears them)
std::atomic<bool> g_cut_pending{false};
std::atomic<bool> g_cut_watch{false};  // our cut is done and the game has not signed in again yet
std::atomic<int64_t> g_sign_in_ask_at{0};  // when the sign in is asked for again if the game has not started one
std::atomic<int64_t> g_switched_at{0}, g_theater_at{0};  // steady clock ticks
int64_t Now() { return std::chrono::steady_clock::now().time_since_epoch().count(); }
}  // namespace

namespace bf1943 {
uint16_t MovedBackendPort(uint32_t ip, uint16_t port_be);  // socket_fixes.cpp
}

extern "C" REX_FUNC(__imp__NetDll_connect) {
  const uint32_t socket = ctx.r4.u32, name = ctx.r5.u32;
  const uint16_t port = name ? uint16_t(base[name + 2] << 8 | base[name + 3]) : 0;
  static PPCFunc* original = RuntimeExport("__imp__NetDll_connect");
  // (The map editor's: a backend's ports moved when a test or the editor app has its own, BF_BACKEND_PORTS,
  // socket_fixes.cpp MovedBackendPort; the guest's address put back after the call.)
  uint16_t was = 0, moved = 0;
  if (name) {
    uint32_t ip = 0;
    std::memcpy(&was, base + name + 2, 2), std::memcpy(&ip, base + name + 4, 4);
    moved = bf1943::MovedBackendPort(ip, was);
    if (moved != was) std::memcpy(base + name + 2, &moved, 2);
  }
  if (original) original(ctx, base);
  if (moved != was) std::memcpy(base + name + 2, &was, 2);
  if (port != kFeslPort && port != kTheaterPort) return;
  {
    std::lock_guard<std::mutex> lock(g_ea_mutex);
    g_ea_sockets.insert(socket);
  }
  g_sign_in_ask_at = 0;  // a sign in under way
  if (port != kTheaterPort) return;
  const int64_t switched = g_switched_at.load(), theater_before = g_theater_at.exchange(Now());
  g_cut_watch = false;
  if (switched && theater_before < switched)  // the first Theater since the switch: signed in on the new backend
    REXLOG_INFO("BF online: signed in again after the switch ({:.1f} s, Theater connected)",
                std::chrono::duration<double>(std::chrono::steady_clock::duration(Now() - switched)).count());
}

namespace bf1943 {
void SwitchOnlineBackend(const std::string& host) {
  const uint32_t to = ResolveHost(host), from = OnlineHost();
  if (to == from) return;
  g_host.store(to, std::memory_order_release);
  g_switched_at = Now();
  g_cut_pending = true;
  REXLOG_INFO("BF online: switching backends without a restart ({}.{}.{}.{} to {}), the game signs in again", from >> 24,
              (from >> 16) & 255, (from >> 8) & 255, from & 255, host);
}
// Signed in again since the last switch (Theater connected), and settled for a moment: a join can go ahead.
bool OnlineBackendReady() {
  const int64_t switched = g_switched_at.load(), theater = g_theater_at.load();
  if (!switched) return true;
  return theater > switched &&
         Now() - theater > std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::seconds(2)).count();
}
bool OnlineBackendSwitchedLately() {
  const int64_t switched = g_switched_at.load();
  return switched &&
         Now() - switched < std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::seconds(20)).count();
}
// On a guest thread (live_layers.cpp's XNotifyGetNext, which the game calls all the time): the cut, once asked.
void PollOnlineBackendSwitch(PPCContext& ctx, uint8_t* base) {
  if (!g_cut_pending.exchange(false)) return;
  static PPCFunc* shutdown = RuntimeExport("__imp__NetDll_shutdown");
  std::lock_guard<std::mutex> lock(g_ea_mutex);
  for (uint32_t socket : g_ea_sockets) {
    PPCContext c = ctx;
    c.r3.u64 = 0, c.r4.u64 = socket, c.r5.u64 = 2;  // caller, socket, SD_BOTH
    if (shutdown) shutdown(c, base);
  }
  REXLOG_INFO("BF online: {} connection(s) to sign in and Theater ended for the switch", g_ea_sockets.size());
  g_ea_sockets.clear();
  g_cut_watch = true;
}
void GameCommand(const std::string& name, const std::string& args);  // auto_join.cpp: as the game's menu sends it
}  // namespace bf1943

// The sign in's connection check, every frame: sub_824EBA48(check) takes its failure branch when the connection
// dropped (byte +0x24) and the count at [+4]+0x124 is below 1: the online manager's state machine goes to 824EA3F0.
// Right after the game starts nothing signs in again from there. After a match, the game's menu had asked to be
// online (its presenceRequestOnline 1, on the way back to the menu), and the game signs in again 37 ms after the
// failure (run cut-after-match4, 4 Dec 2026). So after our cut that request is made again, half a second after the
// failure unless the game has started a sign in itself by then (a second request knocked that one over once, run
// lan-fixB-leave): the sign in follows at once, Theater 2.5 s later (run lan-fixB; before, it waited forever).
namespace bf1943::dev {
void TraceConnectCheck(const PPCContext& ctx, const uint8_t* base);  // online_trace.cpp (BF_NET_TRACE)
}
REX_EXTERN(__imp__sub_824EBA48);
REX_HOOK_RAW(sub_824EBA48) {
#if defined(BF_DEV_TOOLS)
  bf1943::dev::TraceConnectCheck(ctx, base);
#endif
  const uint32_t check = ctx.r3.u32, inner = g_cut_watch ? Load32(base, check + 4) : 0;
  const bool failing = inner && base[check + 0x24] && static_cast<int32_t>(Load32(base, inner + 0x124)) < 1;
  __imp__sub_824EBA48(ctx, base);
  const int64_t half_second = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                  std::chrono::milliseconds(500)).count();
#if defined(BF_DEV_TOOLS)
  // BF_DEV_NO_SIGN_IN_ASK=1 (tests): not asked, so the switch stalls as before and the restart (game_menu.cpp
  // SwitchStalled) takes over.
  static const bool no_ask = [] {
    const char* v = std::getenv("BF_DEV_NO_SIGN_IN_ASK");
    return v && *v == '1';
  }();
  if (no_ask) return;
#endif
  if (failing && g_cut_watch.exchange(false)) g_sign_in_ask_at = Now() + half_second;
  if (int64_t at = g_sign_in_ask_at.load(); at && Now() > at && g_sign_in_ask_at.compare_exchange_strong(at, 0)) {
    REXLOG_INFO("BF online: no sign in again after the switch's cut: asked for, as the game's menu asks");
    bf1943::GameCommand("presenceRequestOnline", "1");
  }
}

extern "C" REX_FUNC(__imp__NetDll_XNetConnect) {
  const uint32_t address = ctx.r4.u32;
  ctx.r3.u64 = 0;
  if (FirstTime(0x10000000 ^ address))
    REXLOG_INFO("BF online: secure connection to {}.{}.{}.{} answered as made", address >> 24, (address >> 16) & 0xFF,
                (address >> 8) & 0xFF, address & 0xFF);
}

extern "C" REX_FUNC(__imp__NetDll_XNetGetConnectStatus) {
  (void)base;
  ctx.r3.u64 = 2;  // XNET_CONNECT_STATUS_CONNECTED
}

namespace {
// XNADDR (36 bytes) and XNKID (8 bytes) by address, from XNetXnAddrToInAddr, for the reverse lookup.
struct SecureAddress {
  uint8_t xnaddr[36];
  uint8_t xnkid[8];
};
std::mutex g_secure_mutex;
std::map<uint32_t, SecureAddress> g_secure;
}  // namespace

extern "C" REX_FUNC(__imp__NetDll_XNetXnAddrToInAddr) {
  const uint32_t xnaddr = ctx.r4.u32, xnkid = ctx.r5.u32, out = ctx.r6.u32;
  if (!xnaddr || !out) {
    ctx.r3.u64 = 0x80070057;  // E_INVALIDARG
    return;
  }
  const uint32_t address = Load32(base, xnaddr);
  {
    std::lock_guard<std::mutex> lock(g_secure_mutex);
    SecureAddress& entry = g_secure[address];
    std::memcpy(entry.xnaddr, base + xnaddr, 36);
    if (xnkid) std::memcpy(entry.xnkid, base + xnkid, 8);
  }
  Store32(base, out, address);
  ctx.r3.u64 = 0;
  if (FirstTime(0x20000000 ^ address))
    REXLOG_INFO("BF online: secure address {}.{}.{}.{} used as is", address >> 24, (address >> 16) & 0xFF,
                (address >> 8) & 0xFF, address & 0xFF);
}

extern "C" REX_FUNC(__imp__NetDll_XNetInAddrToXnAddr) {
  const uint32_t address = ctx.r4.u32, xnaddr = ctx.r5.u32, xnkid = ctx.r6.u32;
  std::lock_guard<std::mutex> lock(g_secure_mutex);
  auto it = g_secure.find(address);
  if (it == g_secure.end()) {
    ctx.r3.u64 = 0x80070057;  // not an address this console was given
    return;
  }
  if (xnaddr) std::memcpy(base + xnaddr, it->second.xnaddr, 36);
  if (xnkid) std::memcpy(base + xnkid, it->second.xnkid, 8);
  ctx.r3.u64 = 0;
}
