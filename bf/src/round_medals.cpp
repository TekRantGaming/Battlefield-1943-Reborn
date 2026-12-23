// The medals and ranks the game's own HUD announces (round_medals.h).
//
// The engine's part, read from the generated code (22 Dec 2026, docs/STATS.md): three functions hand the HUD's movie an
// "uAward" message, a medal or a rank to show:
//   sub_824415C8, sub_82441768  (r4 what it is, r6 and r7 its two texts, r8 the sound; eastl strings)
//   sub_82441990                (r4 what it is, r5 the medal: its texts at + 28 and + 12, r6 a number)
// Seen in a match: "AWARD_STAMP_SMG_NAME" "Awards/images/Stamps/SMGEfficiency" "Sound/Beach_Music/BMUS_JPSting02B_Wave",
// and for a rank "RANK_NAME_11" "Awards/images/ranks/R011" "Sound/Beach_Music/BMUS_USSting02A_Wave".
#include "round_medals.h"

#include <imgui.h>

#include <mutex>

#include "bf1943_pch.h"
#include "guest_readable.h"

#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

namespace bf1943::round_medals {
namespace {
std::mutex g_mutex;
std::vector<Shown> g_shown;

uint32_t L32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
bool Readable(uint32_t address, uint32_t size) {
  if (address < 0x00100000u || address + size < address) return false;
  auto* state = rex::system::kernel_state();
  rex::memory::Memory* memory = state ? state->memory() : nullptr;
  return memory && GuestCommittedReadable(memory, address, size);
}
std::string Text(const uint8_t* base, uint32_t obj) {
  if (!Readable(obj, 8)) return {};
  const uint32_t b = L32(base, obj), e = L32(base, obj + 4);
  if (!b || e <= b || e - b > 256 || !Readable(b, e - b)) return {};
  return std::string(reinterpret_cast<const char*>(base + b), e - b).c_str();
}
void Keep(Shown s) {
  REXLOG_INFO("BF medals: the HUD shows \"{}\" \"{}\" \"{}\" \"{}\"", s.what, s.picture, s.sound, s.more);
  s.at = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0;
  std::lock_guard lock(g_mutex);
  if (g_shown.size() < 200) g_shown.push_back(std::move(s));
}
}  // namespace

int DogTag(const Shown& s) {  // (sub_82441990: the picture "Awards/images/DT1", the number is the rank it is of)
  const size_t at = s.picture.rfind("/DT");
  if (at == std::string::npos || at + 4 != s.picture.size() || s.picture[at + 3] < '1' || s.picture[at + 3] > '3') return 0;
  return s.picture[at + 3] - '0';
}
std::vector<Shown> List() {
  std::lock_guard lock(g_mutex);
  return g_shown;
}
void Clear() {
  std::lock_guard lock(g_mutex);
  g_shown.clear();
}
}  // namespace bf1943::round_medals

using namespace bf1943::round_medals;

REX_EXTERN(__imp__sub_824415C8);
REX_HOOK_RAW(sub_824415C8) {
  Keep({Text(base, ctx.r4.u32), Text(base, ctx.r6.u32), Text(base, ctx.r7.u32), Text(base, ctx.r8.u32)});
  __imp__sub_824415C8(ctx, base);
}
REX_EXTERN(__imp__sub_82441768);
REX_HOOK_RAW(sub_82441768) {
  Keep({Text(base, ctx.r4.u32), Text(base, ctx.r6.u32), Text(base, ctx.r7.u32), Text(base, ctx.r8.u32)});
  __imp__sub_82441768(ctx, base);
}
REX_EXTERN(__imp__sub_82441990);
REX_HOOK_RAW(sub_82441990) {
  const uint32_t medal = ctx.r5.u32;
  Keep({Text(base, ctx.r4.u32), Text(base, medal + 28), Text(base, medal + 12), std::to_string(ctx.r6.s32)});
  __imp__sub_82441990(ctx, base);
}
