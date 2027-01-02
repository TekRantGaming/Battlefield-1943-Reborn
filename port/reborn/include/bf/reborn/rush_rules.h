// Rush's rules (docs/r2d/rush.md): what happens at the M-COM Stations, to the tickets and to the bases. No game memory in here:
// the server hands in where the players are and who holds the use key, ten times a second and more, and gets back what happened.
// tests/rush_rules_test.cpp plays them without the game.
//
//   - the attackers have tickets, the defenders have none and come back without end;
//   - a base has two stations. An attacker arms one by holding the use key at it, a defender disarms it the same way;
//   - an armed station blows when its fuse is over. Nothing else can blow one up, and only a finished disarm stops it;
//   - are both gone, the base has fallen: the attackers' tickets are full again, and the next base begins. The last one wins;
//   - the defenders then have some seconds to fall back. Only after them the attackers' new ground opens;
//   - are the tickets gone, the defenders have won, whatever is armed.
// `overtime` turns the last rule into Battlefield 3's: while a station is armed the round goes on without tickets, and whoever is
// disarming when the fuse ends holds the blast off for as long as they hold the key.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace bf::reborn::rush
{

struct Numbers // Bad Company 2's, with their sources in docs/r2d/rush.md
{
    int tickets = 75;
    int few = 20;          // so many left are told to both sides, or a third of all where that is less
    double arm = 2.0;      // seconds of holding the key
    double disarm = 5.0;
    double fuse = 30.0;    // from armed to the blast
    double retreat = 30.0; // the defenders' time to leave a fallen base (more where the way is long), and the attackers' wait for the next one
    double respawn = 15.0; // from a death until the player may come back
    float reach = 2.0f;    // metres from the station's middle, across the ground
    float reach_up = 1.9f; // and up or down
    double extra = 120.0;  // a server's own time is over and a base falls: so long the attackers then have for the next one, once it is open
    bool overtime = false; // Battlefield 3's last chance, see above
    int few_of(int all) const { return std::min(few, all / 3); }
};

struct Who
{
    uint32_t id = 0; // the server's player object
    std::string name;
    int team = 0; // 1 the US, 2 Japan
    bool alive = false;
    bool on_foot = false; // nobody arms from a seat
    bool bot = false;
    bool uses = false; // holds the use key now
    float at[3] = {};
};

enum class Is : uint8_t
{
    kResting,
    kArmed,
    kBlown,
};

struct Station
{
    float at[3] = {};
    Is is = Is::kResting;
    // Who is at it now, arming it or disarming it, and how far they are (0 to 1).
    uint32_t hand = 0;
    std::string hand_name;
    bool hand_bot = false;
    float done = 0;
    // Once it is armed: by whom, and when it blows.
    uint32_t armed_by = 0;
    std::string armed_name;
    double blows_at = 0;
    bool held = false; // the fuse is over, and only the hand that disarms it holds the blast off
    double left(double now) const { return is == Is::kArmed ? std::max(0.0, blows_at - now) : 0.0; }
};

enum class What : uint8_t
{
    kNone,
    kArmed,       // `name` armed `station`
    kDisarmed,    // `name` disarmed it
    kBlown,       // it blew up, armed by `name`
    kBaseFallen,  // base `base` has fallen: the next one begins, the tickets are full again
    kFewTickets,  // the attackers have only a few left (Numbers::few)
    kLastTicket,  // the tickets are gone, but a station is armed: the round goes on (Numbers::overtime)
    kOpen,        // the time to fall back is over: base `base` is open to the attackers
    kAttackersWin,
    kDefendersWin,
};

struct Event
{
    What what = What::kNone;
    int base = 0;     // from 0
    int station = -1; // 0 A, 1 B
    std::string name;
    uint32_t id = 0;
    int team = 0;
};

struct Round
{
    using Pair = std::array<Station, 2>;

    Numbers numbers;
    int attackers = 1; // their team; the others defend
    std::vector<Pair> bases;
    std::vector<double> fall_back; // by base: the time to fall back to it, where it is not the usual one (0: it is)
    int base = 0;           // the one that is fought for
    int tickets = 0;        // the attackers'
    double base_since = 0;  // when it began
    bool open = true;       // the attackers may go for it
    bool few_said = false, last_said = false; // kFewTickets and kLastTicket were said for this base
    int winner = 0;         // the team that has won, 0 while it goes on
    bool time_up = false;   // a server's own limit is over, and from when on that ends the round
    double time_from = 0;

    int defenders() const { return 3 - attackers; }
    bool over() const { return winner != 0; }
    bool running() const { return !over() && base < int(bases.size()); }
    // Seconds left in which the defenders may still leave the base that fell last, and the attackers wait for the next one (0: none, or
    // the first base).
    double retreat_time(int to) const { return to < int(fall_back.size()) && fall_back[size_t(to)] > 0 ? fall_back[size_t(to)] : numbers.retreat; }
    double retreat_left(double now) const { return base > 0 && !over() ? std::max(0.0, base_since + retreat_time(base) - now) : 0.0; }
    // The attackers never wait longer than usual for the next base, however long the defenders' way back is.
    double open_time(int to) const { return std::min(retreat_time(to), numbers.retreat); }
    double open_left(double now) const { return base > 0 && !over() ? std::max(0.0, base_since + open_time(base) - now) : 0.0; }
    bool any_armed() const
    {
        if (running())
            for (const Station &s : bases[size_t(base)])
                if (s.is == Is::kArmed)
                    return true;
        return false;
    }

    void begin(double now)
    {
        for (Pair &pair : bases)
            for (Station &s : pair)
            {
                float at[3];
                std::copy(s.at, s.at + 3, at);
                s = {};
                std::copy(at, at + 3, s.at);
            }
        base = 0, tickets = numbers.tickets, base_since = now, open = true, few_said = last_said = false, winner = 0;
        time_up = false, time_from = 0;
    }

    // Somebody of `team` died, or came back to life, whichever costs a ticket here.
    void lose_ticket(int team)
    {
        if (running() && team == attackers && tickets > 0)
            --tickets;
    }

    bool near_to(const Station &s, const float at[3]) const
    {
        const float dx = at[0] - s.at[0], dz = at[2] - s.at[2];
        return dx * dx + dz * dz <= numbers.reach * numbers.reach && std::fabs(at[1] - s.at[1]) <= numbers.reach_up;
    }
    // What `who` could do at a station of the running base by holding the key: its number, or -1.
    int offers(const Who &who) const
    {
        if (!running() || !who.alive || !who.on_foot || (who.team == attackers && !open))
            return -1;
        int best = -1;
        float nearest = 1e9f;
        for (int k = 0; k < 2; ++k)
        {
            const Station &s = bases[size_t(base)][size_t(k)];
            if (s.is == Is::kBlown || (who.team == attackers ? s.is != Is::kResting : who.team != defenders() || s.is != Is::kArmed) || !near_to(s, who.at))
                continue;
            const float dx = who.at[0] - s.at[0], dz = who.at[2] - s.at[2], d = dx * dx + dz * dz;
            if (d < nearest)
                nearest = d, best = k;
        }
        return best;
    }

    // `dt`: seconds since the last step.
    std::vector<Event> step(double now, double dt, const std::vector<Who> &players)
    {
        std::vector<Event> out;
        if (!running())
            return out;
        // A step counts half a second at the most. What a server stood still for beyond that, the fuse does not lose either.
        const double lost = std::max(0.0, dt - 0.5);
        dt = std::clamp(dt, 0.0, 0.5);
        if (!open && open_left(now) <= 0)
            open = true, out.push_back({What::kOpen, base, -1, {}, 0, attackers});
        Pair &pair = bases[size_t(base)];
        for (int k = 0; k < 2; ++k)
        {
            Station &s = pair[size_t(k)];
            if (s.is == Is::kBlown)
                continue;
            if (s.is == Is::kArmed)
                s.blows_at += lost;
            // Who is at it goes on as long as they can. A real player who holds the key takes a bot's place.
            const Who *hand = nullptr, *person = nullptr, *bot = nullptr;
            bool there = false; // who was at it in the last step stands at it still, with the key held or not
            for (const Who &w : players)
            {
                if (offers(w) != k)
                    continue;
                there = there || (w.id == s.hand && w.name == s.hand_name);
                if (!w.uses)
                    continue;
                if (w.id == s.hand)
                    hand = &w;
                const Who *&best = w.bot ? bot : person;
                if (!best)
                    best = &w;
            }
            if (!hand || (hand->bot && person))
                hand = person ? person : hand ? hand : bot;
            if (!hand)
                s.hand = 0, s.hand_name.clear(), s.hand_bot = false, s.done = 0;
            else
            {
                if (hand->id != s.hand)
                {
                    // From a bot to a player and back the work goes over: whoever comes to help loses nothing of it.
                    if (!there || !(hand->bot || s.hand_bot))
                        s.done = 0;
                    s.hand = hand->id, s.hand_name = hand->name, s.hand_bot = hand->bot;
                }
                s.done += float(dt / std::max(0.1, s.is == Is::kResting ? numbers.arm : numbers.disarm));
                if (s.done >= 1.0f)
                {
                    const Event e{s.is == Is::kResting ? What::kArmed : What::kDisarmed, base, k, hand->name, hand->id, hand->team};
                    if (s.is == Is::kResting)
                        s.is = Is::kArmed, s.armed_by = hand->id, s.armed_name = hand->name, s.blows_at = now + numbers.fuse;
                    else
                        s.is = Is::kResting, s.armed_by = 0, s.armed_name.clear(), s.blows_at = 0;
                    s.held = false, s.hand = 0, s.hand_name.clear(), s.hand_bot = false, s.done = 0;
                    out.push_back(e);
                    continue;
                }
            }
            if (s.is != Is::kArmed || now < s.blows_at)
                continue;
            s.held = numbers.overtime && s.hand != 0;
            if (s.held)
                continue;
            out.push_back({What::kBlown, base, k, s.armed_name, s.armed_by, attackers});
            s.is = Is::kBlown, s.blows_at = 0, s.hand = 0, s.hand_name.clear(), s.hand_bot = false, s.done = 0;
        }
        if (pair[0].is == Is::kBlown && pair[1].is == Is::kBlown)
        {
            out.push_back({What::kBaseFallen, base, -1, {}, 0, attackers});
            ++base, base_since = now, open = open_time(base) <= 0, few_said = last_said = false;
            if (base >= int(bases.size()))
            {
                winner = attackers;
                out.push_back({What::kAttackersWin, base - 1, -1, {}, 0, attackers});
                return out;
            }
            tickets = numbers.tickets;
            if (time_up)
                time_from = now + open_time(base) + numbers.extra;
            return out;
        }
        if (tickets <= numbers.few_of(numbers.tickets) && tickets > 0 && !few_said)
            few_said = true, out.push_back({What::kFewTickets, base, -1, {}, 0, attackers});
        if (tickets > 0)
            return out;
        if (numbers.overtime && any_armed())
        {
            if (!last_said)
                last_said = true, out.push_back({What::kLastTicket, base, -1, {}, 0, attackers});
            return out;
        }
        winner = defenders();
        out.push_back({What::kDefendersWin, base, -1, {}, 0, winner});
        return out;
    }

    // The round's time is over (a server's own limit): the defenders have held, unless a station is armed. A base that falls after it
    // has bought the attackers time for the next one.
    std::vector<Event> time_is_over(double now)
    {
        time_up = true;
        if (!running() || any_armed() || now < time_from)
            return {};
        winner = defenders();
        return {{What::kDefendersWin, base, -1, {}, 0, winner}};
    }
};

} // namespace bf::reborn::rush
