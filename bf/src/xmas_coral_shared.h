// Santa's Air Raid, the Christmas event's second mode (docs/CHRISTMAS-CORAL.md): its shared facts for the dedicated
// server (xmas_coral.cpp) and players' games (xmas_coral_client.cpp). Coral Sea's layout (measured by
// tools/xmas_coral/layout.py from the player's own Coral Sea ground and objects), the crackers' loops and Santa's runs
// (both sides work out the same places from the same clocks), the schedule, and the state message (comms kind 19).
// Plain arithmetic, no game memory.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "xmas_boss_shared.h"  // Out, In (the big endian writer and reader)

namespace bf1943::xmas_coral {

constexpr float kPi = 3.14159265f;
constexpr float kSea = 61.5f;  // Coral Sea's water

// The teams' carriers (Coral Sea's level: two US carriers in the north west, two Japanese ones in the south east,
// nearly a point reflection of each other through the map's middle). The level is known by spawn points near them.
constexpr float kUsCarriers[2][3] = {{-664.6f, 59.4f, 833.7f}, {-564.1f, 59.4f, 833.7f}};
constexpr float kJpCarriers[2][3] = {{552.3f, 60.9f, -833.7f}, {657.7f, 60.9f, -854.1f}};
constexpr float kUsBase[2] = {-614.3f, 833.7f}, kJpBase[2] = {605.0f, -843.9f};

// ---- the gifts: 9 clusters of 5 (the middle one over the centre island; each other one's twin at (-x, -z))
constexpr int kGiftCount = 45;
constexpr float kGifts[kGiftCount][3] = {
    {0, 251.5f, 0}, {34, 265.5f, 10}, {-18, 239.5f, 32}, {-30, 273.5f, -20}, {14, 231.5f, -36},
    {-260, 211.5f, 260}, {-226, 225.5f, 270}, {-278, 199.5f, 292}, {-290, 233.5f, 240}, {-246, 191.5f, 224},
    {260, 211.5f, -260}, {294, 225.5f, -250}, {242, 199.5f, -228}, {230, 233.5f, -280}, {274, 191.5f, -296},
    {-520, 181.5f, -90}, {-486, 195.5f, -80}, {-538, 169.5f, -58}, {-550, 203.5f, -110}, {-506, 161.5f, -126},
    {520, 181.5f, 90}, {554, 195.5f, 100}, {502, 169.5f, 122}, {490, 203.5f, 70}, {534, 161.5f, 54},
    {160, 271.5f, 470}, {194, 285.5f, 480}, {142, 259.5f, 502}, {130, 293.5f, 450}, {174, 251.5f, 434},
    {-160, 271.5f, -470}, {-126, 285.5f, -460}, {-178, 259.5f, -438}, {-190, 293.5f, -490}, {-146, 251.5f, -506},
    {-720, 171.5f, 420}, {-686, 185.5f, 430}, {-738, 159.5f, 452}, {-750, 193.5f, 400}, {-706, 151.5f, 384},
    {720, 171.5f, -420}, {754, 185.5f, -410}, {702, 159.5f, -388}, {690, 193.5f, -440}, {734, 151.5f, -456},
};
// A gift's bob over its place (the balloons drift): the same sum both sides (the server's hit sphere is big enough).
inline void GiftAt(int i, double t, float out[3]) {
  const float ph = float(i) * 1.7f;
  out[0] = kGifts[i][0] + 1.2f * float(std::sin(t * 0.31 + ph));
  out[1] = kGifts[i][1] + 1.6f * float(std::sin(t * 0.73 + ph));
  out[2] = kGifts[i][2] + 1.2f * float(std::cos(t * 0.27 + ph));
}

// ---- the crackers' loops: an ellipse about (cx, cz), radii rx and rz turned by `turn`, at `y` with a swell of `rise`
// twice a lap; `period` seconds a lap (27 to 32 m/s). Each loop off the middle has its twin at (-x, -z); a twin's
// cracker goes half a lap ahead, so the two are always each other's reflection.
struct Loop {
  float cx, cz, rx, rz, turn, y, rise, period;
};
constexpr int kCrackerCount = 7;
constexpr Loop kLoops[kCrackerCount] = {
    {0, 0, 230, 170, 0.349f, 211.5f, 20, 42.5f},
    {-390, 300, 180, 120, -0.611f, 291.5f, 25, 34.9f},
    {390, -300, 180, 120, -0.611f, 291.5f, 25, 34.9f},
    {430, 430, 170, 130, 0.873f, 281.5f, 20, 30.1f},
    {-430, -430, 170, 130, 0.873f, 281.5f, 20, 30.1f},
    {-120, 620, 150, 110, 0.0f, 246.5f, 30, 32.0f},
    {120, -620, 150, 110, 0.0f, 246.5f, 30, 32.0f},
};
inline void LoopPoint(int i, float a, float out[3]) {
  const Loop& l = kLoops[i];
  const float lx = l.rx * std::cos(a), lz = l.rz * std::sin(a), c = std::cos(l.turn), s = std::sin(l.turn);
  out[0] = l.cx + lx * c - lz * s;
  out[1] = l.y + l.rise * std::sin(2.0f * a);
  out[2] = l.cz + lx * s + lz * c;
}
// Cracker i `t` seconds into its lap: its place and the way it flies (unit).
inline void CrackerAt(int i, double t, float pos[3], float fwd[3]) {
  const double lap = std::fmod(std::max(0.0, t), double(kLoops[i].period)) / kLoops[i].period;
  const float a = float(lap * 2.0 * kPi) + ((i == 2 || i == 4 || i == 6) ? kPi : 0.0f);
  float ahead[3];
  LoopPoint(i, a, pos);
  LoopPoint(i, a + 0.01f, ahead);
  float d[3] = {ahead[0] - pos[0], ahead[1] - pos[1], ahead[2] - pos[2]};
  const float l = std::max(1e-4f, std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]));
  for (int k = 0; k < 3; ++k) fwd[k] = d[k] / l;
}

// ---- Santa's runs: 90 s from one corner to the other across the teams' line (south west to north east, then the
// mirror back), swaying 190 m either side of his way and swelling 25 m about 215 m over the sea. The middle of each
// run is the map's middle, as far from each team's carriers (1036 and 1038 m).
constexpr float kSantaSeconds = 90.0f;
constexpr float kSantaFrom[2][2] = {{-960, -960}, {960, 960}};
constexpr float kSantaSway = 190.0f, kSantaHeight = 61.5f + 215.0f, kSantaSwell = 25.0f;
inline void SantaPoint(int run, float u, float out[3]) {
  const float fx = kSantaFrom[run & 1][0], fz = kSantaFrom[run & 1][1];
  const float dx = -2.0f * fx, dz = -2.0f * fz, l = std::sqrt(dx * dx + dz * dz);
  const float sx = -dz / l, sz = dx / l;
  const float s = kSantaSway * std::sin(2.0f * kPi * u);
  out[0] = fx + dx * u + sx * s;
  out[1] = kSantaHeight + kSantaSwell * std::sin(4.0f * kPi * u);
  out[2] = fz + dz * u + sz * s;
}
inline void SantaAt(int run, double t, float pos[3], float fwd[3]) {
  // A little before and after the run's ends he is off the map's edge (he flies in, and out).
  const float u = float(t / kSantaSeconds);
  float ahead[3];
  SantaPoint(run, u, pos);
  SantaPoint(run, u + 0.002f, ahead);
  float d[3] = {ahead[0] - pos[0], ahead[1] - pos[1], ahead[2] - pos[2]};
  const float l = std::max(1e-4f, std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]));
  for (int k = 0; k < 3; ++k) fwd[k] = d[k] / l;
}
// His team of reindeer ahead of the sleigh: the hit spheres along his way (the sleigh, then the four pairs).
constexpr float kSantaBalls[5][2] = {{0, 7.0f}, {9, 4.5f}, {15, 4.5f}, {21, 4.5f}, {27, 4.5f}};  // (ahead m, radius)

// ---- Krampus's coal depots' sites (island ground, 2.5 m clear of the trees, 10 m of the level's objects); three
// stand at a time. (US / Japan: the distances from each team's carriers.)
constexpr int kSiteCount = 10;
constexpr float kDepotSites[kSiteCount][3] = {
    {-640, 127.5f, -208},  // US 1042 m, Japan 1398 m
    {-376, 85.9f, -244},   // US 1104 m, Japan 1150 m
    {-328, 63.6f, 56},     // US 829 m, Japan 1296 m
    {-172, 78.7f, -388},   // US 1299 m, Japan 901 m
    {20, 69.6f, -76},      // US 1109 m, Japan 965 m
    {92, 65.3f, -400},     // US 1422 m, Japan 678 m
    {92, 65.2f, 692},      // US 720 m, Japan 1619 m
    {380, 85.9f, -100},    // US 1364 m, Japan 777 m
    {392, 98.0f, -220},    // US 1457 m, Japan 659 m
    {392, 66.1f, 260},     // US 1158 m, Japan 1124 m
};
constexpr int kDepotsStanding = 3;
constexpr float kDepotRadius = 9.0f;  // its hit sphere, its middle 3 m over the ground
constexpr float kBeamHeight = 120.0f;

// ---- the schedule, in seconds of a 20 minute match (a match of another length scales every time by its length).
constexpr float kMatchSeconds = 1200.0f;
constexpr float kSantaRuns[2] = {300.0f, 750.0f};
constexpr float kSantaWarn = 10.0f;  // "Santa is coming" this long before (not scaled)
constexpr float kSnowFrom = 600.0f, kSnowTo = 900.0f, kSnowFade = 40.0f;
constexpr float kFinalMinute = 60.0f;  // (seconds before the end; not scaled)
constexpr float kRespawn = 10.0f;      // gifts, crackers, depots (not scaled)

// How much snow falls `clock` seconds into a match of `length` seconds (0 to 1), and the lying cover (0 to 0.75):
// the fall fades in over its first 40 s and out over its last 40; the cover builds while it falls, and stays.
inline float SnowFall(float clock, float length) {
  const float k = length / kMatchSeconds, a = kSnowFrom * k, b = kSnowTo * k, f = std::min(kSnowFade * k, 0.25f * (b - a));
  if (clock <= a || clock >= b) return 0.0f;
  return std::clamp(std::min((clock - a) / f, (b - clock) / f), 0.0f, 1.0f);
}
inline float SnowCover(float clock, float length) {
  const float k = length / kMatchSeconds, a = kSnowFrom * k, b = kSnowTo * k;
  return 0.75f * std::clamp((clock - a) / std::max(1.0f, 0.55f * (b - a)), 0.0f, 1.0f);
}

// ---- points
constexpr int kPointsGift = 1, kPointsCracker = 5, kPointsDepot = 20, kPointsSanta = 50, kPointsGolden = 3;
constexpr int kPointsKill = 2;  // an enemy player killed (the event server's "kill_points" may change it, 0 to 20)
constexpr int kGoldenCount = 5;
constexpr float kGoldenFall = 4.5f;  // m/s under its parachute

enum Phase : uint8_t { kOff = 0, kMatch = 1, kOver = 2 };
enum SantaState : uint8_t { kSantaNone = 0, kSantaComing = 1, kSantaFlying = 2, kSantaDown = 3, kSantaAway = 4 };
enum DepotState : uint8_t { kDepotComing = 0, kDepotStanding = 1, kDepotWrecked = 2 };
enum EventType : uint8_t {
  kEvGift = 1, kEvCracker = 2, kEvDepot = 3, kEvSanta = 4, kEvGolden = 5,  // scored: team, points, the scorer's name
  kEvSantaComing = 6, kEvSantaSpotted = 7, kEvSantaAway = 8, kEvSack = 9, kEvHoHo = 10,
  kEvDepotNext = 11, kEvDepotUp = 12, kEvSnow = 13, kEvSnowEnd = 14, kEvFinalMinute = 15, kEvEnd = 16,
  kEvBomb = 17,  // a bomb landed by a depot (its place)
  kEvStart = 18,
  kEvKill = 19,  // scored: an enemy player killed (team, points, the killer's name)
};
enum Result : uint8_t { kResultNone = 0, kResultTeam1 = 1, kResultTeam2 = 2, kResultDraw = 3 };

// ---- the state message (comms kind 19, the body after the kind byte; big endian), version 1. The server writes the
// same bytes to coral_state.bin for gmhost.py (server/xmas_coral.py), which sends them as they are.
constexpr uint8_t kStateVersion = 1;
struct Cracker {
  uint8_t state = 0;  // 0 flying, 1 gone (respawning)
  float t = 0;        // seconds into its lap (flying), or since it was destroyed
  float hp = 1;       // 0 to 1
};
struct Santa {
  uint8_t state = kSantaNone, run = 0, sack = 0;  // sack: 1 once his golden gifts have spilled
  float t = 0;        // seconds into the run (coming: until it starts, negative), or in the state
  float hp = 0, max = 1;
  float pos[3] = {};  // where he is (shot down: where he fell from)
};
struct Golden {
  uint16_t id = 0;
  uint8_t state = 0;  // 0 falling, 1 shot
  float age = 0;
  float from[3] = {};
};
struct Depot {
  uint8_t site = 0, state = kDepotComing;
  float t = 0;  // seconds in its state
  float hp = 1, max = 1;
};
struct Event {
  uint16_t id = 0;
  uint8_t type = 0, team = 0, points = 0;
  float pos[3] = {};
  std::string name;  // the scorer (at most 24 bytes)
  float age = 0;     // (the server's: sent for 1.5 s)
};
struct State {
  uint8_t phase = kOff;
  uint16_t seq = 0;
  float clock = 0, length = kMatchSeconds;  // seconds into the match, the match's length
  uint16_t points[2] = {};                  // the game's team 1, team 2 (which side each is: flags bit 2)
  uint8_t result = kResultNone;
  uint8_t flags = 0;  // 1 the final minute; 2 team 1 is Japan's (its spawn points by the Japanese carriers)
  uint8_t gifts[(kGiftCount + 7) / 8] = {};  // a bit a gift: 1 up
  Cracker crackers[kCrackerCount];
  Santa santa;
  std::vector<Golden> golden;
  std::vector<Depot> depots;
  std::vector<Event> events;
  bool GiftUp(int i) const { return (gifts[i >> 3] >> (i & 7)) & 1; }
  void SetGift(int i, bool up) {
    if (up) gifts[i >> 3] |= uint8_t(1u << (i & 7));
    else gifts[i >> 3] &= uint8_t(~(1u << (i & 7)));
  }
};

inline std::string Encode(const State& s) {
  xmas_boss::Out o;
  o.u8(kStateVersion), o.u8(s.phase), o.u16(s.seq), o.f32(s.clock), o.f32(s.length);
  o.u16(s.points[0]), o.u16(s.points[1]), o.u8(s.result), o.u8(s.flags);
  o.u8(kGiftCount);
  for (uint8_t b : s.gifts) o.u8(b);
  o.u8(kCrackerCount);
  for (const Cracker& c : s.crackers) o.u8(c.state), o.f32(c.t), o.u8(uint32_t(std::lround(std::clamp(c.hp, 0.0f, 1.0f) * 255)));
  const Santa& a = s.santa;
  o.u8(a.state), o.u8(a.run), o.u8(a.sack), o.f32(a.t), o.f32(a.hp), o.f32(a.max);
  for (float v : a.pos) o.i16(v);
  const size_t ng = std::min<size_t>(s.golden.size(), 16);
  o.u8(uint32_t(ng));
  for (size_t i = 0; i < ng; ++i) {
    const Golden& g = s.golden[i];
    o.u16(g.id), o.u8(g.state), o.f32(g.age);
    for (float v : g.from) o.i16(v);
  }
  const size_t nd = std::min<size_t>(s.depots.size(), 12);
  o.u8(uint32_t(nd));
  for (size_t i = 0; i < nd; ++i) {
    const Depot& d = s.depots[i];
    o.u8(d.site), o.u8(d.state), o.f32(d.t), o.f32(d.hp), o.f32(d.max);
  }
  // Names cut on a character's edge; the events as many as keep the message under 1380 bytes, as the boss's (polish
  // pass: 32 named events alone came to 1.2 KB).
  const auto cut = [](const std::string& name) {
    size_t len = std::min<size_t>(name.size(), 24);
    while (len > 0 && len < name.size() && (uint8_t(name[len]) & 0xC0) == 0x80) --len;
    return name.substr(0, len);
  };
  size_t ne = 0;
  for (size_t used = o.b.size() + 1; ne < std::min<size_t>(s.events.size(), 32); ++ne) {
    const size_t one = 12 + cut(s.events[ne].name).size();
    if (used + one > 1380) break;
    used += one;
  }
  o.u8(uint32_t(ne));
  for (size_t i = 0; i < ne; ++i) {
    const Event& e = s.events[i];
    o.u16(e.id), o.u8(e.type), o.u8(e.team), o.u8(e.points);
    for (float v : e.pos) o.i16(v);
    const std::string n = cut(e.name);
    o.u8(uint32_t(n.size()));
    o.b += n;
  }
  return o.b;
}

inline bool Decode(const uint8_t* p, size_t n, State* s) {
  xmas_boss::In r{p, n};
  if (r.u8() != kStateVersion) return false;
  s->phase = uint8_t(r.u8()), s->seq = uint16_t(r.u16()), s->clock = r.f32(), s->length = r.f32();
  s->points[0] = uint16_t(r.u16()), s->points[1] = uint16_t(r.u16()), s->result = uint8_t(r.u8()), s->flags = uint8_t(r.u8());
  if (r.u8() != kGiftCount) return false;
  for (uint8_t& b : s->gifts) b = uint8_t(r.u8());
  if (r.u8() != kCrackerCount) return false;
  for (Cracker& c : s->crackers) c.state = uint8_t(r.u8()), c.t = r.f32(), c.hp = float(r.u8()) / 255.0f;
  Santa& a = s->santa;
  a.state = uint8_t(r.u8()), a.run = uint8_t(r.u8()), a.sack = uint8_t(r.u8()), a.t = r.f32(), a.hp = r.f32(), a.max = r.f32();
  for (float& v : a.pos) v = r.i16();
  s->golden.resize(r.u8());
  for (Golden& g : s->golden) {
    g.id = uint16_t(r.u16()), g.state = uint8_t(r.u8()), g.age = r.f32();
    for (float& v : g.from) v = r.i16();
  }
  s->depots.resize(r.u8());
  for (Depot& d : s->depots) {
    d.site = uint8_t(r.u8()), d.state = uint8_t(r.u8()), d.t = r.f32(), d.hp = r.f32(), d.max = r.f32();
    if (d.site >= kSiteCount) return false;
  }
  s->events.resize(r.u8());
  for (Event& e : s->events) {
    e.id = uint16_t(r.u16()), e.type = uint8_t(r.u8()), e.team = uint8_t(r.u8()), e.points = uint8_t(r.u8());
    for (float& v : e.pos) v = r.i16();
    const uint32_t len = r.u8();
    if (!r.need(len)) return false;
    e.name.assign(reinterpret_cast<const char*>(p + r.at), len);
    r.at += len;
  }
  return r.ok && std::isfinite(s->clock) && std::isfinite(s->length) && std::isfinite(a.hp);
}

// A golden gift's place `age` seconds after its spill: down under its parachute, drifting in a slow circle.
inline void GoldenAt(const Golden& g, float age, float out[3]) {
  const float ph = float(g.id) * 1.3f;
  out[0] = g.from[0] + 9.0f * std::sin(age * 0.35f + ph) - 9.0f * std::sin(ph);
  out[1] = g.from[1] - kGoldenFall * age;
  out[2] = g.from[2] + 9.0f * std::cos(age * 0.35f + ph) - 9.0f * std::cos(ph);
}

}  // namespace bf1943::xmas_coral
