// The voices on the Isle of Arran (sides_voices.h): who speaks which language. For a source that has the game's memory and its levels'
// names; behind Rush's screen (game/rush_ui.inc).
//
// sub_82269A60 makes a recording's name out of a line's name: "BVOX_Jap_AaKill" -> "Sound/VO/EN/MP/Beach_MP_US/BVOX_US_AaKill_02_wave".
// r5 is the text that it writes. In it sub_82265370 gets its own copy of the line's name (r4) before the line is looked up by it, and
// the folder comes from the trees of the player's language. Both texts in the game's memory: where they begin, where they end.
#include <bf/reborn/arran.h>
#include <bf/reborn/game/sides_voices.h>

REX_EXTERN(__imp__sub_82265370);
REX_EXTERN(__imp__sub_82269A60);
namespace bf::reborn::sides {
namespace {
thread_local int g_speaks;  // 1: the British, 2: the Germans, 0: nobody of them
bool voices_on() {
#if defined(BF_DEV_TOOLS)
  static const bool off = [] { const char* v = std::getenv("BF_DEV_SIDES_VOICES"); return v && *v == '0'; }();  // to compare
  if (off) return false;
#endif
  return !REXCVAR_GET(server) && arran::is_folder(bf1943::LastLevelFolder());
}
uint32_t word_at(const uint8_t* base, uint32_t a) { return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3]; }
}  // namespace
}  // namespace bf::reborn::sides
REX_HOOK_RAW(sub_82265370) {
  using namespace bf::reborn::sides;
  const uint32_t text = ctx.r4.u32, from = word_at(base, text), to = word_at(base, text + 4);
  int by = 0;
  std::string line;
  if (from && to > from && to - from < 200 && voices_on()) line = said_for({reinterpret_cast<const char*>(base + from), to - from}, by);
  if (line.empty() || line.size() > to - from) return __imp__sub_82265370(ctx, base);
  std::memcpy(base + from, line.c_str(), line.size() + 1);
  const uint32_t end = from + uint32_t(line.size());
  for (int k = 0; k < 4; ++k) base[text + 4 + k] = uint8_t(end >> (24 - 8 * k));
  g_speaks = by;
}
REX_HOOK_RAW(sub_82269A60) {
  using namespace bf::reborn::sides;
  const uint32_t made = ctx.r5.u32;
  g_speaks = 0;
  __imp__sub_82269A60(ctx, base);
  const int by = std::exchange(g_speaks, 0);
  if (!by) return;
  const uint32_t from = word_at(base, made), to = word_at(base, made + 4);
  if (!from || to <= from || to - from > 300) return;
  const std::string_view name(reinterpret_cast<const char*>(base + from), to - from);
  if (const size_t at = name.find("/MP/Beach_MP_US/"); at != name.npos && at > 2 && name[at - 3] == '/')
    std::memcpy(base + from + at - 2, by == 2 ? "DE" : "EN", 2);
  static std::atomic<int> told{0};
#if defined(BF_DEV_TOOLS)
  constexpr int kTell = 4000;  // all: to find them again in the recorded sound (BF_DEV_GAME_AUDIO_OUT)
#else
  constexpr int kTell = 6;
#endif
  if (told.fetch_add(1) < kTell) REXLOG_INFO("sides: {} say {}", by == 2 ? "the Germans" : "the British", name);
}
