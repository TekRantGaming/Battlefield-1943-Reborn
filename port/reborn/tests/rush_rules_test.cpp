// Rush's rules without the game (rush_rules.h): each rule and each odd case of docs/r2d/rush.md once. Run by rush_rules.py.
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include <bf/reborn/rush_rules.h>

using namespace bf::reborn::rush;

static int failures = 0, checks = 0;
static void check(bool ok, const char *what)
{
    ++checks;
    if (!ok)
        ++failures, std::printf("FAIL  %s\n", what);
}

constexpr int kUs = 1, kJapan = 2; // the US attacks here

static Who someone(uint32_t id, int team, float x, bool uses = true, bool bot = false)
{
    Who w;
    w.id = id, w.team = team, w.alive = w.on_foot = true, w.uses = uses, w.bot = bot, w.name = "p" + std::to_string(id);
    w.at[0] = x;
    return w;
}

// Base k has its stations at 100 k and 100 k + 50.
struct Play
{
    Round round;
    double now = 0;
    std::vector<Event> all;
    explicit Play(int bases = 3, bool overtime = false)
    {
        round.numbers.arm = 4, round.numbers.disarm = 6, round.numbers.fuse = 30, round.numbers.retreat = 20, round.numbers.overtime = overtime;
        round.attackers = kUs, round.bases.resize(size_t(bases));
        for (int b = 0; b < bases; ++b)
            for (int k = 0; k < 2; ++k)
                round.bases[size_t(b)][size_t(k)].at[0] = float(b * 100 + k * 50);
        round.begin(0);
    }
    // Everybody does the same for `seconds`; what happened.
    std::vector<Event> pass(double seconds, const std::vector<Who> &who = {})
    {
        std::vector<Event> out;
        for (double t = 0; t < seconds - 1e-9; t += .1)
        {
            now += .1;
            for (const Event &e : round.step(now, .1, who))
                out.push_back(e), all.push_back(e);
        }
        return out;
    }
    Station &station(int base, int k) { return round.bases[size_t(base)][size_t(k)]; }
    bool has(const std::vector<Event> &e, What what, int station = -2) const
    {
        for (const Event &x : e)
            if (x.what == what && (station == -2 || x.station == station))
                return true;
        return false;
    }
    void take_base()
    {
        const int b = round.base;
        while (!round.open)
            pass(1);
        pass(4.1, {someone(1, kUs, float(b * 100)), someone(2, kUs, float(b * 100 + 50))});
        pass(30.2);
    }
};

int main()
{
    { // arming
        Play p;
        auto e = p.pass(3.8, {someone(1, kUs, 1)});
        check(e.empty() && p.station(0, 0).is == Is::kResting && p.station(0, 0).done > .9f && p.station(0, 0).hand == 1, "arming takes its time");
        e = p.pass(.4, {someone(1, kUs, 1)});
        check(p.has(e, What::kArmed, 0) && e[0].name == "p1" && p.station(0, 0).is == Is::kArmed && p.station(0, 0).hand == 0, "then the station is armed, by its name");
        e = p.pass(29.5);
        check(e.empty() && p.station(0, 0).left(p.now) < .8, "the fuse runs");
        e = p.pass(.8);
        check(p.has(e, What::kBlown, 0) && e[0].id == 1 && p.station(0, 0).is == Is::kBlown && p.round.base == 0, "the station blows, for who armed it; one alone is no base");
        e = p.pass(10, {someone(1, kUs, 1)});
        check(e.empty(), "a blown station cannot be armed again");
    }
    { // letting go, dying, walking off
        Play p;
        p.pass(3.5, {someone(1, kUs, 1)});
        p.pass(.1, {someone(1, kUs, 1, false)});
        check(p.station(0, 0).done == 0 && p.station(0, 0).hand == 0, "letting the key go begins it anew");
        p.pass(3.5, {someone(1, kUs, 1)});
        Who dead = someone(1, kUs, 1);
        dead.alive = false;
        p.pass(.1, {dead});
        check(p.station(0, 0).done == 0, "who dies has armed nothing");
        p.pass(3.5, {someone(1, kUs, 1)});
        p.pass(.1, {someone(1, kUs, 5)});
        check(p.station(0, 0).done == 0, "nor who walks off");
        p.pass(3.5, {someone(1, kUs, 1)});
        p.pass(.1, {});
        check(p.station(0, 0).done == 0, "nor who leaves the match");
        Who seated = someone(1, kUs, 1);
        seated.on_foot = false;
        check(p.pass(6, {seated}).empty(), "nobody arms from a seat");
        Who above = someone(1, kUs, 1);
        above.at[1] = 4;
        check(p.pass(6, {above}).empty(), "nor from the floor above");
        check(p.pass(10, {someone(3, kJapan, 1)}).empty(), "a defender arms nothing");
        check(p.pass(10, {someone(1, kUs, 101)}).empty(), "the next base's stations are not open yet");
    }
    { // disarming
        Play p;
        p.pass(4.1, {someone(1, kUs, 1)});
        auto e = p.pass(10, {someone(1, kUs, 1)});
        check(e.empty() && p.station(0, 0).hand == 0, "an attacker does nothing at an armed one");
        e = p.pass(5.8, {someone(3, kJapan, 1)});
        check(e.empty() && p.station(0, 0).is == Is::kArmed, "disarming takes its time");
        e = p.pass(.4, {someone(3, kJapan, 1)});
        check(p.has(e, What::kDisarmed, 0) && e[0].name == "p3" && p.station(0, 0).is == Is::kResting, "then it is at rest again");
        e = p.pass(40);
        check(e.empty(), "and does not blow");
        e = p.pass(4.1, {someone(1, kUs, 1)});
        check(p.has(e, What::kArmed, 0) && p.station(0, 0).left(p.now) > 29, "armed again, its fuse is whole");
    }
    { // disarming as the time runs out: it blows all the same
        Play p;
        p.pass(4.1, {someone(1, kUs, 1)});
        p.pass(27.5);
        auto e = p.pass(4, {someone(3, kJapan, 1)});
        check(p.has(e, What::kBlown, 0) && p.station(0, 0).hand == 0 && p.station(0, 0).done == 0, "half a disarm stops no fuse");
        p.round.begin(p.now);
        p.pass(4.1, {someone(1, kUs, 1)});
        p.pass(23.5);
        e = p.pass(6.1, {someone(3, kJapan, 1)});
        check(p.has(e, What::kDisarmed, 0) && !p.has(e, What::kBlown), "a whole one in the last second does");
    }
    { // the same with overtime
        Play p(3, true);
        p.pass(4.1, {someone(1, kUs, 1)});
        p.pass(27.5);
        auto e = p.pass(4, {someone(3, kJapan, 1)});
        check(e.empty() && p.station(0, 0).held, "who is disarming holds the blast off");
        e = p.pass(2.2, {someone(3, kJapan, 1)});
        check(p.has(e, What::kDisarmed, 0) && !p.station(0, 0).held, "and can still finish");
        p.pass(4.1, {someone(1, kUs, 1)});
        p.pass(27.5);
        p.pass(4, {someone(3, kJapan, 1)});
        e = p.pass(.1);
        check(p.has(e, What::kBlown, 0), "lets go or dies: it blows at once");
        Play q(3, true);
        q.pass(4.1, {someone(1, kUs, 1)});
        q.pass(27.5);
        q.pass(4, {someone(3, kJapan, 1)});
        e = q.pass(.1, {someone(4, kJapan, 1)});
        check(e.empty() && q.station(0, 0).hand == 4 && q.station(0, 0).done < .1f, "unless another one is at it already: they begin anew and hold it on");
    }
    { // both at once
        Play p;
        auto e = p.pass(4.1, {someone(1, kUs, 1), someone(2, kUs, 50)});
        check(p.has(e, What::kArmed, 0) && p.has(e, What::kArmed, 1), "both stations armed at once");
        e = p.pass(30.2);
        check(p.has(e, What::kBlown, 0) && p.has(e, What::kBlown, 1) && p.has(e, What::kBaseFallen) && p.round.base == 1, "both blow: the base has fallen");
        check(!p.has(e, What::kAttackersWin) && p.round.retreat_left(p.now) > 19 && !p.round.open, "and the defenders have time to leave it");
        e = p.pass(10, {someone(1, kUs, 101)});
        check(e.empty() && p.station(1, 0).done == 0, "meanwhile nobody arms at the next one");
        e = p.pass(11);
        check(p.round.retreat_left(p.now) == 0 && p.round.open && e.size() == 1 && p.has(e, What::kOpen) && e[0].base == 1, "for a while; then it is open, and that is said once");
        e = p.pass(4.1, {someone(1, kUs, 101)});
        check(p.has(e, What::kArmed, 0) && e[0].base == 1, "the next base's stations are open now");
    }
    { // a long way back, and a short one
        Play p;
        p.round.fall_back = {0, 45, 12};
        p.pass(4.1, {someone(1, kUs, 1), someone(2, kUs, 50)});
        auto e = p.pass(30.2);
        check(p.has(e, What::kBaseFallen) && !p.round.open && p.round.open_left(p.now) > 19 && p.round.retreat_left(p.now) > 44, "a base far back: the defenders have more time");
        e = p.pass(20.5);
        check(p.round.open && p.has(e, What::kOpen) && p.round.open_left(p.now) == 0 && p.round.retreat_left(p.now) > 23, "the attackers wait no longer than for any other");
        e = p.pass(25);
        check(p.round.retreat_left(p.now) == 0 && !p.has(e, What::kOpen), "and it opens once");
        p.pass(4.1, {someone(1, kUs, 101), someone(2, kUs, 150)});
        p.pass(30.2);
        check(p.round.base == 2 && !p.round.open && p.round.open_left(p.now) > 11 && p.round.open_left(p.now) <= 12, "a base close by: it opens as soon as they must be there");
    }
    { // tickets
        Play p;
        for (int k = 0; k < 30; ++k)
            p.round.lose_ticket(kUs), p.round.lose_ticket(kJapan);
        check(p.round.tickets == 45, "only the attackers' dead cost tickets");
        p.take_base();
        check(p.round.base == 1 && p.round.tickets == 75, "a fallen base fills them up again");
        p.pass(21);
        for (int k = 0; k < 54; ++k)
            p.round.lose_ticket(kUs);
        check(p.pass(5).empty(), "21 left is not few");
        p.round.lose_ticket(kUs);
        auto few = p.pass(5);
        check(few.size() == 1 && p.has(few, What::kFewTickets), "20 left is, and that is said once");
        for (int k = 0; k < 19; ++k)
            p.round.lose_ticket(kUs);
        check(p.pass(5).empty() && p.round.tickets == 1, "with one left it goes on");
        p.round.lose_ticket(kUs);
        auto e = p.pass(.1);
        check(p.has(e, What::kDefendersWin) && p.round.winner == kJapan && p.round.over(), "with none left the defenders have won");
        check(p.pass(10, {someone(1, kUs, 101)}).empty(), "and nothing happens after it");
    }
    { // the tickets are out while one is armed: over at once
        Play p;
        p.pass(4.1, {someone(1, kUs, 1)});
        for (int k = 0; k < 90; ++k)
            p.round.lose_ticket(kUs);
        const auto e = p.pass(.1);
        check(e.size() == 1 && p.has(e, What::kDefendersWin) && p.round.over(), "an armed station does not save the attackers");
        check(p.pass(40).empty(), "nor does it blow after the end");
    }
    { // the same with overtime
        Play p(3, true);
        p.pass(4.1, {someone(1, kUs, 1)});
        for (int k = 0; k < 90; ++k)
            p.round.lose_ticket(kUs);
        auto e = p.pass(5);
        check(e.size() == 1 && p.has(e, What::kLastTicket) && p.round.tickets == 0 && !p.round.over(), "tickets out with one armed: the round goes on, and that is said once");
        e = p.pass(6.1, {someone(3, kJapan, 1)});
        check(p.has(e, What::kDisarmed) && p.has(e, What::kDefendersWin), "disarmed: the defenders have won");
        Play q(3, true);
        q.pass(4.1, {someone(1, kUs, 1)});
        for (int k = 0; k < 90; ++k)
            q.round.lose_ticket(kUs);
        e = q.pass(31);
        check(q.has(e, What::kBlown) && q.has(e, What::kDefendersWin) && !q.has(e, What::kBaseFallen), "blown, but the other one stands: the defenders have won");
        Play r(3, true);
        r.pass(4.1, {someone(1, kUs, 1)});
        r.pass(10);
        r.pass(4.1, {someone(2, kUs, 50)});
        for (int k = 0; k < 90; ++k)
            r.round.lose_ticket(kUs);
        e = r.pass(18);
        check(r.has(e, What::kBlown, 0) && !r.round.over(), "one blown and one still armed: it goes on");
        e = r.pass(20);
        check(r.has(e, What::kBaseFallen) && r.round.tickets == 75 && !r.round.over(), "both blown with no ticket left: the next base, with all tickets");
    }
    { // the last base
        Play p(2);
        p.take_base();
        p.take_base();
        check(p.has(p.all, What::kAttackersWin) && p.round.winner == kUs && p.round.over() && p.round.retreat_left(p.now) == 0, "the last base wins the round");
        p.round.begin(p.now);
        check(p.round.base == 0 && p.round.tickets == 75 && !p.round.over() && p.station(0, 0).is == Is::kResting && p.station(1, 1).at[0] == 150, "a new round begins as the first one did");
    }
    { // real players and bots
        Play p;
        p.pass(2, {someone(7, kUs, 1, true, true)});
        check(p.station(0, 0).hand == 7 && p.station(0, 0).hand_bot, "a bot arms too");
        p.pass(.2, {someone(7, kUs, 1, true, true), someone(1, kUs, 1.5f)});
        check(p.station(0, 0).hand == 1 && !p.station(0, 0).hand_bot && p.station(0, 0).done > .5f, "a real player who holds the key takes its place, and its work");
        p.pass(.5, {someone(7, kUs, 0, true, true), someone(1, kUs, 1.5f), someone(2, kUs, 0)});
        check(p.station(0, 0).hand == 1 && p.station(0, 0).done > .6f, "and nobody takes a real player's");
        Play q;
        q.pass(4.1, {someone(1, kUs, 1)});
        q.pass(5, {someone(8, kJapan, 1, true, true)});
        auto e = q.pass(1.2, {someone(8, kJapan, 1, true, true), someone(3, kJapan, 1.5f)});
        check(q.has(e, What::kDisarmed, 0) && e[0].name == "p3", "a player who comes to a bot's help ends its work in time");
        Play r;
        r.pass(4.1, {someone(1, kUs, 1)});
        r.pass(5, {someone(8, kJapan, 1, true, true)});
        r.pass(.2, {someone(8, kJapan, 1, true, true), someone(3, kJapan, 1.5f)});
        e = r.pass(1, {someone(8, kJapan, 1, true, true), someone(3, kJapan, 1.5f, false)});
        check(r.has(e, What::kDisarmed, 0) && e[0].name == "p8", "and one who only taps the key costs it nothing");
        Play t;
        t.pass(4.1, {someone(1, kUs, 1)});
        t.pass(5, {someone(8, kJapan, 1, true, true)});
        t.pass(.2, {someone(8, kJapan, 1, true, true), someone(3, kJapan, 1.5f)});
        Who dead = someone(3, kJapan, 1.5f, false);
        dead.alive = false;
        t.pass(.2, {someone(8, kJapan, 1, true, true), dead});
        check(t.station(0, 0).hand == 8 && t.station(0, 0).done < .1f, "the work of one who is killed at it is lost");
        Play u;
        u.pass(3, {someone(1, kUs, 1)});
        u.pass(.2, {someone(1, kUs, 1, false), someone(2, kUs, 1.5f)});
        check(u.station(0, 0).hand == 2 && u.station(0, 0).done < .1f, "between two real players it begins anew");
    }
    { // a server that stands still
        Play p;
        p.pass(4.1, {someone(1, kUs, 1)});
        const double before = p.station(0, 0).left(p.now);
        p.now += 1.5;
        p.round.step(p.now, 1.5, {});
        check(std::fabs(before - .5 - p.station(0, 0).left(p.now)) < .01, "the fuse loses no more than the hand does when a server stands still");
    }
    { // few tickets, in short rounds
        Numbers n;
        check(n.few_of(75) == 20 && n.few_of(150) == 20 && n.few_of(30) == 10 && n.few_of(10) == 3, "few is 20, or a third of all");
    }
    { // the time of the round
        Play p;
        p.pass(4.1, {someone(1, kUs, 1)});
        check(p.round.time_is_over(p.now).empty(), "time over with one armed: not yet");
        p.pass(6.1, {someone(3, kJapan, 1)});
        const auto e = p.round.time_is_over(p.now);
        check(p.has(e, What::kDefendersWin) && p.round.winner == kJapan, "time over: the defenders have held");
        Play q;
        q.pass(4.1, {someone(1, kUs, 1)});
        q.pass(4.1, {someone(1, kUs, 50)});
        check(q.round.time_is_over(q.now).empty(), "time over with both armed");
        q.pass(31);
        check(q.round.base == 1 && q.round.time_is_over(q.now).empty(), "a base that falls then buys time for the next one");
        q.pass(20 + 115);
        check(q.round.time_is_over(q.now).empty(), "its way there and two minutes");
        q.pass(10);
        check(q.has(q.round.time_is_over(q.now), What::kDefendersWin), "and no longer");
    }
    { // Japan attacks, as on Wake Island
        Play p;
        p.round.attackers = kJapan;
        check(p.pass(6, {someone(1, kUs, 1)}).empty(), "with Japan attacking the US arms nothing");
        check(p.has(p.pass(4.1, {someone(2, kJapan, 1)}), What::kArmed), "and Japan does");
        p.round.lose_ticket(kUs);
        check(p.round.tickets == 75, "the US loses no tickets then");
    }
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
