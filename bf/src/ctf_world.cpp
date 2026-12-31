// Capture the Flag in the world: the flags' poles (decision D322). The user, 13 Dec 2026: "Now we need to place a flag
// pole for each teams flag, and remove the other poles in the map for this game mode."
//
// How a capture point gets its pole (sub_82240728, run as its entity is made; r3 the entity, its data at +0x14):
//   - the data's CapturePoint (+0xC8) is the pole's blueprint (Guadalcanal's five points: objects/objects/mp_flagpole),
//     built into the entity's +0x7C;
//   - its FlagTemplates (+0xE0, an array object of 20 bytes, its elements at +0xF0: the neutral, US and Japanese
//     flags) are built one a team into +0x80, +0x84, +0x88;
//   - the flag of its team is put up (+0xC4) when IsVisible (+0x12D) is set.
//   A team's base has neither: no pole stands at Guadalcanal's airfields (the level file: CapturePoint empty, no
//   FlagTemplates).
// In a Capture the Flag match, while each point is made:
//   - a team's base (InitialOwnerTeam +0x128 a team, UnableToChangeTeam +0x135 set, no pole of its own) is lent a
//     Conquest point's pole and flags and made visible, so the game builds the same pole with its team's flag there;
//   - a Conquest point is lent a base's empty flag list and no pole, so nothing stands there;
//   the lent fields are put back after the call. A base's IsVisible stays set: the game raises its team's flag by it.
// The per-frame code (sub_8222FFD8, r3 the entity) and a change of team (sub_822304B8) look for a missing flag object
// before using one, so a point without any is safe. The per-frame code puts the flag of the point's team (+0x78) at
// the pole's foot plus that team's height (+0xCC + team * 4, a float) times how far it is raised (+0xC8 of the
// entity): while a team's flag is away from its base (taken or lying somewhere), that height is set 100 m below, so
// the pole stands bare; it is put back when the flag comes home.
// The flag away from its base (the user, 13 Dec 2026, chose "Dropped flag in world" next, and asked: "Shouldn't we
// have the flag holding animations and pole too?"): each team has a loose pole, a Conquest point's own pole lent back to
// it as it is made (the first two points made, one a team), moved each frame by the object's own set-transform call
// (vtable +68, as the per-frame code moves a flag) and shrunk to kLooseScale. While a team's flag lies somewhere, the
// loose pole stands there and the base's flag object (lowered out of sight at the base) flies from its top; while it
// is carried, both go with the carrier (his soldier found each frame from the game's player list: the carrying team's
// soldier nearest where the host last said the flag was, kept while he stays near it). At home, the loose pole is put
// 100 m under its Conquest point. The holding animations come later; the pole stands upright at his side for now.
// Each game decides for itself (WorldIsCtf): the server by its mode, a player's game by the host's word, which comes a
// few seconds before its level is made. A point made before that word keeps Conquest's pole.

#include <algorithm>
#include <cmath>
#include <atomic>
#include <chrono>
#include <mutex>
#include <cstdint>
#include <cstring>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <rex/hook.h>
#include <rex/logging.h>

#include "bf1943_pch.h"

#include <bf/reborn/guest_walk.h>
#include "ctf.h"
#include <bf/reborn/ctf_places.h>  // ours: Wake Island's and Iwo Jima's bases

namespace bf1943::ctf {
namespace {

constexpr uint32_t kPointDataVtable = 0x8205CF60;  // CapturePointEntityData
constexpr uint32_t kData = 0x14;                   // the entity's data
constexpr uint32_t kPole = 0xC8, kFlags = 0xE0, kFlagsSize = 20, kFlagItems = kFlags + 16;
constexpr uint32_t kName = 0x11C, kTeam = 0x128, kVisible = 0x12D, kFixed = 0x135;

bool Plausible(uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); }
uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  uint8_t* p = base + a;
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}

std::string PointName(const uint8_t* base, uint32_t data) {
  std::string s;
  const uint32_t at = Load32(base, data + kName);
  if (!Plausible(at & ~3u)) return s;
  for (uint32_t i = 0; i < 63; ++i) {
    const char c = char(base[at + i]);
    if (c < 32 || c > 126) break;
    s += c;
  }
  return s;
}

bool IsPointData(const uint8_t* base, uint32_t data) { return Plausible(data) && Load32(base, data) == kPointDataVtable; }
bool HasPole(const uint8_t* base, uint32_t data) { return Plausible(Load32(base, data + kPole)); }
bool HasFlags(const uint8_t* base, uint32_t data) { return Plausible(Load32(base, data + kFlagItems)); }
// A team's base: held by a team from the start, never changes hands, and has no pole of its own.
bool IsTeamBase(const uint8_t* base, uint32_t data) {
  const uint32_t team = Load32(base, data + kTeam);
  return (team == 1 || team == 2) && base[data + kFixed] != 0 && !HasPole(base, data);
}

// The level's other points, found near this one (a level's data sits together): one with a pole and flags (lent to
// the bases) and a base (its empty flag list lent to the Conquest points). 0: none found.
struct Donors {
  uint32_t full = 0, empty = 0;
};
Donors FindDonors(const uint8_t* base, uint32_t data) {
  Donors d;
  // Ours: on Linux too (bf/reborn/guest_walk.h). The search names each place once, so this point goes by that name too:
  // without it nothing lay near Guadalcanal's points, and no pole stood at a base or in a carrier's hands (28 to 30 Dec 2026).
  data = bf::reborn::held_address(data);
  constexpr uint32_t kSpan = 4u << 20;
  const uint64_t lo = data > kSpan ? data - kSpan : 0x00100000u, hi = std::min<uint64_t>(uint64_t(data) + kSpan, 0xFFF00000u);
  bf::reborn::each_held_run(base, lo, hi, [&](uint64_t start, uint64_t end) {
    for (uint64_t p = (start + 3) & ~3ull; p + 0x140 <= end && !(d.full && d.empty); p += 4) {
      const uint32_t at = uint32_t(p);
      if (at == data || Load32(base, at) != kPointDataVtable) continue;
      if (!d.full && HasPole(base, at) && HasFlags(base, at)) d.full = at;
      if (!d.empty && IsTeamBase(base, at) && !HasFlags(base, at)) d.empty = at;
    }
  });
  return d;
}

// The bases' entities as made in this level (one a team), and the flag height each had before it was lowered.
struct BasePole {
  uint32_t entity = 0, data = 0, kept_height = 0;
  bool lowered = false;
};
std::mutex g_poles_mutex;
BasePole g_poles[2];
// Each team's loose pole (a Conquest point's), and the carrier's soldier last found for its flag.
struct LoosePole {
  uint32_t entity = 0, data = 0;
  uint32_t soldier = 0;  // the carrier's soldier (0: none found)
  int said = -1;         // the state last logged
};
LoosePole g_loose[2];
constexpr float kLooseScale = 0.3f;  // the loose pole against a base's
constexpr float kHandHeight = 0.9f;  // the pole's foot above a carrier's feet
// In the hands, the flag this much lower down the pole (m): its top at the pole's top (the user, 14 Dec 2026: "Shift
// the flag mesh down so the top meets the top of the pole"; it rose about 1 m past the tip, run ctf3p10; at 1 m it
// sat 0.3 m below it, run ctf3p12).
constexpr float kHeldFlagDrop = 0.7f;
constexpr float kBackHeight = 0.45f, kBackBehind = 0.22f;  // seated: the pole's foot on his back (over his origin, behind)
constexpr uint32_t kOwner = 0x78, kHeights = 0xCC;
uint32_t FloatBits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}

float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t u = Load32(base, a);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
bool InImage(uint32_t a) { return a >= 0x82000000u && a < 0x83000000u; }

// The object a reference holds, as the per-frame code reads a point's flag (+0xC4): the cell's object, less 12.
uint32_t RefObject(const uint8_t* base, uint32_t at) {
  const uint32_t cell = Load32(base, at);
  if (!Plausible(cell)) return 0;
  const uint32_t o = Load32(base, cell);
  return Plausible(o) && o >= 12 && InImage(Load32(base, o - 12)) ? o - 12 : 0;
}
// A point's pole (+0x7C): the object itself, or a reference as the flag's.
uint32_t PoleObject(const uint8_t* base, uint32_t entity) {
  const uint32_t v = Load32(base, entity + 0x7C);
  if (Plausible(v) && InImage(Load32(base, v))) return v;
  return RefObject(base, entity + 0x7C);
}
uint32_t SetTransformFn(const uint8_t* base, uint32_t object) {
  const uint32_t vt = object ? Load32(base, object) : 0;
  const uint32_t fn = InImage(vt) ? Load32(base, vt + 68) : 0;
  return InImage(fn) ? fn : 0;
}

void CallAt(PPCContext& ctx, uint8_t* base, uint32_t target) { REX_CALL_INDIRECT_FUNC(target); }

// The object's own set-transform call (vtable +68; r4 a 4 x 4 matrix, rows right, up, forward, place), as the
// per-frame code puts a flag up. The matrix is written below the caller's stack.
void SetTransform(PPCContext& outer, uint8_t* base, uint32_t object, const float m[16]) {
  const uint32_t fn = SetTransformFn(base, object);
  if (!fn) return;
  const uint32_t buf = (outer.r1.u32 - 512) & ~15u;
  for (int i = 0; i < 16; ++i) Store32(base, buf + 4 * i, FloatBits(m[i]));
  PPCContext call = outer;
  call.r1.u64 = buf - 256;
  call.r3.u64 = object;
  call.r4.u64 = buf;
  CallAt(call, base, fn);
}

// The game's players (map_players.cpp): the manager's list, each player's team (+0x30) and soldier (+0x138, its
// transform's rows at +0x3A0: right, up, forward, place).
constexpr uint32_t kManager = 0x82AF3AE4, kSoldierVtable = 0x82007518;
// The carrying team's soldier nearest `pos` (the last one while he stays within 30 m; else the nearest within 15 m);
// his transform into `m`. 0: none.
uint32_t CarrierSoldier(const uint8_t* base, int team, const float pos[3], uint32_t last, float m[16]) {
  const uint32_t manager = Load32(base, kManager);
  if (!Plausible(manager)) return 0;
  const uint32_t begin = Load32(base, manager + 0x98), end = Load32(base, manager + 0x9C);
  if (!Plausible(begin) || !Plausible(end) || end < begin || (end - begin) / 4 > 128) return 0;
  uint32_t best = 0;
  float best_d = 15.0f;
  for (uint32_t e = begin; e < end; e += 4) {
    const uint32_t p = Load32(base, e);
    if (!Plausible(p) || Load32(base, p + 0x30) != uint32_t(team)) continue;
    const uint32_t soldier = Load32(base, p + 0x138);
    if (!Plausible(soldier) || Load32(base, soldier) != kSoldierVtable) continue;
    const float dx = LoadF(base, soldier + 0x3D0) - pos[0], dy = LoadF(base, soldier + 0x3D4) - pos[1],
                dz = LoadF(base, soldier + 0x3D8) - pos[2];
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(d)) continue;
    if (soldier == last && d < 30.0f) {
      best = soldier;
      break;
    }
    if (d < best_d) best = soldier, best_d = d;
  }
  if (best)
    for (int i = 0; i < 16; ++i) m[i] = LoadF(base, best + 0x3A0 + 4 * i);
  return best;
}

// Where team `team`'s flag is to be shown away from its base: the loose pole's matrix and the flag's (at the pole's
// top). False while it is home (or nothing is known).
bool AwayMatrices(const uint8_t* base, int team, float pole[16], float flag[16]) {
  const View v = Current();
  const Flag* f = nullptr;
  for (const Flag& x : v.flags)
    if (x.team == team) f = &x;
  if (!v.on || !f || f->state == State::kHome) return false;
  float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, f->pos[0], f->pos[1], f->pos[2], 1};
  bool first_person = false;  // the local carrier's pole in his fist (drawn as the arms are: InArmsView)
  bool in_hands = false;
  LoosePole& l = g_loose[team - 1];
  if (f->state == State::kCarried) {
    float s[16];
    l.soldier = CarrierSoldier(base, team == 1 ? 2 : 1, f->pos, l.soldier, s);
    if (l.soldier) NoteCarrierBody(team, s + 12);
    if (l.soldier && f->carrier_seated) {
      // In a vehicle's or a gun's seat, on his back (the user, 14 Dec 2026: "When in a gunner seat, the flag is
      // placed on the player models back, like in Halo"): the pole's foot behind his waist, leaning back 20 degrees.
      const float c = 0.9397f, sn = 0.3420f;
      for (int k = 0; k < 3; ++k) {
        m[k] = s[k];
        m[4 + k] = c * s[4 + k] - sn * s[8 + k];
        m[8 + k] = c * s[8 + k] + sn * s[4 + k];
        m[12 + k] = s[12 + k] + kBackHeight * s[4 + k] - kBackBehind * s[8 + k];
      }
      m[3] = m[7] = m[11] = 0, m[15] = 1;
    } else {
      float foot[3], axis[3];
      const float* close_to = l.soldier ? s + 12 : f->pos;
      if (HeldPole(close_to, foot, axis, &first_person)) {
        in_hands = true;
        // In his fist (ctf_pose.cpp, the holding pose; the user, 12 Dec 2026: new animations for the mode): the pole
        // along the direction the pose holds it, his own axes turned onto it.
        float r[3] = {1, 0, 0}, fw[3] = {0, 0, 1};
        if (l.soldier) r[0] = s[0], r[1] = s[1], r[2] = s[2];
        const float d = r[0] * axis[0] + r[1] * axis[1] + r[2] * axis[2];
        for (int k = 0; k < 3; ++k) r[k] -= d * axis[k];
        const float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        if (rl > 1e-4f)
          for (float& x : r) x /= rl;
        fw[0] = r[1] * axis[2] - r[2] * axis[1], fw[1] = r[2] * axis[0] - r[0] * axis[2];
        fw[2] = r[0] * axis[1] - r[1] * axis[0];
        if (l.soldier && fw[0] * s[8] + fw[1] * s[9] + fw[2] * s[10] < 0)  // his own handedness
          for (float& x : fw) x = -x;
        for (int k = 0; k < 3; ++k) m[k] = r[k], m[4 + k] = axis[k], m[8 + k] = fw[k], m[12 + k] = foot[k];
        m[3] = m[7] = m[11] = 0, m[15] = 1;
#if defined(BF_DEV_TOOLS)
        const float grip[3] = {foot[0] + 0.75f * axis[0], foot[1] + 0.75f * axis[1], foot[2] + 0.75f * axis[2]};
        DevNote("the pole's grip, as placed", grip);
#endif
      } else {
        if (l.soldier) {
          std::memcpy(m, s, sizeof(m));
          m[3] = m[7] = m[11] = 0, m[15] = 1;
          for (int k = 0; k < 3; ++k)  // at his right side, a little ahead
            m[12 + k] += 0.35f * s[k] + 0.15f * s[8 + k];
        }
        for (int k = 0; k < 3; ++k) m[12 + k] += kHandHeight * m[4 + k];
      }
    }
  } else {
    l.soldier = 0;
  }
  const int state = int(f->state) * 4 + (l.soldier != 0) * 2 + (f->state == State::kCarried && f->carrier_seated);
  if (state != l.said) {
    l.said = state;
    REXLOG_INFO("BF ctf: {}'s flag shown {} at {:.1f} {:.1f} {:.1f}", team == 1 ? "the US" : "Japan",
                f->state == State::kCarried
                    ? (!l.soldier ? "where the host last had its carrier"
                                  : f->carrier_seated ? "on its seated carrier's back" : "with its carrier")
                    : "lying",
                m[12], m[13], m[14]);
  }
  float height = 0;
  {
    const uint32_t bits = g_poles[team - 1].kept_height;
    std::memcpy(&height, &bits, 4);
  }
  if (!(height > 0.5f && height < 50.0f)) height = 8.0f;
  for (int i = 0; i < 16; ++i) pole[i] = flag[i] = m[i];
  for (int i = 0; i < 12; ++i) pole[i] *= (i % 4 == 3) ? 1.0f : kLooseScale;
  const float along = height * kLooseScale - (in_hands ? kHeldFlagDrop : 0.0f);
  for (int k = 0; k < 3; ++k) flag[12 + k] += along * m[4 + k];
  if (first_person) {
    InArmsView(pole, true), InArmsView(flag, false);
    PublishHeld(pole, flag);  // D551: drawn with the hands, not behind them
  }
  return true;
}

std::string Hex(const uint8_t* p, size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i) s += fmt::format("{:02X}{}", p[i], (i % 4 == 3 && i + 1 < n) ? " " : "");
  return s;
}

}  // namespace
}  // namespace bf1943::ctf

REX_EXTERN(__imp__sub_82240728);
REX_HOOK_RAW(sub_82240728) {
  using namespace bf1943::ctf;
  const uint32_t entity = ctx.r3.u32;
  const uint32_t data = Plausible(entity) ? Load32(base, entity + kData) : 0;
  if (!IsPointData(base, data) || !WorldIsCtf()) {
    __imp__sub_82240728(ctx, base);
    return;
  }
  // Ours: a level with a table of places. Its points have their own poles; the data is as the table has it now.
  namespace places = bf::reborn::ctf_places;
  if (const places::Point* place = places::prepare(base, data)) {
    __imp__sub_82240728(ctx, base);
    static std::chrono::steady_clock::time_point last{};
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock(g_poles_mutex);
    if (now - last > std::chrono::seconds(10)) g_loose[0] = g_loose[1] = {}, g_poles[0] = g_poles[1] = {};
    last = now;
    if (place->role == places::Role::kBase) g_poles[place->team - 1] = {entity, data, 0, false};
    if (place->loose_pole) g_loose[place->loose_pole - 1] = {entity, data};
    return;
  }
  const bool team_base = IsTeamBase(base, data);
  const bool conquest = HasPole(base, data) || HasFlags(base, data);
  const std::string name = PointName(base, data);
  if (!team_base && !conquest) {
    __imp__sub_82240728(ctx, base);
    return;
  }
  const Donors d = FindDonors(base, data);
  const uint32_t from = team_base ? d.full : d.empty;
  // The first two Conquest points made keep a pole (the loose poles), without flags.
  // A level's points are made within a moment: one made 10 s after the last starts a new level's.
  int loose = 0;
  {
    static std::chrono::steady_clock::time_point last{};
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock(g_poles_mutex);
    if (now - last > std::chrono::seconds(10)) g_loose[0] = g_loose[1] = {};
    last = now;
    if (!team_base && d.full)
      for (int t = 0; t < 2 && !loose; ++t)
        if (!g_loose[t].entity) g_loose[t] = {entity, data}, loose = t + 1;
  }
  if (!from) {
    REXLOG_WARN("BF ctf: {}: no {} found near it: left as the level has it", name,
                team_base ? "point with a pole to lend it one" : "base with no flags to lend its empty list");
    __imp__sub_82240728(ctx, base);
    return;
  }
  uint8_t kept[kFlagsSize];
  std::memcpy(kept, base + data + kFlags, kFlagsSize);
  const uint32_t kept_pole = Load32(base, data + kPole);
  std::memcpy(base + data + kFlags, base + from + kFlags, kFlagsSize);
  Store32(base, data + kPole, team_base || loose ? Load32(base, d.full + kPole) : 0);
  if (team_base) base[data + kVisible] = 1;
  __imp__sub_82240728(ctx, base);
  std::memcpy(base + data + kFlags, kept, kFlagsSize);
  Store32(base, data + kPole, kept_pole);
  if (team_base) {
    const uint32_t team = Load32(base, data + kTeam);
    std::lock_guard lock(g_poles_mutex);
    g_poles[team - 1] = {entity, data, 0, false};
  }
  if (team_base)
    REXLOG_INFO("BF ctf: {} (team {}'s base): its pole and flags made as {}'s (flags {} for {}; entity +7C {:08X})", name,
                Load32(base, data + kTeam), PointName(base, from), Hex(base + from + kFlags, kFlagsSize),
                Hex(kept, kFlagsSize), Load32(base, entity + 0x7C));
  else if (loose)
    REXLOG_INFO("BF ctf: {}: made with a pole and no flags, {}'s loose pole (entity +7C {:08X})", name,
                loose == 1 ? "the US" : "Japan", Load32(base, entity + 0x7C));
  else
    REXLOG_INFO("BF ctf: {}: made without its pole and flags (entity +7C {:08X})", name, Load32(base, entity + 0x7C));
}

// Each frame, a base's flag: lowered out of sight while that team's flag is away, raised again when it is home; and
// while it is away, the flag and its team's loose pole shown where it is (AwayMatrices).
REX_EXTERN(__imp__sub_8222FFD8);
REX_EXTERN(sub_822A7BB0);  // an entity's transform (r3: its 4 x 4 matrix)
REX_HOOK_RAW(sub_8222FFD8) {
  using namespace bf1943::ctf;
  const uint32_t entity = ctx.r3.u32;
  int team = 0, loose = 0;
  {
    std::lock_guard lock(g_poles_mutex);
    for (int i = 0; i < 2; ++i) {
      if (g_poles[i].entity == entity && entity) team = i + 1;
      if (g_loose[i].entity == entity && entity) loose = i + 1;
    }
  }
  if (!team && !loose) {
    __imp__sub_8222FFD8(ctx, base);
    return;
  }
  const uint32_t data = Plausible(entity) ? Load32(base, entity + kData) : 0;
  float pole[16], flag[16];
  bool shown = false, park = false;
  uint32_t flag_object = 0, pole_object = 0;
  {
    const View v = Current();
    std::lock_guard lock(g_poles_mutex);
    if (team) {
      BasePole& p = g_poles[team - 1];
      if (data != p.data || !IsPointData(base, data)) {
        p = {}, team = 0;  // another level: forget it
      } else {
        bool away = false;
        for (const Flag& f : v.flags)
          if (v.on && f.team == team && f.state != State::kHome) away = true;
        const uint32_t owner = Load32(base, entity + kOwner);
        const uint32_t slot = entity + kHeights + std::min<uint32_t>(owner, 16) * 4;
        if (away && !p.lowered) {
          p.kept_height = Load32(base, slot), p.lowered = true;
          Store32(base, slot, FloatBits(-100.0f));
          REXLOG_INFO("BF ctf: {}'s pole stands bare (its flag is away)", team == 1 ? "the US" : "Japan");
        } else if (!away && p.lowered) {
          Store32(base, slot, p.kept_height), p.lowered = false;
          REXLOG_INFO("BF ctf: {}'s flag is back on its pole", team == 1 ? "the US" : "Japan");
        }
        shown = AwayMatrices(base, team, pole, flag);
        if (shown) flag_object = RefObject(base, entity + 0xC4);
      }
    }
    if (loose) {
      LoosePole& l = g_loose[loose - 1];
      if (data != l.data || !IsPointData(base, data)) {
        l = {}, loose = 0;
      } else {
        pole_object = PoleObject(base, entity);
        // Only through the flag's own call (the same set-transform function): another class's +68 may be another call.
        const uint32_t base_flag = g_poles[loose - 1].entity ? RefObject(base, g_poles[loose - 1].entity + 0xC4) : 0;
        const uint32_t fn = SetTransformFn(base, pole_object), flag_fn = SetTransformFn(base, base_flag);
        static int told[2] = {};
        if (!fn || fn != flag_fn) {
          if (flag_fn && told[loose - 1] != 1) {
            told[loose - 1] = 1;
            REXLOG_WARN("BF ctf: {}'s loose pole not moved: its object {:08X} (vtable {:08X}, +68 {:08X}) is not set "
                        "as the flag's (+68 {:08X})", loose == 1 ? "the US" : "Japan", pole_object,
                        pole_object ? Load32(base, pole_object) : 0u, fn, flag_fn);
          }
          pole_object = 0;
        } else {
          if (told[loose - 1] != 2) {
            told[loose - 1] = 2;
            REXLOG_INFO("BF ctf: {}'s loose pole: object {:08X}, set as the flag (+68 {:08X})",
                        loose == 1 ? "the US" : "Japan", pole_object, fn);
          }
          if (!AwayMatrices(base, loose, pole, flag)) park = true;  // home (or nothing known): out of sight
        }
      }
    }
  }
  // While the hook shows the flag, the game's own code leaves it (it puts a point's flag up only while the point's data
  // has IsVisible set): one place a frame for its cloth.
  const bool hide = team && shown && flag_object;
  if (hide) base[data + kVisible] = 0;
  __imp__sub_8222FFD8(ctx, base);
  if (hide) base[data + kVisible] = 1;
  if (hide) SetTransform(ctx, base, flag_object, flag);
  if (loose && pole_object && park) {
    // 100 m under its own point (the point's transform, sub_822A7BB0: its place in the fourth row).
    PPCContext call = ctx;
    call.r3.u64 = entity;
    sub_822A7BB0(call, base);
    const uint32_t m = call.r3.u32;
    if (!Plausible(m)) return;
    const float parked[16] = {kLooseScale, 0, 0, 0, 0, kLooseScale, 0, 0, 0, 0, kLooseScale, 0,
                              LoadF(base, m + 48), LoadF(base, m + 52) - 100.0f, LoadF(base, m + 56), 1};
    std::memcpy(pole, parked, sizeof(pole));
  }
  if (loose && pole_object) SetTransform(ctx, base, pole_object, pole);
}
