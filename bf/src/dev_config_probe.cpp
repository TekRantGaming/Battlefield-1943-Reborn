// Developer aid (BF_DEV_TOOLS builds only), BF_CONFIG_PROBE=1: where the game looks for its configuration archives.
// sub_82383738 mounts /data/dist/<platform>/config.zz and, when sub_8266B8A8(fs, &base, &path, 0) says it exists,
// /scratch/config.zip over it (a developer override). Logged: both strings (the string objects hold a pointer to
// their characters first) and the answer.

#if defined(BF_DEV_TOOLS)

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>

namespace {

bool ProbeOn() {
  static const bool on = [] {
    const char* v = std::getenv("BF_CONFIG_PROBE");
    return v && *v == '1';
  }();
  return on;
}

uint32_t Load32(const uint8_t* base, uint32_t a) {
  return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
}

std::string StringObject(const uint8_t* base, uint32_t object) {
  std::string s;
  const uint32_t chars = object ? Load32(base, object) : 0;
  for (uint32_t i = 0; chars && i < 200 && base[chars + i]; ++i) s += char(base[chars + i]);
  return s;
}

}  // namespace

// The settings registry's string getter sub_82616E38(&out, registry, &name) (from the client's state change,
// "Client.SecondaryServerIp"): every name read, once, and the value.
// BF_DEV_STRING_SETTINGS=<name>=<value>[;...] (tests, 4 Dec 2026): a string setting answered with that value, made by the
// game's own string constructor sub_821C6328(&string, chars) as its startup does (e.g. Demo.RecordDemoFileName).
REX_EXTERN(sub_821C6328);
namespace {
const char* StringOverride(const std::string& name) {
  static const std::string list = [] { const char* v = std::getenv("BF_DEV_STRING_SETTINGS"); return std::string(v ? v : ""); }();
  static std::string value;
  for (size_t at = 0; at < list.size();) {
    const size_t end = std::min(list.find(';', at), list.size()), eq = list.find('=', at);
    if (eq < end && eq - at == name.size() && list.compare(at, eq - at, name) == 0)
      return (value = list.substr(eq + 1, end - eq - 1)).c_str();
    at = end + 1;
  }
  return nullptr;
}
}  // namespace

REX_EXTERN(__imp__sub_82616E38);
REX_HOOK_RAW(sub_82616E38) {
  const uint32_t out = ctx.r3.u32;
  static const bool overrides = std::getenv("BF_DEV_STRING_SETTINGS") != nullptr;
  if (!ProbeOn() && !overrides) return __imp__sub_82616E38(ctx, base);
  const std::string name = StringObject(base, ctx.r5.u32);
  __imp__sub_82616E38(ctx, base);
  if (const char* v = StringOverride(name); v && out) {
    const uint32_t n = uint32_t(std::strlen(v) + 1);
    const uint32_t chars = REX_KERNEL_MEMORY()->SystemHeapAlloc(n);  // ponytail: never freed (a test's few bytes)
    std::memcpy(base + chars, v, n);
    PPCContext c = ctx;
    c.r3.u64 = out, c.r4.u64 = chars;
    sub_821C6328(c, base);
    REXLOG_INFO("BF test: string setting {} answered '{}'", name, StringObject(base, out));
  }
  if (!ProbeOn()) return;
  static std::mutex mutex;
  static std::set<std::string> seen;
  std::lock_guard<std::mutex> lock(mutex);
  if (seen.insert(name).second)
    REXLOG_INFO("BF config probe: string setting {} = '{}'", name, StringObject(base, out));
}

REX_EXTERN(__imp__sub_8266B8A8);
REX_HOOK_RAW(sub_8266B8A8) {
  if (!ProbeOn()) return __imp__sub_8266B8A8(ctx, base);
  const std::string a = StringObject(base, ctx.r4.u32), b = StringObject(base, ctx.r5.u32);
  __imp__sub_8266B8A8(ctx, base);
  REXLOG_INFO("BF config probe: exists('{}', '{}') = {}", a, b, ctx.r3.u32 & 0xFF);
}

#endif  // BF_DEV_TOOLS
