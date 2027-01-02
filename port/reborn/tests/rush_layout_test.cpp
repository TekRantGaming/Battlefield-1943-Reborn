// The maps of Rush as the program reads them (rush_layout.h), and the state between a server and its players (rush_state.h).
#include <algorithm>
#include <cstdio>
#include <set>

#include <bf/reborn/rush_layout.h>
#include <bf/reborn/rush_state.h>

using namespace bf::reborn::rush;

namespace
{
int checks = 0, failed = 0;
void check(bool ok, const std::string &what)
{
    ++checks;
    if (!ok)
        ++failed, std::printf("FAILED: %s\n", what.c_str());
}

void maps()
{
    std::set<std::string> folders, keys, levels;
    for (const Map &m : kMaps)
    {
        const std::string of = std::string(m.folder) + ": ";
        check(folders.insert(m.folder).second && keys.insert(m.key).second && levels.insert(m.level).second, of + "its names are its own");
        check(map_of(m.folder) == &m && map_of_level(m.level) == &m, of + "is found by its folder and its level");
        check(m.attackers == 1 || m.attackers == 2, of + "somebody attacks");
        const Plan *plan = nullptr;
        try
        {
            plan = plan_of(m.folder);
        }
        catch (const std::exception &e)
        {
            check(false, of + e.what());
            continue;
        }
        check(plan && plan->bases.size() >= 3 && plan->bases.size() <= 5, of + "three to five bases");
        if (!plan)
            continue;
        for (size_t i = 0; i < plan->bases.size(); ++i)
        {
            const Base &b = plan->bases[i];
            const std::string at = of + "base " + std::to_string(i + 1) + " (" + b.name + "): ";
            check(!b.name.empty(), at + "has a name");
            check(b.attack.size() >= kStartsFor32 + 4 && b.defend.size() >= kStartsFor32 + 4 && b.attack.size() <= 12 && b.defend.size() <= 12, at + "places to start from for 32 players and for more");
            check(b.attack_zone.size() >= 3 && b.defend_zone.size() >= 3, at + "a border for each side");
            // Everything a side needs lies inside its border, with room.
            for (const Spot &s : b.station)
                check(inside(b.attack_zone, s.x, s.z) && inside(b.defend_zone, s.x, s.z) && off_ring(b.attack_zone, s.x, s.z) >= 15 && off_ring(b.defend_zone, s.x, s.z) >= 15,
                      at + "both sides reach the stations");
            const auto starts = [&](const std::vector<Spot> &list, const Ring &ring, const char *who) {
                for (const Spot &s : list)
                    check(inside(ring, s.x, s.z) && off_ring(ring, s.x, s.z) >= 5, at + who + " start inside their border: " + std::to_string(int(s.x)) + " " + std::to_string(int(s.z)));
            };
            starts(b.attack, b.attack_zone, "the attackers");
            starts(b.defend, b.defend_zone, "the defenders");
            // And nobody comes back where the other side may walk, or close to it.
            const auto apart = [&](const std::vector<Spot> &list, const Ring &theirs, const char *who) {
                for (const Spot &s : list)
                    check(!inside(theirs, s.x, s.z) && off_ring(theirs, s.x, s.z) >= 17, at + who + " start well outside the other side's border: " + std::to_string(int(s.x)) + " " + std::to_string(int(s.z)));
            };
            apart(b.attack, b.defend_zone, "the attackers");
            apart(b.defend, b.attack_zone, "the defenders");
            for (const Ride &r : b.rides)
                if (r.own.empty())
                    check(inside(r.attack ? b.attack_zone : b.defend_zone, r.at.x, r.at.z), at + "a " + r.what + " stands inside its side's border");
            if (plan->has_ship)
                check(inside(b.attack_zone, plan->ship.x, plan->ship.z) && off_ring(b.attack_zone, plan->ship.x, plan->ship.z) > 60, at + "the carrier lies inside the attackers' border");
            if (plan->has_their_ship)
                check(inside(b.defend_zone, plan->their_ship.x, plan->their_ship.z) && off_ring(b.defend_zone, plan->their_ship.x, plan->their_ship.z) > 60, at + "the other carrier lies inside the defenders' border");
            // On a sea of its own the deploy map has a view of its own (arran_layout_test.cpp says what it shows): all of a base lies in it.
            if (plan->view[2] > 0)
            {
                const double off = plan->view[2];
                const double wide = 1024 * std::min(.95, .15 + (off - 2000) / 3750) * (1 + .42 * std::clamp((off - 7500) / 2900, 0., 1.)), high = wide / 1.48;
                const auto shown = [&](double x, double z, double room) { return std::fabs(x - plan->view[0]) + room <= wide && plan->view[1] - z + room <= high && z - plan->view[1] + room <= high * .8; };
                bool all = !plan->has_ship || shown(plan->ship.x, plan->ship.z, 20);
                for (const Spot &s : b.station)
                    all = all && shown(s.x, s.z, 40);
                for (const auto *list : {&b.attack, &b.defend})
                    for (const Spot &s : *list)
                        all = all && shown(s.x, s.z, 15);
                check(all, at + "the deploy map shows its stations and starts, and the carrier");
            }
            // Nobody starts at a station, and the defenders are nearer to theirs than the attackers.
            const auto nearest = [&](const std::vector<Spot> &list) {
                float best = 1e9F;
                for (const Spot &s : list)
                    for (const Spot &k : b.station)
                        best = std::fmin(best, std::hypot(s.x - k.x, s.z - k.z));
                return best;
            };
            check(nearest(b.attack) >= 60 && nearest(b.defend) >= 25, at + "nobody starts at a station");
            check(std::hypot(b.station[0].x - b.station[1].x, b.station[0].z - b.station[1].z) >= 35, at + "A and B are apart");
            if (i > 0)
            {
                const Ring &old = plan->bases[i - 1].attack_zone;
                const auto there = std::count_if(b.attack.begin(), b.attack.end(), [&](const Spot &s) { return inside(old, s.x, s.z); });
                check(there == 0 || there == std::ptrdiff_t(b.attack.size()), at + "the attackers' next start is theirs at once, or it opens with its ground");
                check(starts_at_once(*plan, int(i)) == (there != 0) && start_base(*plan, int(i), true, false) == int(i) - (there == 0) &&
                          start_base(*plan, int(i), true, true) == int(i) && start_base(*plan, int(i), false, false) == int(i),
                      at + "the place to start goes by that");
            }
        }
        for (size_t i = 0; i < plan->bases.size(); ++i)
            for (const bool attack : {true, false})
            {
                bool side = !attack;
                check(base_of_point(point_name(i, attack), &side) == int(i) && side == attack, of + "a point's name says its base and side");
            }
    }
    check(base_of_point("CQ_MP_BASE_CANAL_US") < 0 && base_of_point("RUSH_0_ATTACK") < 0 && base_of_point("RUSH_1_ATTACKS") < 0, "other points are no points of Rush");
}

void state()
{
    State s;
    s.on = true, s.second = true, s.attackers = 2, s.bases = 5, s.base = 3, s.tickets = 41, s.full = 75, s.retreat = 12.3F, s.opens = 8.7F, s.arm = 4, s.disarm = 6.5F, s.fuse = 30, s.respawn = 15, s.next = "Iwo Jima";
    s.station[0].is = Is::kArmed, s.station[0].left = 17.25F, s.station[0].done = 0.5F, s.station[0].hand = "Ōkami", s.station[0].armed_by = "[JP] Tanaka";
    s.station[1].is = Is::kBlown;
    for (int i = 1; i <= 4; ++i)
        s.told.push_back({uint16_t(i), Event{What::kArmed, 3, i % 2, "Name " + std::to_string(i), 0, 2}});
    s.round = 7, s.level = 0x89ABCDEF, s.next_level = "iwo_jima_rush";
    const std::string body = pack(s);
    State t;
    const auto *bytes = reinterpret_cast<const uint8_t *>(body.data());
    check(unpack(bytes, body.size(), t), "a state goes over and back");
    check(t.on && t.second && !t.skipped && t.attackers == 2 && t.bases == 5 && t.base == 3 && t.tickets == 41 && t.full == 75, "its numbers");
    check(t.next == "Iwo Jima" && t.round == 7, "the next map, and which round of the server's it is");
    check(t.level == 0x89ABCDEF && t.next_level == "iwo_jima_rush", "what its level is made of, and the next one's folder");
    check(std::fabs(t.retreat - 12.3F) < 0.06F && std::fabs(t.opens - 8.7F) < 0.06F && std::fabs(t.disarm - 6.5F) < 0.01F && std::fabs(t.station[0].left - 17.25F) < 0.01F, "its times");
    check(t.station[0].is == Is::kArmed && t.station[0].hand == "Ōkami" && t.station[0].armed_by == "[JP] Tanaka" && t.station[1].is == Is::kBlown, "its stations");
    check(t.told.size() == 4 && t.told[3].id == 4 && t.told[3].event.name == "Name 4" && t.told[3].event.what == What::kArmed && t.told[2].event.station == 1, "what happened");
    const size_t before_level = body.size() - 5 - s.next_level.size(); // before the level's sum and the next one's folder were added at its end
    const size_t older = before_level - 2 - s.next.size();              // and before the next map's title and the round's number
    check(unpack(bytes, before_level, t) && t.round == 7 && t.next == "Iwo Jima" && t.level == 0 && t.next_level.empty(), "a state of the version before is whole");
    check(unpack(bytes, before_level + 4, t) && t.level == 0x89ABCDEF && t.next_level.empty(), "and one with the sum alone");
    for (size_t n = 0; n < older; ++n)
        check(!unpack(bytes, n, t) && !t.on, "half a state is none");
    check(unpack(bytes, older, t) && t.base == 3 && t.next.empty(), "a state without the next map's title is whole");
    const std::string longer = body + "more of a later version";
    check(unpack(reinterpret_cast<const uint8_t *>(longer.data()), longer.size(), t) && t.base == 3, "what a later version adds is passed over");
    const std::string other = pack(State{});
    check(other.size() == 1 && unpack(reinterpret_cast<const uint8_t *>(other.data()), 1, t) && !t.on, "another mode's round");
    // Another mode's round on a level that is made: a version that knows nothing of it reads the first byte alone.
    State made;
    made.level = 0x01234567, made.level_is = "isle_of_arran", made.next_level = "isle_of_arran_large";
    const std::string said = pack(made), said_longer = said + "more of a later version";
    const auto *said_bytes = reinterpret_cast<const uint8_t *>(said.data());
    check(unpack(said_bytes, said.size(), t) && !t.on && t.level == 0x01234567 && t.level_is == "isle_of_arran" && t.next_level == "isle_of_arran_large", "another mode's levels go over and back");
    check(said_bytes[0] == other[0] && unpack(said_bytes, 1, t) && !t.on && t.level == 0 && t.next_level.empty(), "their first byte is another mode's round");
    for (size_t n = 2; n < said.size(); ++n)
        check(!unpack(said_bytes, n, t) && t.level == 0 && t.next_level.empty(), "half of them is none");
    check(unpack(reinterpret_cast<const uint8_t *>(said_longer.data()), said_longer.size(), t) && t.next_level == "isle_of_arran_large", "and here too a later version may add something");
    made.level = 0, made.next_level.clear();
    check(pack(made) == other, "with nothing to say of a level it is the one byte of before");
    check(body.size() < 900, "it fits into one packet");
    // What no server of ours sends: a base that the map does not have, no base at all, too much told, a name with a line break.
    const auto taken = [&](auto change) {
        State bad;
        bad.on = true, bad.attackers = 1, bad.bases = 5, bad.base = 4, bad.tickets = bad.full = 75;
        change(bad);
        const std::string b = pack(bad);
        return unpack(reinterpret_cast<const uint8_t *>(b.data()), b.size(), t);
    };
    const auto tell = [](State &x, int n) {
        for (int i = 0; i < n; ++i)
            x.told.push_back({uint16_t(i + 1), {What::kArmed, 0, 0, {}, 0, 1}});
    };
    check(taken([](State &) {}), "the last base of five is one");
    check(!taken([](State &x) { x.base = 5; }), "a sixth base of five is refused");
    check(!taken([](State &x) { x.bases = 0, x.base = 0; }), "no base at all is refused");
    check(taken([&](State &x) { tell(x, kToldMost); }), "as much told as a server keeps");
    check(!taken([&](State &x) { tell(x, kToldMost + 1); }), "more told is refused");
    check(taken([](State &x) { x.station[0].hand = "One\nBF rush: false"; }) && t.station[0].hand == "One BF rush: false", "a name is one line");
}
// The numbers as they are shipped (docs/r2d/rush.md says where they come from). Who changes one changes it here too.
void numbers()
{
    const Numbers n;
    check(n.tickets == 75 && n.few == 20 && n.few_of(75) == 20 && n.few_of(30) == 10, "75 tickets, 20 are few");
    check(n.arm == 2 && n.disarm == 5 && n.fuse == 30, "2 s to arm, 5 to disarm, 30 to the blast");
    check(n.respawn == 15 && n.retreat == 30 && n.extra == 120, "15 s after a death, 30 to fall back, two minutes more at a server's end");
}
} // namespace

int main()
{
    maps();
    state();
    numbers();
    std::printf("rush layout: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
