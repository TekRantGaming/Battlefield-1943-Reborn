// The Christmas boss mode's shared facts (xmas_boss.cpp on the dedicated server, xmas_boss_client.cpp in players'
// games): Wake Island's carriers, the tree's place and size, the projectiles' arcs, the state message (comms kind 18).
// Plain arithmetic, no game memory. The mode itself: docs/CHRISTMAS-BOSS.md.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace bf1943::xmas_boss {

constexpr float kPi = 3.14159265f;

// Wake Island (levels/wake_island_s.dbx, tools/level_objects.py): the carriers' objects, their forward axis (the long
// one), the decks' height and half sizes, as the bots' walk cells and the decks' invisible boat walls place them.
struct Carrier {
  float origin[3];  // the carrier object's place (its middle, at the water line)
  float fwd[2];     // its long axis on the sea (x, z), unit
  float deck_y;     // the flight deck's height
  float half_len, half_wid;  // the deck box's half length (along fwd) and half width
};
constexpr Carrier kCarriers[2] = {
    // 0: the US carrier (team 1), 1: the Japanese carrier (team 2).
    {{-620.77f, 215.53f, 19.00f}, {-0.9982f, -0.0599f}, 227.8f, 118.0f, 24.0f},
    {{-183.63f, 214.09f, -633.88f}, {-0.3402f, -0.9404f}, 229.3f, 118.0f, 22.0f},
};
constexpr float kSeaLevel = 215.0f;
// The tree: in open sea between the carriers, west of the atoll's southern arm (about 370 m from the US deck, 420 m
// from the Japanese one), seen from both decks over the water. Since the three stage fight (10 Dec 2026) it stands
// 1.65 times its first size: 152 m from the sea to its star's top.
constexpr float kBossAt[3] = {-440.0f, kSeaLevel, -300.0f};
constexpr float kBossScale = 1.65f;          // the renderer's tree is built at 1 and drawn at this
constexpr float kBossHeight = 92.0f * kBossScale;
constexpr float kBossRiseSeconds = 26.0f;    // (the music's first big hit at 0:26 lands on its roar)

// A point's place in a carrier's deck frame: along its long axis, across it, and its height over the deck.
inline void DeckLocal(int c, const float p[3], float* along, float* across, float* up) {
  const Carrier& k = kCarriers[c];
  const float dx = p[0] - k.origin[0], dz = p[2] - k.origin[2];
  *along = dx * k.fwd[0] + dz * k.fwd[1];
  *across = -dx * k.fwd[1] + dz * k.fwd[0];
  *up = p[1] - k.deck_y;
}
// A world point on carrier c's deck: `along` and `across` in metres from its middle.
inline void DeckPoint(int c, float along, float across, float out[3]) {
  const Carrier& k = kCarriers[c];
  out[0] = k.origin[0] + along * k.fwd[0] - across * k.fwd[1];
  out[1] = k.deck_y + 0.5f;
  out[2] = k.origin[2] + along * k.fwd[1] + across * k.fwd[0];
}
// How far inside its deck box a point is (metres to the nearest edge; negative: off the deck), and whether it stands on
// the deck or near it (not in the water under it, not flying high over it).
inline float DeckInside(int c, const float p[3]) {
  float a, s, u;
  DeckLocal(c, p, &a, &s, &u);
  const Carrier& k = kCarriers[c];
  float in = std::min(k.half_len - std::fabs(a), k.half_wid - std::fabs(s));
  // Under the deck: its lower decks (the boats' bay, 8 m down) are the carrier's; 9.5 m down is the sea by its hull
  // (the sea 13 m under the flight deck).
  if (u < -9.5f) in = std::min(in, u + 9.5f);
  return in;
}

// The tree's body for hits: spheres up its trunk (the wide lower tiers to the narrow top), its face (a hit there
// counts double). Heights over the sea when fully risen, at its drawn size.
struct Ball {
  float y, r;  // over the sea when fully risen; radius
};
constexpr Ball kBody[] = {{8 * kBossScale, 26 * kBossScale},  {22 * kBossScale, 23 * kBossScale},
                          {36 * kBossScale, 19 * kBossScale}, {50 * kBossScale, 15 * kBossScale},
                          {62 * kBossScale, 12 * kBossScale}, {74 * kBossScale, 8.5f * kBossScale},
                          {84 * kBossScale, 5.5f * kBossScale}};
constexpr Ball kFace = {58 * kBossScale, 11 * kBossScale};

// The storm of stage 3: a spinning cloud over its head, from which ice shards and the dark angels come and the
// lightning strikes. Its middle and radius.
constexpr float kStormAt[3] = {kBossAt[0], kSeaLevel + kBossHeight + 75.0f, kBossAt[2]};
constexpr float kStormRadius = 115.0f;

// A ray (from, unit dir) against a sphere: the distance along it, or -1.
inline float RaySphere(const float o[3], const float d[3], const float c[3], float r) {
  const float m[3] = {o[0] - c[0], o[1] - c[1], o[2] - c[2]};
  const float b = m[0] * d[0] + m[1] * d[1] + m[2] * d[2];
  const float cc = m[0] * m[0] + m[1] * m[1] + m[2] * m[2] - r * r;
  if (cc > 0 && b > 0) return -1;
  const float disc = b * b - cc;
  if (disc < 0) return -1;
  const float t = -b - std::sqrt(disc);
  return t < 0 ? 0 : t;
}
// The tree's height now: `rise` 0 under the sea, 1 risen. Its parts' places are kBossAt + (0, ball.y * rise - drop, 0).
inline float BossLift(float rise) { return (rise - 1.0f) * (kBossHeight + 16.0f); }

// A projectile's arc: thrown from `from` to `to` in `flight` seconds, its top `apex` metres over the higher end. Its
// place `t` seconds after the throw (0 to flight).
inline void ArcAt(const float from[3], const float to[3], float flight, float apex, float t, float out[3]) {
  const float u = std::clamp(t / std::max(flight, 0.1f), 0.0f, 1.0f);
  for (int i = 0; i < 3; ++i) out[i] = from[i] + (to[i] - from[i]) * u;
  out[1] += 4.0f * apex * u * (1.0f - u);
}
constexpr float kArcApex = 110.0f;  // a thrown present's or bauble's
constexpr float kShardApex = 14.0f;  // a storm shard's: it falls more than it flies

enum Phase : uint8_t {
  kOff = 0,
  kMatch = 1,      // phase 1: the normal match, wrenches for flags
  kAwaken = 2,     // tickets gone: everyone to their carrier, the tree rises
  kFight = 3,      // the boss fight (its three stages: State::stage)
  kSaved = 4,      // the tree fell: Christmas saved, a draw
  kLost = 5,       // a carrier sank: the tree laughs and sinks, the other team wins
  kOver = 6,       // the round's end screen
};
// The fight's stages (State::stage), each begun as the tree's health crosses into the next third of its bar:
//   1 the thrower (presents and bauble bombs, bauble bats), 2 the tide (adds the waves at both carriers and the
//   gingerbread men they wash up), 3 the storm (adds the hurricane over its head: ice shards, lightning, dark angels).
constexpr int kStages = 3;
constexpr float kShiftSeconds = 9.0f;  // a stage's change: the tree hardened (no damage) while it transforms
// The fight's time limit (TekRantGaming, 10 Dec 2026: "a capped time limit with a countdown lets make it 10min"),
// counted from its roar: the tree still standing then wins, Christmas is ruined for everyone and the round ends.
constexpr float kFightLimit = 600.0f;
// The normal match before it (phase 1, wrenches for flags): the tree wakes when it has run this long, or sooner if a
// team's tickets run out (TekRantGaming, 12 Dec 2026: "give them 10min timer and after that 10min timer thats when the
// fight happens"). The state carries the server's own (State::match_limit), for its tests' shorter ones.
// 15 minutes (TekRantGaming, 14 Dec 2026: "update the boss fight version of wake island conquest section from 3min to
// 15min"; it was 3 for testing since 12 Dec). An event server's events.json "match_seconds" still overrides it.
constexpr float kMatchLimit = 900.0f;
enum Anim : uint8_t { kAnimHidden = 0, kAnimRise, kAnimIdle, kAnimRoar, kAnimThrow, kAnimCharge, kAnimStagger,
                      kAnimWave, kAnimHurt, kAnimDie, kAnimLaugh, kAnimShift2, kAnimShift3, kAnimSummon };
enum ProjKind : uint8_t { kPresent = 0, kBauble = 1, kShard = 2 };
enum ProjState : uint8_t { kFlying = 0, kShotDown = 1, kLanded = 2 };
enum EventType : uint8_t {
  kEvRoar = 1, kEvWrench = 2, kEvShotDown = 3, kEvImpact = 4, kEvWaveHit = 5, kEvStagger = 6, kEvRage = 7,
  kEvDeath = 8, kEvLaugh = 9, kEvRedeploy = 10, kEvThrow = 11, kEvHit = 12, kEvCarrierSunk = 13,
  // The three stage fight's (version 2):
  kEvStage = 14,       // team: the stage now (2, 3); pos the tree's face
  kEvBoltMark = 15,    // a strike coming at a carrier's deck (team its carrier + 1) in kBoltWarn seconds: pos
  kEvBolt = 16,        // a lightning strike at pos (team: the carrier it hit + 1; 0 the sea)
  kEvMinionDown = 17,  // a minion shot down at pos (team: its kind + 1)
  kEvMinionBoom = 18,  // a minion reached its carrier (team its carrier + 1) at pos
  kEvSwarm = 19,       // minions set out from pos (team: their kind + 1): their cry
  kEvRepair = 20,      // a carrier's crews repaired it at a stage's change (team its carrier + 1)
  kEvWaveCharge = 21,  // the tree slams its arms into the sea: a pair of waves charges
  kEvShardVolley = 22, // shards leave the storm at pos
};
constexpr float kBoltWarn = 1.8f;

// ---------------------------------------------------------------------------------------------------------------
// The minions. Each flies (or climbs and runs) a path fixed when it sets out: its kind, a start, an end on its
// carrier's deck, a seed, its age; the server and every game work out its place from those (MinionAt), so it moves
// smoothly between messages. Shot down (its health gone) or at its end (it hits the carrier) it stops.
enum MinionKind : uint8_t {
  kBat = 0,     // a bauble bat: a glass bauble on holly-leaf wings; weaves in from the tree, dives at the deck
  kGinger = 1,  // a gingerbread man washed up by a wave: climbs the hull, runs over the deck, lights its fuse
  kAngel = 2,   // a dark angel from the storm: spirals down, circles its carrier once, dives
};
enum MinionState : uint8_t { kMinLive = 0, kMinDown = 1, kMinBoom = 2 };
// A minion's path's length (seconds) by its kind and its start and end.
inline float Dist3(const float a[3], const float b[3]) {
  return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}
constexpr float kGingerEmerge = 1.6f, kGingerClimb = 7.0f, kGingerSpeed = 3.6f, kGingerFuse = 3.0f;
inline float MinionLength(uint8_t kind, const float from[3], const float to[3]) {
  switch (kind) {
    case kBat: return 4.0f + Dist3(from, to) / 30.0f;
    case kGinger: {
      const float run = std::hypot(to[0] - from[0], to[2] - from[2]);
      return kGingerEmerge + kGingerClimb + run / kGingerSpeed + kGingerFuse;
    }
    default: return 9.0f + Dist3(from, to) / 34.0f + 8.0f;
  }
}
inline float Hash01(uint32_t x) {
  x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu, x ^= x >> 16;
  return float(x & 0xFFFFFF) / float(0x1000000);
}
// Its place `t` seconds into its path of `length` (and its heading: unit, along its way).
inline void MinionAt(uint8_t kind, const float from[3], const float to[3], uint8_t seed, float length, float t,
                     float out[3], float fwd[3]) {
  const float u = std::clamp(t / std::max(length, 0.1f), 0.0f, 1.0f);
  const float s1 = Hash01(seed * 3u + 1u) * 6.2831853f, s2 = Hash01(seed * 7u + 5u);
  float p[3] = {};
  if (kind == kGinger) {
    // From the sea by the hull (from) up the side to the deck's edge over it, then over the deck to `to`.
    const float run = std::hypot(to[0] - from[0], to[2] - from[2]);
    const float t_run = run / kGingerSpeed;
    if (t < kGingerEmerge) {
      const float e = t / kGingerEmerge;
      p[0] = from[0], p[2] = from[2], p[1] = kSeaLevel - 2.5f + 2.8f * e;
      fwd[0] = 0, fwd[1] = 1, fwd[2] = 0;
    } else if (t < kGingerEmerge + kGingerClimb) {
      const float e = (t - kGingerEmerge) / kGingerClimb;
      p[0] = from[0] + (to[0] - from[0]) * (1.6f / std::max(run, 1.6f)) * e * e;
      p[2] = from[2] + (to[2] - from[2]) * (1.6f / std::max(run, 1.6f)) * e * e;
      p[1] = kSeaLevel + 0.3f + (to[1] - 0.5f - kSeaLevel - 0.3f) * e;
      fwd[0] = 0, fwd[1] = 1, fwd[2] = 0;
    } else {
      const float e = std::clamp((t - kGingerEmerge - kGingerClimb) / std::max(t_run, 0.1f), 0.0f, 1.0f);
      const float k = 1.6f / std::max(run, 1.6f);
      const float a = k + (1.0f - k) * e;
      for (int i = 0; i < 3; i += 2) p[i] = from[i] + (to[i] - from[i]) * a;
      p[1] = to[1] - 0.5f + 0.18f * std::fabs(std::sin(t * 9.0f));  // (its run's bounce)
      const float l = std::max(run, 0.01f);
      fwd[0] = (to[0] - from[0]) / l, fwd[1] = 0, fwd[2] = (to[2] - from[2]) / l;
    }
    for (int i = 0; i < 3; ++i) out[i] = p[i];
    return;
  }
  // The fliers: a curve out to a point over the deck, a circle round it (the angels), then the dive.
  const float dx = to[0] - from[0], dz = to[2] - from[2];
  const float flat = std::max(std::hypot(dx, dz), 1.0f);
  const float ax = dx / flat, az = dz / flat;  // along the way, flat
  const float sx = -az, sz = ax;               // across it
  const float hover_h = kind == kBat ? 48.0f + 18.0f * s2 : 75.0f + 20.0f * s2;
  const float back = kind == kBat ? 55.0f : 0.0f;
  const float hover[3] = {to[0] - ax * back, to[1] + hover_h, to[2] - az * back};
  const float dive_at = kind == kBat ? 0.82f : 0.86f;
  const float circle_at = kind == kAngel ? 0.52f : dive_at;
  if (u < circle_at) {
    // Out: a bowed curve with a weave across and a bob.
    const float e = u / circle_at;
    const float ee = e * e * (3.0f - 2.0f * e);
    for (int i = 0; i < 3; ++i) p[i] = from[i] + (hover[i] - from[i]) * ee;
    const float bow = std::sin(e * 3.14159265f) * (kind == kBat ? 30.0f : 60.0f) * (s2 > 0.5f ? 1.0f : -1.0f);
    const float weave = std::sin(e * 3.14159265f * (kind == kBat ? 5.0f : 2.0f) + s1) * (kind == kBat ? 9.0f : 14.0f) *
                        std::sin(e * 3.14159265f);
    p[0] += sx * (bow + weave), p[2] += sz * (bow + weave);
    p[1] += std::sin(e * 3.14159265f) * (kind == kBat ? 25.0f : -20.0f) + 4.0f * std::sin(t * 2.3f + s1);
  } else if (u < dive_at) {
    // The angels' lap of the carrier, 80 m out, from the side they came in on.
    const float e = (u - circle_at) / (dive_at - circle_at);
    const float a0 = std::atan2(-az, -ax);
    const float a = a0 + e * 6.2831853f * (s2 > 0.5f ? 1.0f : -1.0f);
    const float r = 80.0f * std::sin(std::min(e, 1.0f - e) * 3.14159265f + 0.0001f) + 0.0f;
    p[0] = hover[0] + std::cos(a) * r, p[2] = hover[2] + std::sin(a) * r;
    p[1] = hover[1] + 6.0f * std::sin(t * 1.7f + s1);
  } else {
    // The dive: faster and faster at its mark.
    const float e = (u - dive_at) / (1.0f - dive_at);
    const float ee = e * e;
    for (int i = 0; i < 3; ++i) p[i] = hover[i] + (to[i] - hover[i]) * ee;
  }
  for (int i = 0; i < 3; ++i) out[i] = p[i];
  (void)fwd;
}
// Its heading, from two near places on its path.
inline void MinionPose(uint8_t kind, const float from[3], const float to[3], uint8_t seed, float length, float t,
                       float out[3], float fwd[3]) {
  float f0[3] = {0, 0, 1};
  MinionAt(kind, from, to, seed, length, t, out, f0);
  if (kind == kGinger) {
    for (int i = 0; i < 3; ++i) fwd[i] = f0[i];
    return;
  }
  float q[3], dummy[3];
  MinionAt(kind, from, to, seed, length, std::min(t + 0.1f, length), q, dummy);
  float d[3] = {q[0] - out[0], q[1] - out[1], q[2] - out[2]};
  float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (l < 1e-3f) d[0] = to[0] - from[0], d[1] = 0, d[2] = to[2] - from[2], l = std::max(std::hypot(d[0], d[2]), 1e-3f);
  for (int i = 0; i < 3; ++i) fwd[i] = d[i] / l;
}
// Hit spheres (radius, m) by kind.
inline float MinionRadius(uint8_t kind) { return kind == kBat ? 3.2f : kind == kGinger ? 1.7f : 4.5f; }

// The state message (comms kind 18, the body after the kind byte; big endian), version 2 (the three stage fight; its
// first 46 bytes as version 1's, so the host's reads of the ending and the flags stand). The server writes the same
// bytes to boss_state.bin for gmhost.py, which sends them as they are. Under 1400 bytes at its fullest (28 projectiles,
// 20 minions, 4 waves, 24 events: 1364; the hits only in the room left, kMostBytes).
constexpr uint8_t kStateVersion = 2;
constexpr size_t kMaxProjectiles = 28, kMaxMinions = 20, kMaxWaves = 4, kMaxEvents = 24;
// (Appended to version 2 on 12 Dec 2026, after the events: the match's limit and the hits, 4 bytes each, the newest
// first. An older game reads none of it: Decode never looked past the events.)
constexpr size_t kMaxHits = 20, kMostBytes = 1380;
struct Projectile {
  uint16_t id = 0;
  uint8_t kind = kPresent, state = kFlying, target = 0;
  float age = 0, flight = 8, hp = 1;  // seconds since the throw, its flight, its health left (0 to 1)
  float from[3] = {}, to[3] = {};
  float since = 0;  // (shot down or landed: seconds since; the server's own)
};
inline float ApexOf(uint8_t kind) { return kind == kShard ? kShardApex : kArcApex; }
struct Minion {
  uint16_t id = 0;
  uint8_t kind = kBat, state = kMinLive, target = 0, seed = 0;
  float age = 0, length = 10, hp = 1;  // seconds along its path, the path's length, its health left (0 to 1)
  float from[3] = {}, to[3] = {};
  float since = 0;  // (the server's: seconds since it was downed or hit)
};
struct Wave {
  uint16_t id = 0;
  uint8_t target = 0, state = 0;  // state 0 charging, 1 rolling, 2 (unused since version 2), 3 hit
  bool weak = false;              // its charge was broken by fire: half its height and its damage
  float age = 0, length = 0;      // seconds in this state, its full time
};
// A player's hits (the hit marker, TekRantGaming 12 Dec 2026: "a visual indicator that shooting the tree is
// damaging it"): the server judges every shot (ShootRay), so it lists who hit what in the last second; each player's
// game finds its own line by its name's hash and shows a marker when its count moves.
enum HitKind : uint8_t {
  kHitBody = 0,      // the tree's trunk or branches
  kHitFace = 1,      // its face (double damage)
  kHitShielded = 2,  // the tree while it changes stage (hits do nothing)
  kHitThing = 3,     // a thrown thing or a minion
};
struct Hit {
  uint32_t who = 0;  // HitName of the shooter's name (22 bits)
  uint8_t count = 0, kind = kHitBody;  // its hits so far (wrapping), the last one's kind
};
// A name's hash for Hit::who: without a clan tag ("[TAG]Name" -> "Name"), FNV-1a, 22 bits (0 kept for none).
inline uint32_t HitName(const std::string& name) {
  size_t from = 0;
  if (!name.empty() && name[0] == '[')
    if (const size_t e = name.find(']'); e != std::string::npos) from = e + 1;
  uint32_t h = 2166136261u;
  for (size_t i = from; i < name.size(); ++i) h = (h ^ uint8_t(name[i])) * 16777619u;
  h &= 0x3FFFFF;
  return h ? h : 1;
}
struct Event {
  uint16_t id = 0;
  uint8_t type = 0, team = 0;  // team: the carrier it concerns + 1 (1 US, 2 Japan), 0 none (or as the type says)
  float pos[3] = {};
  float age = 0;  // (the server's: sent for 1.5 s)
};
struct State {
  uint8_t phase = kOff;
  uint16_t seq = 0;
  float phase_time = 0;
  uint8_t wrenches[2] = {};
  float boss_hp = 0, boss_max = 1;
  float carrier_hp[2] = {}, carrier_max[2] = {1, 1};
  uint8_t anim = kAnimHidden;
  float anim_time = 0;
  uint8_t target = 0;   // the carrier it faces (0 US, 1 Japan)
  uint8_t ending = 0;   // 0 none, 1 saved (draw), 2 the US won (Japan's carrier sank), 3 Japan won, 4 the tree won
                        // (the time ran out: both teams lose)
  // 1 stage 3 (the music's rage), 2 frozen tickets (phase 2), 4 team 1 is on the Japanese carrier, 8 hardened (a
  // stage's change: hits do nothing), 16 and 32 unused since 10 Dec 2026 (a carrier held over its floor: the floor is
  // unseen now, not shown), 64 its bark cracked (a stage dragging: hits count for more)
  uint8_t flags = 0;
  float rise = 0;       // 0 under the sea, 1 risen
  // Version 2:
  uint8_t stage = 0;     // 1 to 3 in the fight
  float stage_time = 0;  // seconds in this stage (its change's included)
  float storm = 0;       // the hurricane's strength, 0 to 1
  float fight_time = 0;  // seconds since the roar
  float wet = 0;         // the tree's wetness from the sea, 0 to 1 (its drips)
  std::vector<Projectile> projectiles;
  std::vector<Minion> minions;
  std::vector<Wave> waves;
  std::vector<Event> events;
  // Appended (12 Dec 2026):
  float match_limit = kMatchLimit;  // phase 1's length, seconds (the countdown's)
  std::vector<Hit> hits;            // the newest first
};

// Big endian writer and reader.
struct Out {
  std::string b;
  void u8(uint32_t v) { b += char(v & 0xFF); }
  void u16(uint32_t v) { u8(v >> 8), u8(v); }
  void u32(uint32_t v) { u16(v >> 16), u16(v); }
  void f32(float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    u32(v);
  }
  void i16(float f) { u16(uint16_t(int16_t(std::clamp(std::lround(f), -32768L, 32767L)))); }
};
struct In {
  const uint8_t* p;
  size_t n, at = 0;
  bool ok = true;
  bool need(size_t k) { return ok = ok && at + k <= n; }
  uint32_t u8() { return need(1) ? p[at++] : 0; }
  uint32_t u16() { uint32_t h = u8(); return (h << 8) | u8(); }
  uint32_t u32() { uint32_t h = u16(); return (h << 16) | u16(); }
  float f32() {
    const uint32_t v = u32();
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  float i16() { return float(int16_t(uint16_t(u16()))); }
};

inline uint32_t Centi(float s) { return uint32_t(std::clamp(std::lround(s * 100.0f), 0L, 65535L)); }
inline uint32_t Unit8(float v) { return uint32_t(std::clamp(std::lround(v * 255.0f), 0L, 255L)); }

inline std::string Encode(const State& s) {
  Out o;
  o.u8(kStateVersion), o.u8(s.phase), o.u16(s.seq), o.f32(s.phase_time);
  o.u8(s.wrenches[0]), o.u8(s.wrenches[1]);
  o.f32(s.boss_hp), o.f32(s.boss_max);
  for (int i = 0; i < 2; ++i) o.f32(s.carrier_hp[i]), o.f32(s.carrier_max[i]);
  o.u8(s.anim), o.f32(s.anim_time), o.u8(s.target), o.u8(s.ending), o.u8(s.flags), o.f32(s.rise);
  o.u8(s.stage), o.f32(s.stage_time), o.f32(s.storm), o.f32(s.fight_time), o.u8(Unit8(s.wet));
  const size_t np = std::min(s.projectiles.size(), kMaxProjectiles);
  o.u8(uint32_t(np));
  for (size_t i = 0; i < np; ++i) {
    const Projectile& p = s.projectiles[i];
    o.u16(p.id), o.u8(p.kind | (p.target << 4)), o.u8(p.state), o.u16(Centi(p.age)), o.u16(Centi(p.flight)),
        o.u8(Unit8(p.hp));
    for (float v : p.from) o.i16(v);
    for (float v : p.to) o.i16(v);
  }
  const size_t nm = std::min(s.minions.size(), kMaxMinions);
  o.u8(uint32_t(nm));
  for (size_t i = 0; i < nm; ++i) {
    const Minion& m = s.minions[i];
    o.u16(m.id), o.u8(m.kind | (m.target << 4)), o.u8(m.state), o.u8(m.seed), o.u16(Centi(m.age)),
        o.u16(Centi(m.length)), o.u8(Unit8(m.hp));
    for (float v : m.from) o.i16(v);
    for (float v : m.to) o.i16(v);
  }
  const size_t nw = std::min(s.waves.size(), kMaxWaves);
  o.u8(uint32_t(nw));
  for (size_t i = 0; i < nw; ++i) {
    const Wave& w = s.waves[i];
    o.u16(w.id), o.u8(w.target), o.u8(w.state | (w.weak ? 0x80 : 0)), o.u16(Centi(w.age)), o.u16(Centi(w.length));
  }
  const size_t ne = std::min(s.events.size(), kMaxEvents);
  o.u8(uint32_t(ne));
  // (The newest first: when there are more than fit, the oldest wait out their 1.5 s unsent.)
  for (size_t k = 0; k < ne; ++k) {
    const Event& e = s.events[s.events.size() - 1 - k];
    o.u16(e.id), o.u8(e.type), o.u8(e.team);
    for (float v : e.pos) o.i16(v);
  }
  o.u16(uint32_t(std::clamp(std::lround(s.match_limit), 0L, 65535L)));
  // (As many as fit under 1400 bytes: all the lists at their fullest at once leave room for none.)
  const size_t room = o.b.size() + 1 < kMostBytes ? (kMostBytes - o.b.size() - 1) / 4 : 0;
  const size_t nh = std::min({s.hits.size(), kMaxHits, room});
  o.u8(uint32_t(nh));
  for (size_t k = 0; k < nh; ++k) {
    const Hit& h = s.hits[k];
    o.u8(((h.who >> 16) & 0x3F) | (uint32_t(h.kind & 3) << 6)), o.u16(h.who & 0xFFFF), o.u8(h.count);
  }
  return o.b;
}
inline bool Decode(const uint8_t* p, size_t n, State* s) {
  In r{p, n};
  if (r.u8() != kStateVersion) return false;
  s->phase = uint8_t(r.u8()), s->seq = uint16_t(r.u16()), s->phase_time = r.f32();
  s->wrenches[0] = uint8_t(r.u8()), s->wrenches[1] = uint8_t(r.u8());
  s->boss_hp = r.f32(), s->boss_max = r.f32();
  for (int i = 0; i < 2; ++i) s->carrier_hp[i] = r.f32(), s->carrier_max[i] = r.f32();
  s->anim = uint8_t(r.u8()), s->anim_time = r.f32(), s->target = uint8_t(r.u8()), s->ending = uint8_t(r.u8());
  s->flags = uint8_t(r.u8()), s->rise = r.f32();
  s->stage = uint8_t(r.u8()), s->stage_time = r.f32(), s->storm = r.f32(), s->fight_time = r.f32();
  s->wet = float(r.u8()) / 255.0f;
  s->projectiles.resize(r.u8());
  for (Projectile& q : s->projectiles) {
    q.id = uint16_t(r.u16());
    const uint32_t kt = r.u8();
    q.kind = uint8_t(kt & 15), q.target = uint8_t((kt >> 4) & 1), q.state = uint8_t(r.u8());
    q.age = float(r.u16()) / 100.0f, q.flight = float(r.u16()) / 100.0f, q.hp = float(r.u8()) / 255.0f;
    for (float& v : q.from) v = r.i16();
    for (float& v : q.to) v = r.i16();
  }
  s->minions.resize(r.u8());
  for (Minion& m : s->minions) {
    m.id = uint16_t(r.u16());
    const uint32_t kt = r.u8();
    m.kind = uint8_t(kt & 15), m.target = uint8_t((kt >> 4) & 1), m.state = uint8_t(r.u8()), m.seed = uint8_t(r.u8());
    m.age = float(r.u16()) / 100.0f, m.length = float(r.u16()) / 100.0f, m.hp = float(r.u8()) / 255.0f;
    for (float& v : m.from) v = r.i16();
    for (float& v : m.to) v = r.i16();
  }
  s->waves.resize(r.u8());
  for (Wave& w : s->waves) {
    w.id = uint16_t(r.u16()), w.target = uint8_t(r.u8() & 1);
    const uint32_t st = r.u8();
    w.state = uint8_t(st & 0x7F), w.weak = (st & 0x80) != 0;
    w.age = float(r.u16()) / 100.0f, w.length = float(r.u16()) / 100.0f;
  }
  s->events.resize(r.u8());
  for (Event& e : s->events) {
    e.id = uint16_t(r.u16()), e.type = uint8_t(r.u8()), e.team = uint8_t(r.u8());
    for (float& v : e.pos) v = r.i16();
  }
  s->match_limit = kMatchLimit, s->hits.clear();
  if (r.ok && r.at + 3 <= n) {  // (a server from before 12 Dec 2026 sends none of it)
    s->match_limit = float(r.u16());
    s->hits.resize(r.u8());
    for (Hit& h : s->hits) {
      const uint32_t top = r.u8();
      h.kind = uint8_t(top >> 6), h.who = ((top & 0x3F) << 16) | r.u16(), h.count = uint8_t(r.u8());
    }
  }
  return r.ok && std::isfinite(s->boss_hp) && std::isfinite(s->phase_time) && std::isfinite(s->storm);
}

// A wave's front: it rolls from the tree to its carrier in `length` seconds; its place along that line at `u` (0 the
// tree's foot, 1 the carrier's middle).
inline void WaveFront(int target, float u, float out[3]) {
  const Carrier& k = kCarriers[target];
  for (int i = 0; i < 3; i += 2) out[i] = kBossAt[i] + (k.origin[i] - kBossAt[i]) * std::clamp(u, 0.0f, 1.0f);
  out[1] = kSeaLevel;
}

}  // namespace bf1943::xmas_boss
