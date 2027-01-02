// What a server tells every player's game about a round of Rush, and how it goes over the network (comms kind 24): packed and
// unpacked here, with no game memory in it (tests/rush_rules_test.cpp). The host sends it twice a second and at once when
// something changed; between two of them a game counts the seconds down by itself.
#pragma once

#include <bit>
#include <cstdint>
#include <string>
#include <vector>

#include <bf/reborn/rush_rules.h>

namespace bf::reborn::rush
{

struct State
{
    bool on = false;     // this round is Rush
    bool second = false; // the second round on this map: the players have changed sides
    bool skipped = false; // an admin ends the match: the map is left with it
    int attackers = 1;   // the team that attacks
    int bases = 0, base = 0;
    int tickets = 0, full = 0; // the attackers' now, and at the start of each base
    int winner = 0;            // the team that has won the round
    float retreat = 0;         // seconds left to leave the base that has fallen
    float opens = 0;           // seconds until the attackers' next ground opens
    float arm = 0, disarm = 0, fuse = 0;
    float respawn = 0; // seconds from a death until the player may come back
    struct Mark
    {
        Is is = Is::kResting;
        bool held = false; // the fuse is over, somebody who disarms it holds the blast off
        bool bot = false;  // the hand at it is a bot's
        float left = 0;    // seconds until it blows
        float done = 0;    // how far the hand at it is, 0 to 1
        std::string hand, armed_by;
    } station[2];
    struct Told
    {
        uint16_t id = 0; // counts up, never 0
        Event event;
    };
    std::vector<Told> told; // what happened last, the oldest first, four at the most
    std::string next;       // the round is over: the map that comes after it, by its title
    uint8_t round = 0;      // the server's count of its rounds: with another number all that a game has seen is of an older one
    uint32_t level = 0;     // what the server's level is made of, as a sum (level_making.h): with another one things stand elsewhere. 0: not known
    std::string next_level; // the round is over: the folder of the level that comes after it
    std::string level_is;   // another mode's round: the folder of the server's level. There `next_level` is said all the time
};

constexpr int kToldMost = 4; // of the last things that happened, as many are told again with each message
constexpr uint8_t kStateVersion = 1, kOtherMode = 0; // the first byte: this round is Rush, or another mode's

inline std::string pack(const State &s)
{
    std::string out;
    const auto u8 = [&](int v) { out += char(uint8_t(std::clamp(v, 0, 255))); };
    const auto u16 = [&](double v) {
        const uint32_t n = uint32_t(std::clamp(v, 0.0, 65535.0) + 0.5);
        u8(int(n >> 8 & 0xFF)), u8(int(n & 0xFF));
    };
    const auto text = [&](const std::string &t) {
        const std::string cut = t.substr(0, 64);
        u8(int(cut.size()));
        out += cut;
    };
    if (!s.on)
    {
        // Who knows no more of it reads the first byte alone. With nothing to say of a level there is no other.
        u8(kOtherMode);
        if (!s.level && s.next_level.empty())
            return out;
        for (const int shift : {24, 16, 8, 0})
            u8(int(s.level >> shift & 0xFF));
        text(s.level_is), text(s.next_level);
        return out;
    }
    u8(kStateVersion);
    u8((s.second ? 1 : 0) | (s.skipped ? 2 : 0));
    u8(s.attackers), u8(s.bases), u8(s.base), u16(s.tickets), u16(s.full), u8(s.winner);
    u16(s.retreat * 10), u16(s.opens * 10), u16(s.arm * 100), u16(s.disarm * 100), u16(s.fuse * 100), u16(s.respawn * 10);
    for (const State::Mark &m : s.station)
    {
        u8(int(m.is)), u8((m.held ? 1 : 0) | (m.bot ? 2 : 0));
        u16(m.left * 100), u16(m.done * 1000);
        text(m.hand), text(m.armed_by);
    }
    u8(int(s.told.size()));
    for (const State::Told &t : s.told)
    {
        u16(t.id), u8(int(t.event.what)), u8(t.event.base), u8(t.event.station + 1), u8(t.event.team);
        text(t.event.name);
    }
    text(s.next);
    u8(s.round);
    for (const int shift : {24, 16, 8, 0})
        u8(int(s.level >> shift & 0xFF));
    text(s.next_level);
    return out;
}

// False: these bytes are not a state that this version knows. What a later version adds at the end is passed over.
inline bool unpack(const uint8_t *p, size_t n, State &s)
{
    size_t at = 0;
    bool ok = true;
    const auto u8 = [&]() -> int {
        ok = ok && at < n;
        return ok ? p[at++] : 0;
    };
    const auto u16 = [&]() -> int {
        const int high = u8();
        return high << 8 | u8();
    };
    const auto text = [&]() {
        const size_t k = size_t(u8());
        ok = ok && at + k <= n;
        std::string t;
        if (ok)
            t.assign(reinterpret_cast<const char *>(p + at), k), at += k;
        for (char &c : t) // these go into the log, and a line there is ours
            if (static_cast<unsigned char>(c) < 32)
                c = ' ';
        return t;
    };
    s = {};
    const int version = u8();
    if (!ok || (version == kOtherMode && n == 1))
        return ok;
    if (version == kOtherMode)
    {
        for (int i = 0; i < 4; ++i)
            s.level = s.level << 8 | uint32_t(u8());
        s.level_is = text(), s.next_level = text();
        if (!ok)
            s = {};
        return ok;
    }
    if (version != kStateVersion)
        return false;
    s.on = true;
    const int flags = u8();
    s.second = flags & 1, s.skipped = flags & 2;
    s.attackers = u8(), s.bases = u8(), s.base = u8(), s.tickets = u16(), s.full = u16(), s.winner = u8();
    s.retreat = float(u16()) / 10, s.opens = float(u16()) / 10, s.arm = float(u16()) / 100, s.disarm = float(u16()) / 100, s.fuse = float(u16()) / 100, s.respawn = float(u16()) / 10;
    for (State::Mark &m : s.station)
    {
        m.is = Is(std::min(u8(), 2));
        const int more = u8();
        m.held = more & 1, m.bot = more & 2;
        m.left = float(u16()) / 100, m.done = float(u16()) / 1000;
        m.hand = text(), m.armed_by = text();
    }
    const int count = u8();
    if (count > kToldMost)
        ok = false;
    for (int i = 0; i < count && ok; ++i)
    {
        State::Told t;
        t.id = uint16_t(u16()), t.event.what = What(std::min(u8(), int(What::kDefendersWin))), t.event.base = u8(), t.event.station = u8() - 1;
        t.event.team = u8(), t.event.name = text();
        s.told.push_back(std::move(t));
    }
    if (at < n)
        s.next = text();
    if (at < n)
        s.round = uint8_t(u8());
    for (int i = 0; i < 4 && at + size_t(4 - i) <= n; ++i)
        s.level = s.level << 8 | uint32_t(u8());
    if (at < n)
        s.next_level = text();
    if (ok && s.attackers != 1 && s.attackers != 2)
        ok = false;
    if (s.bases < 1 || s.base >= s.bases) // the screen looks the base up in the map
        ok = false;
    if (!ok)
        s = {};
    return ok;
}

} // namespace bf::reborn::rush
