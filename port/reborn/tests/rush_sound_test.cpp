// What a station of Rush sounds like (rush_sound.h): the waves, the same to the last bit on every PC, and when each is heard.
#include <cstdio>
#include <set>

#include <bf/reborn/rush_sound.h>

using namespace bf::reborn::rush;
using namespace bf::reborn::rush::sound;

namespace
{
int checks = 0, failed = 0;
void check(bool ok, const std::string &what)
{
    ++checks;
    if (!ok)
        ++failed, std::printf("FAILED: %s\n", what.c_str());
}

using Wave = std::vector<int16_t>;
double at(int ms) { return double(ms) * kRate / 1000; }
// How strong one tone is in the 60 ms around a point.
double tone(const Wave &w, int ms, double hz)
{
    const size_t from = size_t(at(ms) - at(30)), n = size_t(at(60));
    const double turn = 2 * 3.14159265358979 * hz / kRate;
    double re = 0, im = 0;
    for (size_t i = 0; i < n; ++i)
    {
        const double soft = .5 - .5 * std::cos(2 * 3.14159265358979 * double(i) / double(n)), v = w[from + i] * soft;
        re += v * std::cos(turn * double(i)), im += v * std::sin(turn * double(i));
    }
    return std::sqrt(re * re + im * im);
}
double strongest(const Wave &w, int ms, double from, double to)
{
    double best = from, most = 0;
    for (double hz = from; hz <= to; hz += 5)
        if (const double v = tone(w, ms, hz); v > most)
            most = v, best = hz;
    return best;
}
double level(const Wave &w, size_t from, size_t to)
{
    double sum = 0;
    for (size_t i = from; i < to; ++i)
        sum += double(w[i]) * w[i];
    return 20 * std::log10(std::max(1e-9, std::sqrt(sum / double(to - from)) / 32768));
}
bool near(double a, double b, double by) { return std::abs(a - b) <= by; }

// How often a sound swells in a second: the strongest beat of its loudness, taken every five milliseconds, between two numbers.
double beat(const Wave &w, double from, double to)
{
    std::vector<double> loud;
    for (size_t i = 0; i + 240 <= w.size(); i += 240)
        loud.push_back(std::pow(10, level(w, i, i + 240) / 20));
    double mean = 0, best = 0, most = 0;
    for (const double v : loud)
        mean += v / double(loud.size());
    for (double hz = from; hz <= to; hz += .05)
    {
        double re = 0, im = 0;
        for (size_t i = 0; i < loud.size(); ++i)
            re += (loud[i] - mean) * std::cos(2 * 3.14159265358979 * hz * double(i) / 200), im += (loud[i] - mean) * std::sin(2 * 3.14159265358979 * hz * double(i) / 200);
        if (const double v = std::hypot(re, im); v > most)
            most = v, best = hz;
    }
    return best;
}

void waves()
{
    // Whoever changes a sound on purpose writes the new numbers here, and counts up kRecipe in rush_sound.h.
    constexpr uint64_t kSums[kSounds][2] = {{0x383B0E3997949D27, 0x082BB7B65E5ADED1}, {0x5987EC720241875F, 0x9B1C1A0DB9E42030}, {0xF727D647501F7098, 0x56C28D8AFDDF2C2C},
                                            {0x330F56CA560147AB, 0xEBACEE16E38E7DE0}, {0x6C0BB709F3628114, 0x759328B92026E110}, {0x269EB8E961BEF854}, {0x92B8725E7EBC508C},
                                            {0xA6ECCB850E6B8591}, {0x758FD0EA5C4DD13D}, {0x379A8F5320890E67}};
    std::array<std::array<Wave, 2>, kSounds> all;
    std::set<std::string> names;
    for (size_t i = 0; i < kSounds; ++i)
        for (int station = 0; station < stations(Id(i)); ++station)
        {
            const Kind &k = kKinds[i];
            const std::string of = std::string(k.name) + (station ? " of B: " : ": ");
            const Wave &w = all[i][size_t(station)] = make(Id(i), station);
            check(names.insert(template_name(Id(i), station)).second && names.insert(wave_name(Id(i), station)).second, of + "its own name");
            check(int(w.size()) == k.samples, of + "its length");
            if (int(w.size()) != k.samples)
                continue;
            int most = 0;
            for (const int16_t s : w)
                most = std::max(most, std::abs(int(s)));
            check(most > 12000 && most < 30000, of + "loud, with room above: " + std::to_string(most));
            // It begins and ends in silence, so nothing clicks where a loop starts again. The bell alone rings on over its seam: the
            // step there is no larger than those inside.
            if (Id(i) != kBell)
                check(std::abs(w.front()) < 40 && std::all_of(w.end() - 480, w.end(), [](int16_t s) { return s == 0; }), of + "silent at both ends");
            else
            {
                int step = 0;
                for (size_t n = 1; n < w.size(); ++n)
                    step = std::max(step, std::abs(w[n] - w[n - 1]));
                check(std::abs(w.front() - w.back()) <= step, of + "no jump at its seam");
            }
            if (k.rest)
                check(level(w, size_t(at(k.rest)), w.size()) < -45, of + "silent between two turns");
            const std::vector<uint8_t> file = wave_file(w);
            char sum[32];
            std::snprintf(sum, sizeof sum, "0x%016llX", (unsigned long long)checksum(file));
            check(checksum(file) == kSums[i][station], of + "the same bytes on every PC, not " + sum);
            // Both sizes in the file count to its end: what comes before the wave, the wave, and eight bytes after it.
            const auto u32 = [&](size_t from) { return size_t(file[from]) << 24 | size_t(file[from + 1]) << 16 | size_t(file[from + 2]) << 8 | file[from + 3]; };
            check(file.size() == 36 + u32(32) + 8 && u32(12) == w.size() && u32(44) == 8 + 2 * w.size(), of + "the file's own numbers");
            check(int16_t(file[52 + 2 * 9000] << 8 | file[53 + 2 * 9000]) == w[9000], of + "its samples");
        }

    // The horn is cranked by hand: each call climbs to its top and falls back to where it began, then it is silent for as long. It
    // never glides on from one call to the next, and only the calls come faster, in steps.
    const auto climb = [](const Wave &w, int samples, int thousandths, double from, double to) { return strongest(w, samples / 96 * thousandths / 1000, from, to); };
    for (int station = 0; station < 2; ++station)
        for (int id = kAlarm1; id <= kAlarm4; ++id)
        {
            const Wave &w = all[size_t(id)][size_t(station)];
            const Kind &k = kKinds[size_t(id)];
            const std::string of = std::string(k.name) + (station ? " of B: " : ": ");
            check(near(level(w, 0, w.size()), -18, .3), of + "as loud as it should be");
            check(level(w, 0, size_t(k.samples / 2)) > level(w, size_t(k.samples / 2), w.size()) + 20, of + "half a turn of sound, half of silence");
            if (id == kAlarm4)
                continue; // too short a call for the ruler below
            const double top = climb(w, k.samples, 500, 300, 900), low = climb(w, k.samples, 880, 300, 560);
            check(near(top, (id == kAlarm1 ? 640 : id == kAlarm2 ? 660 : 690) * (station ? .8 : 1), 30), of + "it climbs to its top, not to " + std::to_string(top));
            check(low < top - 60, of + "and falls again, to " + std::to_string(low));
        }
    check(kKinds[kAlarm2].samples * 4 == kKinds[kAlarm1].samples * 3 && kKinds[kAlarm3].samples * 2 == kKinds[kAlarm1].samples && kKinds[kAlarm4].samples * 10 == kKinds[kAlarm1].samples * 3,
          "the calls come faster in steps");
    for (int station = 0; station < 2; ++station)
    {
        const Wave &w = all[kBell][size_t(station)];
        check(near(beat(w, 12, 30), 20, 1), "the clock's hammer strikes twenty times a second");
        check(near(level(w, 0, w.size()), -18, .3), "the bell is as loud as the horn");
        check(strongest(w, 500, 1000, 3000) > (station ? 1500 : 1900), "and rings above it");
    }
    // The hand that disarms is heard beside the horn: it rings where that has little.
    for (const double hz : {530.0, 9300.0})
        for (int id = kAlarm1; id <= kAlarm3; ++id)
            check(tone(all[kDisarming][0], 540, hz) > 2 * tone(all[size_t(id)][0], kKinds[size_t(id)].samples / 96 / 2, hz), std::string("the hand that disarms rings at ") + std::to_string(int(hz)) + " Hz, beside " + kKinds[size_t(id)].name);
    // The blast is as strong as a wave can be, and short: the game turns all else down while it sounds.
    const Wave &blast = all[kBlast][0];
    check(near(level(blast, 0, size_t(at(100))), -3.5, 1) && level(blast, 0, size_t(at(300))) > level(blast, size_t(at(600)), blast.size()) + 12 && blast.size() < size_t(at(800)),
          "the blast is one hard blow and over at once");
    check(blows(0) == 3 && blows(39) == 3 && blows(89) == 2 && blows(149) == 1 && blows(150) == 0 && blows(1000) == 0, "it is for those who fight for the base");
}

void stages()
{
    check(alarm_of(1000) == kAlarm1 && alarm_of(18.1F) == kAlarm1 && alarm_of(18) == kAlarm2 && alarm_of(9.1F) == kAlarm2 && alarm_of(9) == kAlarm3 && alarm_of(4.1F) == kAlarm3 && alarm_of(4) == kAlarm4 && alarm_of(0) == kAlarm4,
          "the alarm goes by the seconds left");
    // A whole fuse as a player's game hears it, 30 looks a second, and the state is never quite in step with them.
    for (const double fuse : {30.0, 30.27, 20.0, 45.13, 12.8, 6.8, 3.0})
    {
        const std::string of = std::to_string(fuse) + " s: ";
        Id playing = kSounds, bell = kSounds;
        double since = 0, rung = 0;
        std::vector<std::pair<Id, double>> heard;
        for (double t = 0; t < fuse; t += 1 / 30.0)
        {
            State s;
            s.on = true;
            s.station[0].is = Is::kArmed, s.station[0].left = float(fuse - t + (int(t * 7) % 3) * .03);
            const Heard want = heard_at(s, 0, playing);
            if (want.bell != bell)
                check(want.bell == kBell, of + "the clock never falls silent again"), bell = want.bell, rung = fuse - t;
            if (want.alarm == playing || (playing != kSounds && !between_turns(playing, t - since)))
                continue;
            if (playing != kSounds)
                check(near((t - since) / seconds_of(playing), std::ceil((t - since) / seconds_of(playing)), .5), of + "a change where the horn is silent");
            playing = want.alarm, since = t, heard.push_back({want.alarm, fuse - t});
        }
        const size_t first = fuse > 18.5 ? 0 : fuse > 9.5 ? 1 : fuse > 4.5 ? 2 : 3;
        check(heard.size() == 4 - first, of + "each pace once, none again: " + std::to_string(heard.size()));
        for (size_t i = 0; i < heard.size(); ++i)
            check(heard[i].first == Id(first + i) && (i == 0 || near(heard[i].second, kPaces[heard[i].first], .7)), of + "each in its time");
        check(bell == kBell && near(rung, std::min(fuse, double(kRings)), .1), of + "the clock rings for the last seconds");
    }
    check(alarm_after(kAlarm4, 30) == kAlarm1 && alarm_after(kAlarm2, 29) == kAlarm1, "armed again, it begins again");

    // Two horns at the same pace answer each other: the second one waits until the first is silent, and calls while it is.
    for (int id = kAlarm1; id <= kAlarm4; ++id)
    {
        const double turn = seconds_of(Id(id));
        for (int k = 0; k < 100; ++k)
            if (const double s = turn * k / 100; may_begin(Id(id), Id(id), s))
                check(s >= turn / 2 && s + turn / 2 <= turn * 1.16, "the other horn begins when the first is silent");
        check(may_begin(Id(id), Id(id), turn * 7.55) && !may_begin(Id(id), Id(id), turn * 7.2) && may_begin(Id(id), kArming, 0) && may_begin(Id(id), Id(id == kAlarm1 ? kAlarm2 : kAlarm1), 0), "and at another pace it waits for nothing");
    }

    State s;
    s.on = true;
    const auto is = [&](Id alarm, Id hand) { const Heard h = heard_at(s, 0); return h.alarm == alarm && h.hand == hand; };
    check(is(kSounds, kSounds), "a station that nobody touches is silent");
    s.station[0].done = .3F;
    check(is(kSounds, kArming), "a hand arms it");
    s.station[0].is = Is::kArmed, s.station[0].left = 20;
    check(is(kAlarm1, kDisarming), "a hand disarms it, and the alarm goes on");
    check(heard_at(s, 0).bell == kSounds, "the clock does not ring yet");
    s.station[0].left = 5;
    check(heard_at(s, 0).alarm == kAlarm3 && heard_at(s, 0).bell == kBell, "and now it does, beside the horn");
    s.winner = 1;
    check(is(kSounds, kSounds) && heard_at(s, 0).bell == kSounds, "the round is over");
    s.winner = 0, s.station[0].is = Is::kBlown;
    check(is(kSounds, kSounds), "it is blown up");
    s.station[0].is = Is::kArmed, s.on = false;
    check(is(kSounds, kSounds), "another mode");
}

void news()
{
    const auto told = [](std::initializer_list<int> ids) {
        State s;
        for (const int id : ids)
            s.told.push_back({uint16_t(id), {What::kBlown, 0, id % 2, "", 0, 1}});
        return s;
    };
    News n;
    check(n.next(told({7, 8})).empty(), "who joins late hears nothing of what is over");
    check(n.next(told({7, 8})).empty() && n.next(told({7, 8, 9})).size() == 1 && n.next(told({7, 8, 9})).empty(), "each is heard once");
    check(n.next(told({8, 9, 10, 11})).size() == 2 && n.next(told({9, 10, 11, 65535})).size() == 1 && n.next(told({10, 11, 65535, 1})).size() == 1, "two at once, and round the end of the count");
    n.forget();
    check(n.next(told({11, 65535, 1, 2})).empty(), "and in the next round it begins anew");
    News first;
    check(first.next(State{}).empty() && first.next(told({1})).size() == 1, "the first of all is heard");
}
} // namespace

int main()
{
    waves(), stages(), news();
    std::printf("rush sound: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
