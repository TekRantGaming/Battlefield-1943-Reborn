// What a player feels of a frame (bind_render_feel.h).
#include "bind_render_feel.h"

#include "bf/runtime/log.h"
#include "bind_library_list.h"
#include "bind_record.h"
#include "bind_render.h"
#include "bind_render_begin.h"
#include "reborn_net.h"
#include "renderer/backend/backend.h"
#include "renderer/features/api/feature_switch.h"
#include "renderer/sync/src/thread_name.h"
#include "waited_number.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <ctime>
#endif

namespace bf::app::render
{
namespace
{

using bf::runtime::LogLevel;
using bf::runtime::write_log;
using Clock = std::chrono::steady_clock;

double in_ms(Clock::time_point t)
{
    return std::chrono::duration<double, std::milli>(t.time_since_epoch()).count();
}

double now_ms()
{
    return in_ms(Clock::now());
}

// The processor time of all our threads so far.
double processor_ms()
{
#if defined(_WIN32)
    FILETIME created, ended, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user))
        return 0;
    const auto ticks = [](FILETIME t) { return double(std::uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e4;
#else
    timespec t{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return double(t.tv_sec) * 1e3 + double(t.tv_nsec) / 1e6;
#endif
}

struct Frame
{
    std::atomic<std::uint64_t> number{0}; // that the rest belongs to
    std::atomic<double> waited{0}, looked{0}, begun{0}, swapped{0}, submitted{0}, shown{0}, unserved{0}, ours{0};
    std::atomic<double> front{0}; // how long the frame limit wanted to wait in front of it
};

struct Row
{
    double input, mouse, gap, off, game, ours, card, show;
};

// A frame's moments for the file. All on one clock, but for `waited`.
struct Line
{
    std::uint64_t number;
    int turn, way;
    double waited, looked, begun, swapped, submitted, done, shown, seen, told, unserved, ours;
};

struct Way
{
    std::string name;
    std::vector<std::pair<std::string, std::string>> settings;
    std::vector<Row> rows;
    double ms = 0, processors = 0;
    std::uint64_t frames = 0, seen = 0; // seen: whose time on the screen is the screen's own
};

// The frames whose picture is not with the screen yet are few, so a small ring holds them.
constexpr std::size_t kFrames = 64;

struct Feel
{
    std::array<Frame, kFrames> ring;
    WaitedNumber last; // the number of the last frame that was submitted
    std::atomic<bool> stop{false};
    FeelCalls calls;
    std::vector<Way> ways;
    double from = 0, turn = 60;
    int rounds = 1, measured = 0;
    std::vector<Line> lines;
    std::mutex cards_lock;
    std::vector<std::pair<std::uint64_t, double>> cards; // a frame's number, and the card's own time for it
    std::thread thread;

    Frame &of(std::uint64_t number) { return ring[number % kFrames]; }
    void run();
    void rest(double seconds);
    void apply(const Way &way);
    void measure(Way &way);
    void write_lines();
    // The next frame that was submitted after `seen`, or 0 when `end` has come first.
    std::uint64_t next(std::uint64_t seen, double end);
};

std::atomic<Feel *> g_feel{nullptr};

std::string number_of(double value)
{
    char text[32];
    std::snprintf(text, sizeof(text), value < 10 ? "%.2f" : "%.1f", value);
    return text;
}

// The middle, the middle of the slowest hundredth, and the longest.
std::string spread(std::vector<double> values)
{
    std::sort(values.begin(), values.end());
    const std::size_t n = values.size(), slow = std::max<std::size_t>(1, n / 100);
    const double slowest = std::accumulate(values.end() - std::ptrdiff_t(slow), values.end(), 0.0) / double(slow);
    return number_of(values[n / 2]) + ", slowest 1% " + number_of(slowest) + ", longest " + number_of(values.back());
}

std::vector<std::string> split(const std::string &text, char at)
{
    std::vector<std::string> parts;
    std::istringstream in(text);
    for (std::string part; std::getline(in, part, at);)
        if (!part.empty())
            parts.push_back(part);
    return parts;
}

std::vector<Way> ways_of(const char *text)
{
    std::vector<Way> ways;
    for (const std::string &one : split(text ? text : "as it is", ';'))
    {
        const std::size_t colon = std::min(one.find(':'), one.size());
        Way way;
        way.name = one.substr(0, colon);
        for (const std::string &setting : split(one.substr(std::min(colon + 1, one.size())), ','))
            if (const std::size_t is = setting.find('='); is != std::string::npos)
                way.settings.emplace_back(setting.substr(0, is), setting.substr(is + 1));
        ways.push_back(std::move(way));
    }
    return ways;
}

void Feel::rest(double seconds)
{
    for (const double end = now_ms() + seconds * 1000.0; now_ms() < end && !stop.load();)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

void Feel::apply(const Way &way)
{
    for (const auto &[name, value] : way.settings)
    {
        if (name == "done")
            calls.show_when(std::atoi(value.c_str()));
        else if (name == "calls")
            calls.call_thread(std::atoi(value.c_str()));
        else if (name == "image_fence")
            calls.image_fence(value != "0");
        else if (name == "in_order")
            calls.in_order(value != "0");
        else if (name == "image_first")
            calls.image_first(std::atoi(value.c_str()));
        else if (name == "calls_wait")
        {
            const std::size_t slash = std::min(value.find('/'), value.size());
            const int part = slash < value.size() ? std::atoi(value.c_str() + slash + 1) : 8;
            calls.call_waits(std::uint32_t(std::atoi(value.c_str())), std::uint64_t(std::max(part, 1)) << 10);
        }
        else if (name == "late_card")
            begin_late(std::atoi(value.c_str()));
        else if (name == "follow")
            begin_may_follow(value != "0");
        else if (name == "late_spare")
            begin_spare(std::atoi(std::string(value).c_str()));
        else if (name == "feature") // a switch of the features that is told to go by turns
            bf::render::features::feature_turn().store(value != "0", std::memory_order_relaxed);
        else if (name == "draw_list")
            draw_lists_ours(value == "ours");
        else if (name == "rest") // seconds, between two settings: a row of a menu that is held
            rest(std::strtod(value.c_str(), nullptr));
        else if (name == "same")
            carry_same(value == "1" ? Same::kAgain : value == "check" ? Same::kCheck : Same::kLeftOut);
        else if (!reborn_render().set_setting || !reborn_render().set_setting(name, value))
            write_log(LogLevel::warn, "render: what a player feels: no setting {} = {}", name, value);
    }
}

std::uint64_t Feel::next(std::uint64_t seen, double end)
{
    for (;;)
    {
        const std::uint64_t newest = last.load(std::memory_order_acquire);
        if (stop.load() || now_ms() >= end)
            return 0;
        if (newest > seen)
            return newest - seen > kFrames / 2 ? newest : seen + 1; // too late for the ones between
        last.wait(newest);
    }
}

void Feel::measure(Way &way)
{
    const double begin = now_ms(), end = begin + turn * 1000.0, processors = processor_ms();
    const std::uint64_t first = last.load(std::memory_order_acquire);
    const std::size_t rows_before = way.rows.size();
    double before = 0, looked_before = 0, front = 0;
    std::uint64_t before_number = 0, known = 0, waits = 0;
    for (std::uint64_t number = first; (number = next(number, end));)
    {
        Frame &f = of(number);
        if (f.number.load(std::memory_order_acquire) != number)
            continue;
        constexpr std::chrono::milliseconds kLongest{500}; // a line of pictures on a slow screen
        const double done = begin_done(number, kLongest);
        if (!done)
            continue;
        while (!f.shown.load() && now_ms() < done + 100 && !stop.load())
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        const double shown = f.shown.load(), begun = f.begun.load(), swapped = f.swapped.load();
        const double submitted = f.submitted.load(), looked = f.looked.load();
        const double on_screen = shown ? begin_seen(number, kLongest) : 0;
        const bool seen = on_screen > 0;
        const double seen_at = seen ? on_screen : std::max(done, shown);
        if (!shown || !begun || !looked || f.number.load(std::memory_order_acquire) != number)
            continue;
        way.seen += seen;
        const double wanted = f.front.load();
        ++known;
        waits += wanted > 0.2; // less is not waited (frame_beat.cpp)
        front += wanted > 0.2 ? wanted : 0.0;
        lines.push_back({number, measured, int(&way - ways.data()), f.waited.load(), looked, begun, swapped, submitted, done,
                         shown, seen_at, seen ? begin_told(number) : seen_at, f.unserved.load(), f.ours.load()});
        if (before && before_number + 1 == number)
            way.rows.push_back({seen_at - begun, seen_at - looked, seen_at - before,
                                std::abs((seen_at - before) - (looked - looked_before)), swapped - begun,
                                submitted - swapped, done - submitted, seen_at - done});
        before = seen_at;
        looked_before = looked;
        before_number = number;
    }
    const double took = now_ms() - begin;
    const std::uint64_t frames = last.load(std::memory_order_acquire) - first;
    way.ms += took;
    way.processors += processor_ms() - processors;
    way.frames += frames;
    // Each turn by itself, so that the noise of the PC can be told from the ways.
    if (way.rows.size() > rows_before)
    {
        const auto turn_of = [&](double Row::*part) {
            std::vector<double> values;
            for (std::size_t i = rows_before; i < way.rows.size(); ++i)
                values.push_back(way.rows[i].*part);
            return spread(std::move(values));
        };
        write_log(LogLevel::info,
                  "render: a turn of {}: {} frames a second; ms from the input to the picture {}; between two pictures {}; "
                  "the limit waited in front of {} of {} frames, {} ms for each of these",
                  way.name, number_of(double(frames) * 1000.0 / took), turn_of(&Row::input), turn_of(&Row::gap), waits, known,
                  number_of(waits ? front / double(waits) : 0.0));
    }
}

void Feel::write_lines()
{
    const std::string path = beside_log("render-feel.csv");
    std::FILE *const file = std::fopen(path.c_str(), "wb");
    if (!file)
        return;
    std::fprintf(file, "turn,way,number,waited,looked,begun,swapped,submitted,done,shown,seen,card,told,unserved,ours\n");
    std::lock_guard<std::mutex> hold(cards_lock);
    const double zero = lines.empty() ? 0.0 : lines.front().begun;
    std::size_t at = 0; // both lists rise
    for (const Line &l : lines)
    {
        while (at < cards.size() && cards[at].first < l.number)
            ++at;
        const double card = at < cards.size() && cards[at].first == l.number ? cards[at].second : 0.0;
        std::fprintf(file, "%d,%s,%llu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n", l.turn,
                     ways[std::size_t(l.way)].name.c_str(), static_cast<unsigned long long>(l.number), l.waited,
                     l.looked - zero, l.begun - zero, l.swapped - zero, l.submitted - zero, l.done - zero, l.shown - zero,
                     l.seen - zero, card, l.told - zero, l.unserved, l.ours);
    }
    std::fclose(file);
}

void Feel::run()
{
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); // it sleeps, and must wake up in time
#endif
    rest(from);
    // A second between two turns. Each begins by the clock, so that a player whom a script moves with the same period does
    // the same in all of them.
    const double start = now_ms();
    for (int round = 0; round < rounds && !stop.load(); ++round)
    {
        for (Way &way : ways)
        {
            apply(way);
            rest((start - now_ms()) / 1000.0 + double(measured) * (turn + 1.0) + 1.0);
            if (stop.load())
                break;
            measure(way);
            ++measured;
        }
    }
    // What there is when the program ends before the last round is told too.
    if (const int all = rounds * int(ways.size()); measured < all)
        write_log(LogLevel::warn, "render: what a player feels: the program ended after {} of {} turns", measured, all);
    if (!measured)
        return;
    write_lines();
    if (!stop.load())
        apply(ways.front());
    for (const Way &way : ways)
    {
        if (way.rows.size() < 100)
        {
            write_log(LogLevel::warn, "render: what a player feels, {}: only {} frames were seen", way.name,
                      way.rows.size());
            continue;
        }
        const auto all = [&](double Row::*part) {
            std::vector<double> values(way.rows.size());
            std::transform(way.rows.begin(), way.rows.end(), values.begin(), [&](const Row &r) { return r.*part; });
            return values;
        };
        const auto mean = [&](double Row::*part) {
            const std::vector<double> values = all(part);
            return number_of(std::accumulate(values.begin(), values.end(), 0.0) / double(values.size()));
        };
        write_log(LogLevel::info,
                  "render: what a player feels, {}: {} frames a second, {} ms of the processors a frame; ms from the "
                  "input to the picture {}; from the mouse {}; between two pictures {}; what moves is off by {}; of a "
                  "frame on average the game {}, our thread {}, the card {}, the screen {} ({}% by the screen's own "
                  "time)",
                  way.name, number_of(double(way.frames) * 1000.0 / way.ms),
                  number_of(way.processors / double(std::max<std::uint64_t>(way.frames, 1))), spread(all(&Row::input)),
                  spread(all(&Row::mouse)), spread(all(&Row::gap)), spread(all(&Row::off)), mean(&Row::game),
                  mean(&Row::ours), mean(&Row::card), mean(&Row::show), way.seen * 100 / way.rows.size());
    }
}

} // namespace

void feel_start(FeelCalls calls)
{
    const char *const asked = std::getenv("BF_RENDER_FEEL");
    if (!asked || g_feel.load())
        return;
    Feel &feel = *new Feel; // to the end of the process
    const std::vector<std::string> numbers = split(asked, ',');
    const auto at = [&](std::size_t i, double other) {
        return i < numbers.size() ? std::strtod(numbers[i].c_str(), nullptr) : other;
    };
    feel.from = at(0, 0);
    feel.turn = at(1, 60);
    feel.rounds = int(at(2, 1));
    feel.ways = ways_of(std::getenv("BF_RENDER_FEEL_WAYS"));
    feel.calls = std::move(calls);
    begin_noted();
    g_feel.store(&feel);
    feel.thread = std::thread([&feel] {
        name_this_thread("BF Feel");
        feel.run();
    });
}

void feel_stop()
{
    Feel *const feel = g_feel.exchange(nullptr);
    if (!feel)
        return;
    feel->stop.store(true);
    feel->last.add_one(); // it may wait for a frame
    feel->thread.join();
}

bool feel_measures()
{
    return g_feel.load(std::memory_order_relaxed) != nullptr;
}

void feel_limit(std::uint64_t number, std::chrono::steady_clock::time_point until)
{
    Feel *const feel = g_feel.load(std::memory_order_acquire);
    if (!feel)
        return;
    const auto now = std::chrono::steady_clock::now();
    feel->of(number).front.store(until > now ? std::chrono::duration<double, std::milli>(until - now).count() : 0.0);
}

void feel_begins(std::uint64_t number, bool looked, double waited)
{
    if (Feel *const feel = g_feel.load(std::memory_order_acquire))
    {
        Frame &f = feel->of(number);
        const Frame &prior = feel->of(number - 1);
        const double now = now_ms();
        f.number.store(number, std::memory_order_release);
        f.shown.store(0);
        f.swapped.store(0);
        f.waited.store(waited);
        f.begun.store(now);
        f.looked.store(looked ? now : prior.number.load() == number - 1 ? prior.swapped.load() : 0);
    }
}

void feel_swapped(std::uint64_t number)
{
    if (Feel *const feel = g_feel.load(std::memory_order_acquire))
        feel->of(number).swapped.store(now_ms());
}

void feel_submitted(std::uint64_t number)
{
    if (Feel *const feel = g_feel.load(std::memory_order_acquire))
    {
        Frame &f = feel->of(number);
        f.submitted.store(now_ms());
        feel->last.store(number);
    }
}

void feel_shown(std::uint64_t number, Clock::time_point at)
{
    if (Feel *const feel = g_feel.load(std::memory_order_acquire))
        feel->of(number).shown.store(in_ms(at));
}

void feel_unserved(std::uint64_t number, double ms)
{
    if (Feel *const feel = g_feel.load(std::memory_order_acquire))
        feel->of(number).unserved.store(ms);
}

void feel_ours(std::uint64_t number, double ms)
{
    if (Feel *const feel = g_feel.load(std::memory_order_acquire))
        feel->of(number).ours.store(ms);
}

void feel_card(std::uint64_t number, double ms)
{
    if (Feel *const feel = g_feel.load(std::memory_order_acquire))
    {
        std::lock_guard<std::mutex> hold(feel->cards_lock);
        feel->cards.emplace_back(number, ms);
    }
}

} // namespace bf::app::render
