// Present Run, the Christmas event's third mode (docs/CHRISTMAS-PRESENTS.md): its shared facts for the dedicated server
// (xmas_presents.cpp) and players' games (xmas_presents_client.cpp). Iwo Jima's present sites (measured by
// tools/xmas_presents/layout.py from the player's own Iwo Jima ground and objects), the schedule, the sleigh's run and
// the state message (comms kind 20). Plain arithmetic, no game memory.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "xmas_boss_shared.h"  // Out, In (the big endian writer and reader)

namespace bf1943::xmas_presents {

constexpr float kPi = 3.14159265f;

#include "xmas_presents_sites.inc"  // kSiteCount, kSites (x, y, z), kMiddle (the golden present's sites)

// ---- the rules (TekRantGaming's rulings of 13 Dec 2026: one present at a time, +1 a carrier killed, nothing for a
// plain kill, 20 minutes; vehicles have no rules of their own)
constexpr float kMatchSeconds = 1200.0f;
constexpr int kPresentsOut = 24;         // presents lying on the island at once (the event server's "presents")
constexpr int kCarryMax = 1;             // presents a player carries at once ("carry_max", 1 to 3)
constexpr int kPointsPresent = 1, kPointsGolden = 5, kPointsIntercept = 1, kPointsKill = 0;
constexpr float kPickReach = 2.2f;       // metres (level) from a present to pick it up; 2.5 m up or down
constexpr float kTreeReach = 10.0f;      // a tree's circle (level), 12 m up or down
constexpr float kRespawn = 15.0f;        // a present taken: another at another site this long after
constexpr float kDropKeep = 30.0f;       // a dropped present lies this long, then goes back to the sites
constexpr int kCoalEvery = 10;           // one present in this many is Krampus's coal
constexpr float kDoubleFinal = 120.0f;   // the final 2 minutes: every delivery counts double (not scaled)
constexpr float kSleighAt[2] = {420.0f, 840.0f};  // 7:00 and 14:00 of a 20 minute match (scaled with its length)
constexpr float kSleighWarn = 10.0f;     // "the sleigh is coming" this long before (not scaled)
constexpr float kSleighSeconds = 40.0f;  // its crossing; it drops the golden present half way
constexpr float kSleighReach = 700.0f;   // from the drop to each end of its way (level metres)
constexpr float kSleighHeight = 110.0f;  // over the drop site
constexpr float kChuteFall = 7.0f;       // m/s, the golden present under its parachute
constexpr float kCarrierSeen = 150.0f;   // a carrier's marker within this (everybody)
constexpr float kDroppedSeen = 100.0f;   // a dropped present's marker within this

enum Phase : uint8_t { kOff = 0, kMatch = 1, kOver = 2 };
enum PresentState : uint8_t {
  kLying = 0,    // at its site (state's pos)
  kDropped = 1,  // where a carrier fell (glowing, bobbing; `age` counts to kDropKeep)
  kFalling = 2,  // the golden present under its parachute (`age` since the drop; pos: where it was dropped)
};
enum SleighState : uint8_t { kSleighNone = 0, kSleighComing = 1, kSleighFlying = 2, kSleighGone = 3 };
enum EventType : uint8_t {
  kEvStart = 1,
  kEvPickup = 2,       // team, the picker's name
  kEvDeliver = 3,      // scored: team, points, name
  kEvGoldenDeliver = 4,  // scored: team, points, name
  kEvSteal = 5,        // team (the thief's), name
  kEvRecover = 6,      // team, name
  kEvIntercept = 7,    // scored: team (the killer's), points, name
  kEvCoal = 8,         // team, name (the one who found it)
  kEvDrop = 9,         // team (the carrier's), name (the carrier's)
  kEvReturned = 10,    // a dropped present went back
  kEvSleighComing = 11,
  kEvSleighDrop = 12,  // the golden present falls (pos)
  kEvGoldenLanded = 13,
  kEvGoldenPickup = 14,  // team, name
  kEvDouble = 15,      // the final 2 minutes begin
  kEvEnd = 16,
  kEvKill = 17,        // scored: an enemy killed (only with kill_points > 0)
  kEvHoHo = 18,
};
enum Result : uint8_t { kResultNone = 0, kResultTeam1 = 1, kResultTeam2 = 2, kResultDraw = 3 };

// ---- the state message (comms kind 20, the body after the kind byte; big endian), version 2. The server writes the
// same bytes to presents_state.bin for gmhost.py (server/xmas_presents.py), which sends them as they are. Places in
// decimetres (i16), a tree's and a present's height in centimetres (Dg), whole snapshots each time.
constexpr uint8_t kStateVersion = 2;  // 2: the trees' ground round their feet, heights in cm (polish pass, 14 Dec 2026)
struct Tree {
  float pos[3] = {};
  uint8_t owner = 0;  // the game's team holding its flag now (0 nobody)
  uint8_t home = 0;   // a team's home tree (its base: always takes that team's presents), else 0
  uint16_t pile = 0;  // presents delivered here (drawn under it in its holder's colour)
  // The level's ground round its foot, for its pile (kPileRadius: 8 ways at two radii), against pos[1], 2 cm a step: the
  // server's rays (polish pass, 14 Dec 2026: a pile on a slope hung in the air on its low side).
  int8_t ground[16] = {};
};
// Where a tree's ground samples lie: way i (of 8) at kPileRadius[j], sample j * 8 + i; way 0 along +x, then toward +z.
constexpr float kPileRadius[2] = {1.1f, 2.6f};  // (the renderer's kPile takes the same)
constexpr float kPileGroundStep = 0.02f;
struct Present {
  uint16_t id = 0;
  uint8_t state = kLying, golden = 0, colour = 0;
  float pos[3] = {};
  float age = 0;  // dropped: seconds lying; falling: seconds since the drop
};
struct Carrier {
  float pos[3] = {}, vel[2] = {};  // where, and its level speed (m/s: the players' games carry it on between messages)
  float yaw = 0;
  uint8_t team = 0, count = 0, golden = 0;
  std::string name;
};
struct Sleigh {
  uint8_t state = kSleighNone, run = 0;
  float t = 0;          // seconds into its crossing (coming: negative, until it starts)
  float drop[3] = {};   // where the golden present falls (its site)
  float dir = 0;        // its way across (radians: toward (sin, cos) in x, z)
};
struct Event {
  uint16_t id = 0;
  uint8_t type = 0, team = 0, points = 0;
  float pos[3] = {};
  std::string name;  // (at most 24 bytes)
  float age = 0;     // (the server's: sent for 1.5 s)
};
struct State {
  uint8_t phase = kOff;
  uint16_t seq = 0;
  float clock = 0, length = kMatchSeconds;
  uint16_t points[2] = {};  // the game's team 1, team 2
  uint8_t result = kResultNone;
  uint8_t flags = 0;  // 1 double presents (the final 2 minutes); 2 team 1 is Japan's; 4 trees nobody holds take presents
  std::vector<Tree> trees;
  std::vector<Present> presents;
  std::vector<Carrier> carriers;
  Sleigh sleigh;
  std::vector<Event> events;
};

inline void Dm(xmas_boss::Out& o, const float p[3]) {
  for (int i = 0; i < 3; ++i) o.i16(p[i] * 10.0f);
}
inline void Dm(xmas_boss::In& r, float p[3]) {
  for (int i = 0; i < 3; ++i) p[i] = r.i16() * 0.1f;
}
// A place on the ground (a present, a tree): its height in centimetres rounded down, so it never stands over the ground
// the server found (decimetres rounded to the nearest held a present up to 5 cm in the air; polish pass, 14 Dec 2026).
inline void Dg(xmas_boss::Out& o, const float p[3]) {
  o.i16(p[0] * 10.0f), o.u16(uint16_t(int16_t(std::clamp(std::floor(p[1] * 100.0f), -32768.0f, 32767.0f)))), o.i16(p[2] * 10.0f);
}
inline void Dg(xmas_boss::In& r, float p[3]) { p[0] = r.i16() * 0.1f, p[1] = r.i16() * 0.01f, p[2] = r.i16() * 0.1f; }
// A name cut to 24 bytes on a character's edge (a cut through a UTF-8 character drew a broken last glyph).
inline std::string Cut24(const std::string& name) {
  size_t len = std::min<size_t>(name.size(), 24);
  while (len > 0 && len < name.size() && (uint8_t(name[len]) & 0xC0) == 0x80) --len;
  return name.substr(0, len);
}
inline void Name(xmas_boss::Out& o, const std::string& name) {
  const std::string n = Cut24(name);
  o.u8(uint32_t(n.size()));
  o.b += n;
}
inline bool Name(xmas_boss::In& r, const uint8_t* p, std::string& name) {
  const uint32_t len = r.u8();
  if (!r.need(len)) return false;
  name.assign(reinterpret_cast<const char*>(p + r.at), len);
  r.at += len;
  return true;
}

// The message kept under kMostBytes, as the boss's (players' games read 2048 bytes a datagram; past about 1470 it is
// split by IP): the presents whole, then as many carriers and events as fit (polish pass: a full Iwo Jima with 30
// carriers and a busy feed came to 2 to 5 KB).
constexpr size_t kMostBytes = 1380;
inline std::string Encode(const State& s) {
  xmas_boss::Out o;
  o.u8(kStateVersion), o.u8(s.phase), o.u16(s.seq), o.f32(s.clock), o.f32(s.length);
  o.u16(s.points[0]), o.u16(s.points[1]), o.u8(s.result), o.u8(s.flags);
  const size_t nt = std::min<size_t>(s.trees.size(), 12);
  o.u8(uint32_t(nt));
  for (size_t i = 0; i < nt; ++i) {
    const Tree& t = s.trees[i];
    Dg(o, t.pos), o.u8(t.owner), o.u8(t.home), o.u16(t.pile);
    for (int8_t g : t.ground) o.u8(uint8_t(g));
  }
  // (13 bytes a present, as many as leave room for the sleigh's 16 and the carriers' and events' counts.)
  const size_t room = kMostBytes > o.b.size() + 20 ? (kMostBytes - o.b.size() - 20) / 13 : 0;
  const size_t np = std::min<size_t>({s.presents.size(), size_t(96), room});
  o.u8(uint32_t(np));
  for (size_t i = 0; i < np; ++i) {
    const Present& p = s.presents[i];
    o.u16(p.id), o.u8(p.state), o.u8(p.golden), o.u8(p.colour), Dg(o, p.pos), o.u16(xmas_boss::Centi(p.age));
  }
  // (Room after the presents for the carriers, the sleigh's 15 bytes and the events' count.)
  size_t nc = 0;
  for (size_t used = o.b.size() + 1 + 16; nc < std::min<size_t>(s.carriers.size(), 64); ++nc) {
    const size_t one = 16 + Cut24(s.carriers[nc].name).size();
    if (used + one > kMostBytes) break;
    used += one;
  }
  o.u8(uint32_t(nc));
  for (size_t i = 0; i < nc; ++i) {
    const Carrier& c = s.carriers[i];
    Dm(o, c.pos), o.i16(c.vel[0] * 10.0f), o.i16(c.vel[1] * 10.0f), o.i16(c.yaw * 1000.0f);
    o.u8(c.team), o.u8(c.count), o.u8(c.golden), Name(o, c.name);
  }
  const Sleigh& g = s.sleigh;
  o.u8(g.state), o.u8(g.run), o.f32(g.t), Dm(o, g.drop), o.i16(g.dir * 1000.0f);
  size_t ne = 0;
  for (size_t used = o.b.size() + 1; ne < std::min<size_t>(s.events.size(), 32); ++ne) {
    const size_t one = 12 + Cut24(s.events[ne].name).size();
    if (used + one > kMostBytes) break;
    used += one;
  }
  o.u8(uint32_t(ne));
  for (size_t i = 0; i < ne; ++i) {
    const Event& e = s.events[i];
    o.u16(e.id), o.u8(e.type), o.u8(e.team), o.u8(e.points);
    for (float v : e.pos) o.i16(v);
    Name(o, e.name);
  }
  return o.b;
}

inline bool Decode(const uint8_t* p, size_t n, State* s) {
  xmas_boss::In r{p, n};
  if (r.u8() != kStateVersion) return false;
  s->phase = uint8_t(r.u8()), s->seq = uint16_t(r.u16()), s->clock = r.f32(), s->length = r.f32();
  s->points[0] = uint16_t(r.u16()), s->points[1] = uint16_t(r.u16()), s->result = uint8_t(r.u8()), s->flags = uint8_t(r.u8());
  s->trees.resize(r.u8());
  for (Tree& t : s->trees) {
    Dg(r, t.pos), t.owner = uint8_t(r.u8()), t.home = uint8_t(r.u8()), t.pile = uint16_t(r.u16());
    for (int8_t& g : t.ground) g = int8_t(uint8_t(r.u8()));
  }
  s->presents.resize(r.u8());
  for (Present& q : s->presents) {
    q.id = uint16_t(r.u16()), q.state = uint8_t(r.u8()), q.golden = uint8_t(r.u8()), q.colour = uint8_t(r.u8());
    Dg(r, q.pos), q.age = float(r.u16()) / 100.0f;
  }
  s->carriers.resize(r.u8());
  for (Carrier& c : s->carriers) {
    Dm(r, c.pos), c.vel[0] = r.i16() * 0.1f, c.vel[1] = r.i16() * 0.1f, c.yaw = r.i16() * 0.001f;
    c.team = uint8_t(r.u8()), c.count = uint8_t(r.u8()), c.golden = uint8_t(r.u8());
    if (!Name(r, p, c.name)) return false;
  }
  Sleigh& g = s->sleigh;
  g.state = uint8_t(r.u8()), g.run = uint8_t(r.u8()), g.t = r.f32(), Dm(r, g.drop), g.dir = r.i16() * 0.001f;
  s->events.resize(r.u8());
  for (Event& e : s->events) {
    e.id = uint16_t(r.u16()), e.type = uint8_t(r.u8()), e.team = uint8_t(r.u8()), e.points = uint8_t(r.u8());
    for (float& v : e.pos) v = r.i16();
    if (!Name(r, p, e.name)) return false;
  }
  return r.ok && std::isfinite(s->clock) && std::isfinite(s->length) && std::isfinite(g.t);
}

// The sleigh `t` seconds into its crossing: its place and the way it flies (unit). It comes in low over the sea at
// one end, passes kSleighHeight over the drop site half way, and climbs out at the other.
inline void SleighAt(const Sleigh& g, float t, float pos[3], float fwd[3]) {
  const float u = t / kSleighSeconds - 0.5f;  // -0.5 .. 0.5
  const float dx = std::sin(g.dir), dz = std::cos(g.dir);
  pos[0] = g.drop[0] + dx * (2.0f * kSleighReach * u);
  pos[1] = g.drop[1] + kSleighHeight + 30.0f * u * u * 4.0f;
  pos[2] = g.drop[2] + dz * (2.0f * kSleighReach * u);
  const float climb = 30.0f * 8.0f * u / (2.0f * kSleighReach);
  const float l = std::sqrt(1.0f + climb * climb);
  fwd[0] = dx / l, fwd[1] = climb / l, fwd[2] = dz / l;
}

// The golden present under its parachute `age` seconds after the drop (from the sleigh's height to its site).
inline float GoldenHeight(const Present& p, float age) {
  return std::max(p.pos[1], p.pos[1] + kSleighHeight - 4.0f - kChuteFall * age);
}

inline float Level(const float a[3], const float b[3]) { return std::hypot(a[0] - b[0], a[2] - b[2]); }

}  // namespace bf1943::xmas_presents
