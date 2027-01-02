// The sounds of an M-COM Station (docs/r2d/rush.md), our own from the first sample to the last: made here by formula, on each PC
// when it makes its levels. Whole numbers only, so every PC makes the same bytes (tests/rush_sound_test.cpp has their checksums).
//
// The alarm is a motor horn of the time: a relay closes, a small motor starts, and the teeth of its wheel beat a steel plate that
// sits in a short horn. The faster it turns the higher it sounds. The wheel is worn, no two teeth are the same height, and that
// makes the growl. Each call runs up, holds and falls back, and then the horn is silent for as long as it sounded. The calls come
// faster in four steps. For the last seconds the alarm clock on the charge rings along. No tone climbs until the blast.
//
// B has a larger horn that sounds a third lower. With both armed at one pace a call of the one falls into the silence of the
// other: high, low, high, low. So one hears that there are two, and where each stands.
//
// No game memory in here. The level's part and the player's are in game/rush_sound.inc.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

#include <bf/reborn/rush_state.h>

namespace bf::reborn::rush::sound
{

inline constexpr int kRecipe = 5; // counts up whenever a sound here would come out different, or be played differently
inline constexpr int kRate = 48000;

enum Id : uint8_t
{
    kAlarm1, // the horn: much of the fuse is left
    kAlarm2,
    kAlarm3,
    kAlarm4, // up to the blast
    kBell,   // the clock on the charge, beside the horn, for the last seconds
    kArming, // a hand at the box
    kDisarming,
    kArmed,
    kDisarmed,
    kBlast, // on top of the game's own
    kSounds
};
// How the game plays each. It weighs all that sounds against each other (HdrSetting in sound/soundstates, sub_82713F18): what is
// less than 3 decibels under the loudest of the moment, by `loudness` and by the way to it, comes out whole, all else as much weaker
// as it lies under that. Nothing comes out stronger than its wave, however large its loudness. `near_by`: from here on it counts
// for less, by 6 decibels times `slope` for each doubling of the way. `wide`: what stands this near to it does not hold it back, a
// rock or the walls of its house, as with a tank's engine. `echo`: what the place gives back of it. `rest`: where a turn falls
// silent, in milliseconds.
struct Kind
{
    const char *name;
    int samples;
    bool loop;
    float loudness, near_by, slope, wide, echo;
    int rest;
};
inline constexpr std::array<Kind, kSounds> kKinds = {{
    {"Alarm_1", 57600, true, 119, 10, .6F, 40, -20, 600},
    {"Alarm_2", 43200, true, 119, 10, .6F, 40, -20, 450},
    {"Alarm_3", 28800, true, 119, 10, .6F, 40, -20, 300},
    {"Alarm_4", 17280, true, 119, 10, .6F, 40, -20, 180},
    {"Bell", 48000, true, 116, 10, .6F, 40, -20, 0},
    {"Arming", 48000, true, 114, 5, 2, 4, -20, 0},
    {"Disarming", 48000, true, 114, 5, 2, 4, -20, 0},
    {"Armed", 33600, false, 114, 8, 1.5F, 7, -18, 0},
    {"Disarmed", 62400, false, 114, 8, 1.5F, 7, -18, 0},
    {"Blast", 33600, false, 140, 25, .6F, 40, -12, 0},
}};
// How many of the blast begin together, by the metres to it: the one way to lift a sound over the others. And as the game makes
// none weaker by the way to it while all else is quiet, the way is counted here. It is for those who fight for the base.
constexpr int blows(double metres) { return metres < 40 ? 3 : metres < 90 ? 2 : metres < 150 ? 1 : 0; }

// What the game knows them by: a wave and a template for each, and two for what sounds otherwise at B.
constexpr bool is_alarm(Id id) { return id <= kAlarm4; }
constexpr int stations(Id id) { return id <= kBell ? 2 : 1; }
inline std::string template_name(Id id, int station) { return std::string("Sound/Rush/") + kKinds[id].name + (station == 1 && stations(id) == 2 ? "_B" : ""); }
inline std::string wave_name(Id id, int station) { return template_name(id, station) + "_Wave"; }
constexpr double seconds_of(Id id) { return double(kKinds[id].samples) / kRate; }

// ---- What is to be heard.

// The alarm goes by the seconds left, whatever the fuse's length: how many there are when each pace begins.
inline constexpr std::array<float, 4> kPaces = {1e9F, 18, 9, 4};
inline constexpr float kRings = 6; // and when the clock begins
constexpr Id alarm_of(float left)
{
    int id = kAlarm4;
    while (id > kAlarm1 && left > kPaces[size_t(id)])
        --id;
    return Id(id);
}
// The same for a station whose alarm runs already. That gives way at the end of a turn, so the next is due from half a turn before
// its time. It never goes back, unless the station has been armed anew.
constexpr Id alarm_after(Id playing, float left)
{
    const Id due = alarm_of(left - float(seconds_of(playing) / 2));
    return due < playing && left < kPaces[playing] + 1 ? playing : due;
}

// What a station sounds of now: its alarm, the clock and the hand at it, or kSounds for none. `playing`: the alarm that runs.
struct Heard
{
    Id alarm = kSounds, bell = kSounds, hand = kSounds;
};
inline Heard heard_at(const State &s, int station, Id playing = kSounds)
{
    const State::Mark &m = s.station[station];
    if (!s.on || s.winner != 0 || m.is == Is::kBlown)
        return {};
    const bool armed = m.is == Is::kArmed;
    return {!armed ? kSounds : playing == kSounds ? alarm_of(m.left) : alarm_after(playing, m.left), armed && m.left <= kRings ? kBell : kSounds,
            m.done <= 0 ? kSounds : armed ? kDisarming : kArming};
}
// A loop that has run for so many seconds is between two turns, where it is silent: here another may begin, so the beat goes on
// and nothing clicks.
inline bool between_turns(Id id, double seconds)
{
    const double turn = seconds_of(id);
    return !kKinds[id].loop || std::fmod(seconds, turn) / turn >= double(kKinds[id].rest) * kRate / 1000 / kKinds[id].samples;
}
// The other station's horn has run for so many seconds. At the same pace this one begins when the other has just fallen silent.
inline bool may_begin(Id id, Id other, double seconds)
{
    if (id != other || !is_alarm(id))
        return true;
    const double at = std::fmod(seconds, seconds_of(id)) / seconds_of(id);
    return at >= .5 && at < .65;
}
// Each thing that happened is heard once. What a game is told as it joins is long over.
class News
{
public:
    std::vector<Event> next(const State &s)
    {
        std::vector<Event> out;
        if (s.round != round_)
            forget(), round_ = s.round; // another round, maybe another server's: its numbers may be the same ones
        for (const State::Told &t : s.told)
            if (begun_ && std::find(known_.begin(), known_.end(), t.id) == known_.end())
                out.push_back(t.event);
        known_.clear();
        for (const State::Told &t : s.told)
            known_.push_back(t.id);
        begun_ = true;
        return out;
    }
    void forget() { known_.clear(), begun_ = false; }

private:
    std::vector<uint16_t> known_;
    bool begun_ = false;
    uint8_t round_ = 0;
};

// ---- The waves. A number here is a whole one where 2^30 is one.

using Fix = int64_t;
inline constexpr Fix kOne = Fix(1) << 30;
inline constexpr int kFine = 4, kSteps = kRate * kFine; // four steps for each sample, so that nothing sharp folds back
constexpr Fix mul(Fix a, Fix b) { return (a * b) >> 30; }
constexpr Fix part(int64_t n, int64_t of) { return kOne * n / of; }

// The sine of a phase, 2^32 a turn: a series over a quarter, the others folded onto it.
constexpr Fix sine(uint32_t phase)
{
    Fix x = int32_t(phase);
    if (x > kOne)
        x = 2 * kOne - x;
    else if (x < -kOne)
        x = -2 * kOne - x;
    const Fix x2 = mul(x, x);
    Fix y = 5026995 - mul(172272, x2);
    y = 85569306 - mul(y, x2);
    y = 693598668 - mul(y, x2);
    y = 1686629713 - mul(y, x2);
    return mul(y, x);
}
constexpr uint32_t turn_of(int64_t hz1000) { return uint32_t((hz1000 << 32) / (int64_t(kSteps) * 1000)); } // a step's part of a turn

// One way in which a thing of steel or wood rings when it is struck: how high, for how long, how loud.
struct Ring
{
    int hz, us; // microseconds until a third is left
    int loud;   // after a push of one, in thousandths
};
class Body
{
public:
    Body(std::initializer_list<Ring> rings)
    {
        for (const Ring &r : rings)
        {
            const int64_t n = std::max<int64_t>(8, int64_t(r.us) * kSteps / 1000000);
            const Fix fall = kOne - kOne / n + kOne / (2 * n * n);
            const uint32_t turn = turn_of(int64_t(r.hz) * 1000);
            modes_.push_back({2 * mul(fall, sine(turn + (1U << 30))), mul(fall, fall), part(r.loud, 2000)});
        }
    }
    Fix step(Fix push)
    {
        const Fix x = push - before_[1]; // a steady push rings nothing
        before_[1] = before_[0], before_[0] = push;
        Fix sum = 0;
        for (Mode &m : modes_)
        {
            const Fix y = mul(m.a, m.y1) - mul(m.b, m.y2) + mul(m.in, x);
            m.y2 = m.y1, m.y1 = y, sum += y;
        }
        return sum;
    }

private:
    struct Mode
    {
        Fix a, b, in, y1 = 0, y2 = 0;
    };
    std::vector<Mode> modes_;
    Fix before_[2] = {};
};

// The bend of a plate or a small speaker that is driven too hard.
constexpr Fix bend(Fix x)
{
    x = std::clamp(x, -kOne, kOne);
    return mul(x, 3 * kOne - mul(x, x)) / 2;
}
// Noise that is the same each time.
class Hiss
{
public:
    Fix next()
    {
        at_ ^= at_ << 13, at_ ^= at_ >> 17, at_ ^= at_ << 5;
        return Fix(int32_t(at_)) >> 1;
    }

private:
    uint32_t at_ = 0x1943;
};

// The wheel with its teeth.
class Wheel
{
public:
    // One step at so many thousandths of a hertz (teeth in a second): the push of the tooth that passes.
    Fix step(int64_t hz1000)
    {
        const uint32_t before = at_;
        at_ += turn_of(hz1000);
        if (at_ < before)
            tooth_ = (tooth_ + 1) % kTeeth.size();
        // The first third of each tooth's time is the blow, and on some teeth the plate comes down a second time.
        return mul(hump(at_, 0, 3), part(kTeeth[tooth_], 100)) + mul(hump(at_, 1900000000U, 5), part(kAgain[tooth_], 100));
    }
    Fix loose() const { return tooth_ == 7 ? hump(at_, 600000000U, 4) : 0; } // where the plate's screw rattles
    uint32_t turned() const { return uint32_t((uint64_t(tooth_) << 32 | at_) / kTeeth.size()); } // of the whole wheel

private:
    // It sits a little off its middle, so one side of it strikes harder: 70 to 90 times a second, which is what the ear calls rough.
    static constexpr std::array<int, 12> kTeeth = {100, 91, 97, 74, 62, 40, 36, 30, 44, 53, 80, 86}, kAgain = {0, 22, 0, 30, 0, 0, 16, 0, 0, 24, 0, 12};
    static Fix hump(uint32_t at, uint32_t from, uint32_t narrow)
    {
        const uint64_t x = uint64_t(uint32_t(at - from)) * narrow;
        return x >> 32 ? 0 : (kOne - sine(uint32_t(x) + (1U << 30))) / 2;
    }
    uint32_t at_ = 0;
    size_t tooth_ = 0;
};

// Between points in time, in straight lines.
struct At
{
    int ms;
    int64_t value;
};
using Line = std::vector<At>;
inline int64_t along(const Line &line, int64_t step)
{
    const int64_t us = step * 1000000 / kSteps;
    if (us <= int64_t(line.front().ms) * 1000)
        return line.front().value;
    for (size_t i = 1; i < line.size(); ++i)
        if (const int64_t a = int64_t(line[i - 1].ms) * 1000, b = int64_t(line[i].ms) * 1000; us < b)
            return line[i - 1].value + (line[i].value - line[i - 1].value) * (us - a) / (b - a);
    return line.back().value;
}

inline uint64_t root(uint64_t v)
{
    uint64_t r = 0;
    for (uint64_t bit = uint64_t(1) << 31; bit; bit >>= 1)
        if ((r + bit) * (r + bit) <= v)
            r += bit;
    return r;
}

// The few peaks over half of full scale are held down softly, so that none is cut off.
constexpr int64_t held(int64_t v)
{
    const int64_t over = (v < 0 ? -v : v) - 16384;
    return over <= 0 ? v : (v < 0 ? -1 : 1) * (16384 + over * 13107 / (13107 + over));
}
// From the fine steps to the wave, silent at its end unless it goes `round`. `loud` in thousandths: of full scale over its whole
// length (`steady`), or how hard its loudest part is pushed against half of full scale, which holds the peaks of clicks down and
// brings up what rings on.
inline std::vector<int16_t> finish(const std::vector<Fix> &fine, int loud, bool steady, bool round = false)
{
    const size_t n = fine.size() / kFine;
    std::vector<Fix> x(n);
    for (size_t i = 0; i < n; ++i)
        x[i] = (fine[i * 4] + fine[i * 4 + 1] + fine[i * 4 + 2] + fine[i * 4 + 3]) / 4;
    const size_t quiet = size_t(kRate) * 12 / 1000, ease = kRate / 100;
    for (size_t i = 0; i < n; ++i)
        if (const size_t left = n - 1 - i; !round && left < quiet + ease)
            x[i] = left < quiet ? 0 : mul(x[i], part(int64_t(left - quiet), int64_t(ease)));
    uint64_t most = 1, all = 0;
    for (const Fix v : x)
    {
        const uint64_t a = uint64_t(v < 0 ? -v : v) >> 8;
        most = std::max(most, a), all += a * a;
    }
    const int64_t now = int64_t(steady ? std::max<uint64_t>(1, root(all / n)) : most);
    std::vector<int16_t> out(n);
    for (size_t i = 0; i < n; ++i)
    {
        const int64_t v = (x[i] >> 8) * 32768 / 1000 * loud / now;
        out[i] = int16_t(steady ? held(v) : bend(v << 15) >> 16);
    }
    return out;
}

// ---- The horn.

struct Horn
{
    Line speed;     // teeth in a second, in thousandths
    Line force;     // in thousandths
    int high = 100; // how high the plate and its horn sound: a larger one below a hundred
};
inline std::vector<Fix> blow(int samples, const Horn &h)
{
    Wheel wheel;
    Hiss hiss;
    const auto larger = [&](int hz, int us, int loud) { return Ring{hz * h.high / 100, us * 100 / h.high, loud}; };
    // The plate in its horn: one broad note where the wheel turns, narrow ones above that belong to no note.
    Body plate{larger(1060, 450, 1000), larger(1870, 900, 580), larger(2740, 1300, 770), larger(3590, 1500, 1000), larger(5170, 1200, 900)};
    Body relay{{1430, 2600, 300}, {3120, 1800, 400}, {4870, 1100, 300}, {310, 5000, 400}};
    Body screw{{4210, 900, 80}, {6350, 600, 100}};
    std::vector<Fix> out(size_t(samples) * kFine);
    const int64_t clack = kSteps / 500;
    for (int64_t i = 0; i < int64_t(out.size()); ++i)
    {
        const Fix force = part(along(h.force, i), 1000), push = mul(wheel.step(along(h.speed, i)), force);
        Fix v = plate.step(push / 576);
        v += screw.step(mul(mul(wheel.loose(), force), hiss.next()) / 12);
        v = bend(v / 2);
        v += relay.step(i >= clack && i < clack + 24 ? kOne / 24 : 0) / 18; // just before the motor pulls
        out[size_t(i)] = v;
    }
    return out;
}
// One call, half a turn long, and the silence after it. `top`: how many teeth in a second the wheel comes to.
inline std::vector<int16_t> horn_call(int samples, int top, int station)
{
    const int ms = samples / (kRate / 1000) / 2, high = station == 1 ? 80 : 100;
    const auto at = [&](int thousandths) { return ms * thousandths / 1000; };
    const auto teeth = [&](int64_t n) { return n * high * 10; };
    return finish(blow(samples, {{{0, teeth(250)}, {at(120), teeth(430)}, {at(420), teeth(top)}, {at(560), teeth(top - 10)}, {at(850), teeth(470)}, {at(1000), teeth(360)}},
                                 {{0, 0}, {6, 0}, {std::max(14, at(40)), 640}, {at(420), 1000}, {at(850), 820}, {at(960), 120}, {at(1000), 0}},
                                 station == 1 ? 86 : 100}),
                  126, true);
}

// ---- Clicks, switches and relays.

struct Click
{
    int ms, loud;    // thousandths
    int us = 80;     // how long the push is: a short one is bright, a long one dull
    bool rub = false; // not a push but a scrape
};
inline void click(std::vector<Fix> &out, Body body, const std::vector<Click> &clicks)
{
    Hiss hiss;
    for (int64_t i = 0; i < int64_t(out.size()); ++i)
    {
        Fix push = 0;
        for (const Click &c : clicks)
            if (const int64_t from = int64_t(c.ms) * kSteps / 1000, n = std::max<int64_t>(4, int64_t(c.us) * kSteps / 1000000); i >= from && i < from + n)
                push += c.rub ? mul(mul(hiss.next(), sine(uint32_t((i - from) * 0x7FFFFFFF / n))), part(c.loud, 1000)) / 12 : part(c.loud, 1000) / n;
        out[size_t(i)] += body.step(push);
    }
}
// The same click again and again, as a ratchet gives it.
inline void ratchet(std::vector<Click> &out, int from, int to, int each, int loud, int louder, int us)
{
    for (int ms = from; ms < to; ms += each, loud += louder)
        out.push_back({ms, loud, us});
}

inline std::vector<int16_t> make(Id id, int station = 0)
{
    const int samples = kKinds[id].samples;
    std::vector<Fix> fine(size_t(samples) * kFine);
    const Body key{{2380, 3400, 500}, {3910, 2300, 500}, {5930, 1300, 380}, {860, 4200, 350}};          // a small switch
    const Body box{{172, 26000, 1000}, {305, 17000, 900}, {640, 8000, 600}, {1490, 4500, 300}};         // the crate under it
    const Body pliers{{530, 9000, 900}, {1290, 5500, 800}, {7400, 1700, 800}, {9300, 1300, 800}, {11900, 1000, 700}};
    const Body lever{{1180, 60000, 300}, {2030, 45000, 220}, {3340, 28000, 160}, {5210, 14000, 90}};   // a heavy one
    std::vector<Click> high, low;
    switch (id)
    {
    case kAlarm1:
        return horn_call(samples, 640, station);
    case kAlarm2:
        return horn_call(samples, 660, station);
    case kAlarm3:
        return horn_call(samples, 690, station);
    case kAlarm4:
        return horn_call(samples, 720, station);
    case kBell:
    {
        // Two small bells and a hammer between them, twenty strokes a second, no two quite alike. The clock stands on the lid, which
        // rattles with it. The first turns are only there so that all rings already when the wave begins: it goes on without a seam.
        constexpr int kTurns = 3;
        const int size = station == 1 ? 78 : 100;
        const auto bell = [&](int hz) { return Body{{hz * size / 100, 210000, 1000}, {hz * 268 / 100 * size / 100, 80000, 520}, {hz * 481 / 100 * size / 100, 30000, 260}}; };
        std::vector<Click> strokes[2], lid;
        for (int i = 0; i < 20 * kTurns; ++i)
        {
            constexpr int kLoud[] = {1000, 930, 860, 1010, 940, 980, 890, 1030, 960, 900}, kLate[] = {0, 2, 1, 0, 1, 3, 1, 0, 2, 1};
            const int ms = i * 50 + 1 + kLate[i % 10];
            strokes[i % 2].push_back({ms, kLoud[i % 10], 70}), strokes[1 - i % 2].push_back({ms, 90, 200}), lid.push_back({ms, 130, 400});
        }
        std::vector<Fix> all(fine.size() * kTurns);
        click(all, bell(2100), strokes[0]), click(all, bell(2600), strokes[1]), click(all, box, lid);
        return finish({all.end() - std::ptrdiff_t(fine.size()), all.end()}, 126, true, true);
    }
    case kArming:
        // Something is wound up, a switch, wound up again, and a relay that answers. Twice through it, and the station is armed.
        ratchet(high, 8, 250, 27, 420, 35, 60), ratchet(high, 500, 690, 27, 460, 40, 60);
        high.insert(high.end(), {{330, 900}, {343, 420}, {800, 700}, {812, 500}, {836, 300}});
        ratchet(low, 8, 250, 27, 40, 6, 300), ratchet(low, 500, 690, 27, 50, 6, 300);
        low.insert(low.end(), {{330, 260, 350}, {800, 620, 500}, {836, 260, 500}});
        click(fine, key, high), click(fine, box, low);
        return finish(fine, 1900, false);
    case kDisarming:
        // The horn howls beside it all the while. So this is pliers on a steel lid, which ring where the horn has no tones: a nut is
        // turned in three pulls, a wire cut, a plug wrenched out.
        high = {{6, 260, 90000, true}, {30, 420, 35}, {61, 460, 35}, {92, 520, 35}, {150, 260, 80000, true}, {172, 460, 35}, {203, 520, 35}, {234, 600, 35}, {330, 300, 90000, true},
                {352, 500, 35}, {383, 560, 35}, {414, 700, 35}, {520, 1000, 30}, {533, 620, 30}, {640, 360, 110000, true}, {760, 1000, 45}, {786, 640, 40}, {822, 420, 40}};
        low = {{520, 160, 300}, {760, 500, 400}, {786, 200, 300}};
        click(fine, pliers, high), click(fine, box, low);
        return finish(fine, 1250, false);
    case kArmed:
        // A heavy lever goes down and a relay chatters. The alarm begins behind it.
        click(fine, lever, {{6, 1400, 120}, {27, 600, 120}, {214, 360, 100}});
        click(fine, box, {{6, 700, 700}, {27, 420, 500}, {214, 340, 400}});
        click(fine, key, {{2, 460}, {6, 800}, {214, 900}, {246, 600}, {270, 420}});
        return finish(fine, 1300, false);
    case kDisarmed:
        // The current is cut: the wheel runs down until it stands.
        fine = blow(samples, {{{0, 1000000}, {90, 960000}, {420, 640000}, {800, 330000}, {1060, 150000}, {1200, 90000}},
                              {{0, 0}, {4, 0}, {20, 900}, {120, 860}, {480, 700}, {900, 520}, {1120, 300}, {1200, 0}}});
        for (Fix &v : fine)
            v *= 6;
        click(fine, lever, {{4, 500, 120}});
        click(fine, box, {{4, 360, 700}, {1190, 160, 500}});
        click(fine, key, {{4, 500}, {30, 300}, {1190, 200}});
        return finish(fine, 1000, false);
    case kBlast:
    {
        // The game's own explosion is a bang like others. This is what makes it the end of the station: a crack that hurts, and a blow in
        // the chest that sinks. It is short: the game turns all else down for as long as something this loud sounds, and the long roll
        // that follows is its own.
        Hiss hiss;
        Fix bright = 0, dull = 0;
        uint32_t phase = 0;
        for (int64_t i = 0; i < int64_t(fine.size()); ++i)
        {
            const Fix noise = hiss.next();
            bright += mul(noise - bright, part(1, 5)), dull += mul(noise - dull, part(1, 20)); // under 6,000 Hz and 1,500
            phase += turn_of(along({{0, 75000}, {500, 30000}, {3000, 26000}}, i));
            const Fix crack = mul(bright, part(along({{0, 0}, {1, 0}, {2, 1000}, {50, 520}, {160, 160}, {380, 0}}, i), 330)),
                      bang = mul(dull, part(along({{0, 0}, {1, 0}, {3, 1000}, {110, 760}, {340, 300}, {900, 60}, {1400, 0}}, i), 170)),
                      low = mul(bend(mul(sine(phase), kOne * 5 / 4)), part(along({{0, 0}, {8, 620}, {300, 460}, {900, 170}, {1500, 0}}, i), 1000));
            fine[size_t(i)] = mul(crack + bang + low, part(along({{0, 1000}, {300, 1000}, {700, 0}}, i), 1000));
        }
        std::vector<int16_t> out = finish(fine, 3000, false);
        for (int16_t &v : out)
            v = int16_t(v * 9 / 5); // nearly all that a wave can hold
        return out;
    }
    case kSounds:
        break;
    }
    return {};
}

// A file of the game's for a wave, with plain samples in it: the game's mixer reads them as they are. All numbers have their high
// byte first.
inline std::vector<uint8_t> wave_file(std::span<const int16_t> samples)
{
    std::vector<uint8_t> out;
    const auto u16 = [&](uint32_t v) { out.push_back(uint8_t(v >> 8)), out.push_back(uint8_t(v)); };
    const auto u32 = [&](uint32_t v) { u16(v >> 16), u16(v & 0xFFFF); };
    const uint32_t n = uint32_t(samples.size()), bytes = (2 * n + 3) & ~3U;
    u32(0x473B8000);                        // 48,000 as a float
    u32(2), u32(1), u32(n), u32(0), u32(0); // one channel, no points to loop between
    u16(2), u16(0);                         // an effect, for the volume settings, and held in memory
    u32(0);                                 // nothing before
    u32(16 + bytes);                        // the wave
    u32(2U << 24 | uint32_t(kRate)), u32(n), u32(8 + bytes), u32(n);
    for (const int16_t s : samples)
        u16(uint16_t(s));
    if (n & 1)
        u16(0);
    u32(0), u32(0); // nothing after
    return out;
}

inline uint64_t checksum(std::span<const uint8_t> bytes) // FNV-1a
{
    uint64_t h = 0xCBF29CE484222325;
    for (const uint8_t b : bytes)
        h = (h ^ b) * 0x100000001B3;
    return h;
}

} // namespace bf::reborn::rush::sound
