// The game ending itself: a report of why and from where (xmas-crash, 14 Dec 2026).
//
// The Christmas Event server (0.4.8.10, EU) stopped at 20:22:26 UTC on 14 Dec 2026, 8 minutes into a Present Run round
// on Iwo Jima with 62 players, with nothing in its log but the kernel's "*** STOP: 0x00000000 (0x00000000, ...)" and
// no crash report: the guest had called its C runtime's exit, whose end on the Xbox 360 is KeBugCheck(0) (doexit,
// sub_827C43B0, "if (!retcaller) KeBugCheck(0)"), and the runtime ends the process quietly for a bug check. Nothing
// says which of the game's own ways out was taken, and each has its own cause:
//   - Lua 5.1.1's luaD_throw (sub_8299A440) with no error handler (L->errorJmp, +112, is 0): an error raised outside
//     any lua_pcall goes to the panic function and then exit(EXIT_FAILURE);
//   - _purecall (sub_827BEA40): a pure virtual function called, an object used while it is destroyed; then abort;
//   - abort (sub_827C0C50), from _purecall, from terminate (a C++ exception nobody caught), from the game's catch
//     blocks (sub_823B4660, sub_823B7030, sub_823B7130) and the C runtime. (Not sub_827C6470: that is the runtime's
//     thread start, which runs a thread's function and then ends the thread; every thread starts there.)
//   - the Spread toolkit's Alarm (sub_8280CF68(mask, fmt, ...) and sub_8280CE60(priority, mask, fmt, ...)), which
//     exits on the EXIT mask (2) or the FATAL priority (6): "Exit caused by Alarm(EXIT)".
// Each of those is hooked here to note what it was, on the thread it happens on (the first one wins there: abort
// follows _purecall), and doexit writes the report when it will not return: crashes\exit-<time>.txt (with a minidump on Windows), the same lines in
// the log, with the guest registers and the guest call stack (return addresses: tools/guest_at.py names them).
// Otherwise the game's way is kept: the process still ends, and the server manager starts it again. The one change is
// on dedicated servers, where a pure virtual function call is passed over (bf_server_purecall_skip, below).

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "bf1943_pch.h"

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DECLARE(bool, server);
REXCVAR_DEFINE_BOOL(bf_server_purecall_skip, true, "BF1943",
                    "Dedicated servers: a pure virtual function call is logged and passed over (0 back) instead of "
                    "ending the server (false: the game's abort)");

namespace bf1943 {
void WriteGuestExitReport(const std::string& text);  // crash_report.cpp
}

namespace {

thread_local std::string t_why;  // the first way out noted on this thread

bool PlausibleStack(uint32_t address) { return address >= 0x70000000u && address < 0x80000000u && !(address & 3); }
bool PlausibleData(uint32_t address, uint32_t size) {
  return address >= 0x10000u && address < 0xA0000000u && uint64_t(address) + size <= 0xA0000000ull;
}

// The guest's return addresses from the hook's caller up (lr first; each frame's back chain at +0, the caller's saved
// lr 8 below the next frame).
std::string GuestStack(const PPCContext& ctx, uint8_t* base) {
  std::string s = fmt::format("{:08X}", uint32_t(ctx.lr));
  uint32_t sp = ctx.r1.u32;
  for (int i = 0; i < 32 && PlausibleStack(sp); ++i) {
    const uint32_t back = REX_LOAD_U32(sp);
    if (!PlausibleStack(back) || back <= sp) break;
    s += fmt::format(" {:08X}", REX_LOAD_U32(back - 8));
    sp = back;
  }
  return s;
}

// A guest C string, printable characters only, at most n.
std::string GuestText(uint8_t* base, uint32_t address, size_t n = 200) {
  std::string s;
  if (!PlausibleData(address, 1)) return s;
  for (size_t i = 0; i < n && PlausibleData(address + uint32_t(i), 1); ++i) {
    const char c = static_cast<char>(REX_LOAD_U8(address + uint32_t(i)));
    if (!c) break;
    s += (c >= 32 && c < 127) ? c : (c == '\n' ? ' ' : '?');
  }
  while (!s.empty() && s.back() == ' ') s.pop_back();
  return s;
}

// The Lua error object on top of the stack (lua_State +8 top; TValue 16 bytes: value +0, type +8; LUA_TSTRING 4,
// TString's characters at +16, its length at +12), when it is a string.
std::string LuaError(const PPCContext& ctx, uint8_t* base) {
  const uint32_t L = ctx.r3.u32;
  if (!PlausibleData(L, 120)) return "(no Lua state)";
  const uint32_t top = REX_LOAD_U32(L + 8);
  if (!PlausibleData(top - 16, 16)) return "(no error value)";
  const uint32_t type = REX_LOAD_U32(top - 8), ts = REX_LOAD_U32(top - 16);
  if (type != 4 || !PlausibleData(ts, 16)) return fmt::format("(an error value of Lua type {})", type);
  const uint32_t len = REX_LOAD_U32(ts + 12);
  return "\"" + GuestText(base, ts + 16, std::min<uint32_t>(len, 300)) + "\"";
}

void Note(std::string why, const PPCContext& ctx, uint8_t* base) {
  const std::string stack = GuestStack(ctx, base);
  REXLOG_ERROR("BF guest exit: {} (guest stack {})", why, stack);
  if (t_why.empty()) t_why = std::move(why);
}

}  // namespace

// luaD_throw(L, errcode): longjmp to L->errorJmp, or with none the panic function and exit.
REX_EXTERN(__imp__sub_8299A440);
REX_HOOK_RAW(sub_8299A440) {
  if (PlausibleData(ctx.r3.u32, 120) && REX_LOAD_U32(ctx.r3.u32 + 112) == 0)
    Note(fmt::format("a Lua error (status {}) with no handler: {}", ctx.r4.s32, LuaError(ctx, base)), ctx, base);
  __imp__sub_8299A440(ctx, base);
}

// _purecall: "R6025 pure virtual function call", then abort. On a dedicated server it is passed over instead, as
// guest_invalid_call_skip passes over a call through a broken pointer there (bf1943_app.cpp): the caller gets 0 back
// and goes on, the line logged with the guest stack (the first 20, then every 1000th). A server that ends drops every
// player and loses the round; one call on an object being destroyed is the lesser harm. Players' games keep the abort.
REX_EXTERN(__imp__sub_827BEA40);
REX_HOOK_RAW(sub_827BEA40) {
  if (REXCVAR_GET(server) && REXCVAR_GET(bf_server_purecall_skip)) {
    static std::atomic<uint64_t> skipped{0};
    const uint64_t n = skipped.fetch_add(1) + 1;
    if (n <= 20 || n % 1000 == 0)
      REXLOG_WARN("BF guest exit guard: a pure virtual function call passed over ({} so far; guest stack {})", n,
                  GuestStack(ctx, base));
    ctx.r3.u64 = 0;
    return;
  }
  Note("a pure virtual function call (an object used while it is destroyed)", ctx, base);
  __imp__sub_827BEA40(ctx, base);
}

// abort: raise(SIGABRT), then _exit(3). (terminate's default ends here too.)
REX_EXTERN(__imp__sub_827C0C50);
REX_HOOK_RAW(sub_827C0C50) {
  Note("abort", ctx, base);
  __imp__sub_827C0C50(ctx, base);
}

// Spread's Alarm(mask, fmt, ...): exits when the mask has EXIT (2).
REX_EXTERN(__imp__sub_8280CF68);
REX_HOOK_RAW(sub_8280CF68) {
  if (ctx.r3.u32 & 2)
    Note(fmt::format("the Spread library's Alarm(EXIT): \"{}\"", GuestText(base, ctx.r4.u32)), ctx, base);
  __imp__sub_8280CF68(ctx, base);
}

// Spread's Alarmp(priority, mask, fmt, ...): exits on EXIT (2) in the mask or the FATAL priority (6).
REX_EXTERN(__imp__sub_8280CE60);
REX_HOOK_RAW(sub_8280CE60) {
  if ((ctx.r4.u32 & 2) || static_cast<int16_t>(ctx.r3.u32) == 6)
    Note(fmt::format("the Spread library's Alarmp(FATAL): \"{}\"", GuestText(base, ctx.r5.u32)), ctx, base);
  __imp__sub_8280CE60(ctx, base);
}

// doexit(quick, retcaller): the atexit table (unless quick), then KeBugCheck(0) unless retcaller. exit() is (0, 0),
// _exit() (1, 0), _cexit() (0, 1).
REX_EXTERN(__imp__sub_827C43B0);
REX_HOOK_RAW(sub_827C43B0) {
  if (ctx.r4.u32 == 0) {
    static std::atomic<bool> reported{false};
    if (!reported.exchange(true)) {
      const std::string why = !t_why.empty() ? t_why : std::string("exit called (no known cause noted)");
      std::string text = "Battlefield 1943 exit report\nReason: the game ended itself: " + why + "\n";
      text += fmt::format("Way out: {}\n", ctx.r3.u32 ? "_exit (quick)" : "exit");
      text += fmt::format("Game thread: lr {:08X} r1 {:08X}\n", uint32_t(ctx.lr), ctx.r1.u32);
      text += fmt::format("  r3 {:08X} r4 {:08X} r30 {:08X} r31 {:08X}\n", ctx.r3.u32, ctx.r4.u32, ctx.r30.u32,
                          ctx.r31.u32);
      text += "  Game call stack (return addresses): " + GuestStack(ctx, base) + "\n";
      bf1943::WriteGuestExitReport(text);
    }
  }
  __imp__sub_827C43B0(ctx, base);
}

#if defined(BF_DEV_TOOLS)
namespace bf1943 {
// BF_DEV_GUEST_EXIT_TEST=lua|purecall (dev builds; from RunGameFixTest, once, on the server's thread): the game made
// to end itself, to see the report. lua: luaD_throw on a made-up Lua state with no handler and no panic function and
// the message "guest exit test" on its stack (the process ends); purecall: the C runtime's _purecall (on a server it is
// passed over and the server goes on; with --bf_server_purecall_skip=false the process ends).
void RunGuestExitTest(PPCContext& ctx, uint8_t* base) {
  static bool done = false;
  const char* v = std::getenv("BF_DEV_GUEST_EXIT_TEST");
  if (done || !v || !*v) return;
  done = true;
  const std::string what = v;
  REXLOG_INFO("BF guest exit test: {} now", what);
  if (what == "purecall") {
    PPCContext call = ctx;  // the tick's registers kept as they were
    sub_827BEA40(call, base);
    REXLOG_INFO("BF guest exit test: the pure virtual call came back (r3 {}); the server goes on", call.r3.u32);
    return;
  }
  const uint32_t area = (ctx.r1.u32 - 0x1000) & ~0xFFu;  // below the thread's frames
  for (uint32_t a = area; a < area + 0x300; a += 4) REX_STORE_U32(a, 0);
  const uint32_t L = area, G = area + 0x100, tv = area + 0x200, ts = area + 0x240;
  const char kText[] = "guest exit test";
  REX_STORE_U32(L + 8, tv + 16);  // top: one value above the error
  REX_STORE_U32(L + 16, G);       // global state: no panic function (+88 0)
  REX_STORE_U32(tv + 0, ts);
  REX_STORE_U32(tv + 8, 4);  // LUA_TSTRING
  REX_STORE_U32(ts + 12, sizeof(kText) - 1);
  for (uint32_t i = 0; i < sizeof(kText); ++i) REX_STORE_U8(ts + 16 + i, uint8_t(kText[i]));
  ctx.r3.u64 = L;
  ctx.r4.u64 = 2;  // LUA_ERRRUN
  ctx.r1.u64 = area - 0x100;
  sub_8299A440(ctx, base);
}
}  // namespace bf1943
#endif
