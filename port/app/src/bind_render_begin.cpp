// The game's frames begin late while the graphics card or the screen is the limit (bind_render_begin.h).
#include "bind_render_begin.h"

#include "bind_render.h"
#include "bind_render_refresh.h"
#include "renderer/backend/backend.h"
#include "renderer/sync/src/late_begin.h"
#include "renderer/sync/src/moment_wait.h"
#include "renderer/sync/src/thread_name.h"
#include "renderer/sync/src/timeline.h"
#include "waited_number.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

#include <bf/runtime/log.h>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace bf::app::render
{
namespace
{

using Clock = std::chrono::steady_clock;

// More pictures than any driver holds in line: they may be there when nobody watched it.
constexpr std::uint32_t kLine = 8;

double in_ms(Clock::time_point t)
{
    return std::chrono::duration<double, std::milli>(t.time_since_epoch()).count();
}

Clock::time_point moment_of(double ms)
{
    return Clock::time_point(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(ms)));
}

struct Begin
{
    bf::render::backend::Device *device = nullptr;
    void *window = nullptr;
    std::function<bool(std::uint64_t, std::chrono::milliseconds)> seen;
    bool never_tells = false;       // for a test: as if the driver said nothing of the screen
    std::atomic<bool> tells{false}; // it says when a picture is on the screen
    std::atomic<bool> beats{false}; // it does not, and the system says when the screen refreshes
    bf::sync::LateBegin rule;
    std::atomic<int> for_whom{0}; // BF_RENDER_LATE_BEGIN
    std::atomic<bool> paced{false}, stop{false};
    // The points of the frames that are on their way. With V-Sync some drivers have seven pictures in line.
    static constexpr std::size_t kFrames = 32;
    std::array<std::atomic<std::uint64_t>, kFrames> points{};
    // The number of the last frame, for each of the two threads. The one for the screen is told only what it has to look at.
    WaitedNumber last, last_shown;
    std::thread card, screen;
    bf::sync::ScreenClock clock; // for a frame limit that stands in for V-Sync
    std::atomic<bool> follows{false}, may_follow{true};
    double hertz = 0; // our drawing thread: the screen's
    double planned = 0; // the game's thread: when the wait in front of the next frame was to end, 0 without one
    bool was_late = false; // and whether the last frame began late, or could have
    bf::sync::MomentWait wait;
    std::atomic<std::uint64_t> waits_for{0}; // the frame that the game waits in front of
    std::atomic<double> waits_until{0};      // and until when, 0 while it does not
    std::atomic<double> waits_limit{0};      // no sooner than this, for the frame limit
    std::atomic<double> others{0};           // the longest time of our thread or the card for a frame since the game asked
    std::mutex lock; // of the times
    BeginTimes times;
    // For the clock of a test.
    struct Note
    {
        std::uint64_t number = 0;
        double done = 0, seen = 0; // 0: not known yet, -1: nobody will know
        double told = 0;           // when the driver said that it is seen
    };
    std::atomic<bool> noted{false};
    std::array<Note, 64> notes;
    std::mutex notes_lock;
    std::condition_variable note_came;

    void took(double ms)
    {
        for (double most = others.load(std::memory_order_relaxed); ms > most;)
            if (others.compare_exchange_weak(most, ms, std::memory_order_relaxed))
                break;
    }
    bool screen_counts() const
    {
        return (tells.load(std::memory_order_relaxed) || beats.load(std::memory_order_relaxed)) && wants_screen();
    }
    bool wants_screen() const
    {
        return paced.load(std::memory_order_relaxed) && for_whom.load(std::memory_order_relaxed) > 1;
    }
    std::uint64_t next(WaitedNumber &newest, std::uint64_t number);
    void hear_card();
    void hear_screen();
    void hear_refresh();
    void note(std::uint64_t number, double Note::*what, double at);
    double noted_at(std::uint64_t number, double Note::*what, std::chrono::milliseconds patience);
    // The rule has heard something new: the game waits no longer than it says now.
    void heard();
    double begins(double now) const
    {
        return std::max(rule.begins(waits_for.load(std::memory_order_relaxed), now, screen_counts()),
                        waits_limit.load(std::memory_order_relaxed));
    }
};

std::atomic<Begin *> g_begin{nullptr}; // never destroyed

Begin *begin_on()
{
    Begin *const b = g_begin.load(std::memory_order_acquire);
    // A test that notes what the threads do wants to know when the card was through too.
    return b && (b->for_whom.load(std::memory_order_relaxed) || b->noted.load(std::memory_order_relaxed) ||
                 b->follows.load(std::memory_order_relaxed) || bf::sync::timeline_on())
               ? b
               : nullptr;
}

// The frame behind `number`, as soon as there is one, one after the other, so that none is missed. 0: the end.
std::uint64_t Begin::next(WaitedNumber &newest, std::uint64_t number)
{
    for (;;)
    {
        const std::uint64_t is = newest.load(std::memory_order_acquire);
        if (stop.load())
            return 0;
        if (is > number)
            return is - number > kFrames / 2 ? is : number + 1; // too late for the ones between
        newest.wait(is);
    }
}

// Sleeps until the card is through with a frame, and tells the rule when that was.
void Begin::hear_card()
{
    for (std::uint64_t number = 0; (number = next(last, number));)
    {
        const std::uint64_t point = points[number % kFrames].load(std::memory_order_relaxed);
        if (!point || !device->graphics.wait(point))
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10)); // a frame that failed, or the device is lost
            continue;
        }
        const double at = in_ms(Clock::now());
        rule.done(number, at);
        if (follows.load(std::memory_order_relaxed))
            clock.done(number, at);
        heard();
        bf::sync::timeline_add(bf::sync::Moment::kCard, bf::sync::timeline_now(), number);
        note(number, &Note::done, at);
    }
}

// The same for the screen. A thread of its own: with V-Sync the card is through with some frames before the screen shows the
// one before them, and the rule must hear of it then.
void Begin::hear_screen()
{
    constexpr std::chrono::milliseconds kLongest{60}; // a picture that nobody sees must not hold up the ones behind it
    for (std::uint64_t number = 0; (number = next(last_shown, number));)
    {
        const bool came = seen(number, kLongest);
        double at = in_ms(Clock::now());
        note(number, &Note::told, at);
        if (came && follows.load(std::memory_order_relaxed))
            clock.shown(number, at);
        // When the word of one picture comes late, NVIDIA's driver gives the next one's with it, which the card may still be
        // working on. No screen has that one: it comes with the refresh behind its end.
        if (const std::uint64_t point = points[number % kFrames].load(std::memory_order_relaxed);
            came && point && !device->graphics.passed(point) && device->graphics.wait(point))
            at = rule.refresh_after(in_ms(Clock::now()));
        if (came && tells.load(std::memory_order_relaxed) && wants_screen())
        {
            rule.shown(number, at);
            heard();
        }
        note(number, &Note::seen, came ? at : -1);
    }
}

// Where the driver does not say when a picture is on the screen: each refresh, as the system tells it.
void Begin::hear_refresh()
{
    ScreenRefresh refreshes(window);
    while (!stop.load())
    {
        if (tells.load(std::memory_order_relaxed) || !wants_screen() || !refreshes.next())
        {
            beats.store(false);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        rule.refreshed(in_ms(Clock::now()));
        if (!beats.exchange(true))
            rule.line(kLine);
    }
}

void Begin::note(std::uint64_t number, double Note::*what, double at)
{
    if (!noted.load(std::memory_order_relaxed))
        return;
    {
        std::lock_guard<std::mutex> hold(notes_lock);
        Note &one = notes[number % notes.size()];
        if (one.number < number)
            one = {number, 0, 0};
        if (one.number == number)
            one.*what = at;
    }
    note_came.notify_all();
}

double Begin::noted_at(std::uint64_t number, double Note::*what, std::chrono::milliseconds patience)
{
    std::unique_lock<std::mutex> hold(notes_lock);
    const Note &one = notes[number % notes.size()];
    note_came.wait_for(hold, patience, [&] { return one.number > number || (one.number == number && one.*what != 0); });
    return one.number == number ? std::max(0.0, one.*what) : 0.0;
}

void Begin::heard()
{
    constexpr double kSoonerMs = 0.2; // less is not worth waking the game for
    const double until = waits_until.load(std::memory_order_acquire);
    if (until > 0 && begins(in_ms(Clock::now())) < until - kSoonerMs)
        wait.wake();
}

} // namespace

int late_begin_default(int driver)
{
#if defined(_WIN32)
    // Under Wine the system is another one, whatever the driver.
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    return driver == VK_DRIVER_ID_NVIDIA_PROPRIETARY && !wine ? 1 : 0;
#else
    // Mesa's for AMD, played on a ROG Ally (docs/r2d/core.md, "Which cards have it").
    return driver == VK_DRIVER_ID_MESA_RADV ? 1 : 0;
#endif
}

constexpr int kForTheLimitToo = 3;

// BF_RENDER_LATE_SPARE, as bind_render_begin.h has it: so many whole refreshes in hand, at least and at most.
static std::pair<std::uint32_t, std::uint32_t> in_hand(int how)
{
    const auto least = std::uint32_t(how >= 10 ? how % 10 : 0);
    return {least, how == 2 || how >= 20 ? bf::sync::LateBegin::kMoreMost : least};
}

static void keep_in_hand(bf::sync::LateBegin &rule, int how)
{
    const auto [least, most] = in_hand(how);
    rule.keep(how != 0, least, most);
}

void begin_start(bf::render::backend::Device &device, void *window,
                 std::function<bool(std::uint64_t, std::chrono::milliseconds)> seen)
{
    const char *const wanted = std::getenv("BF_RENDER_LATE_BEGIN");
    if (g_begin.load())
        return;
    Begin &b = *new Begin;
    b.device = &device;
    b.window = window;
    b.seen = std::move(seen);
    const char *const tells = std::getenv("BF_RENDER_SCREEN_TELLS");
    b.never_tells = tells && *tells == '0';
    const int for_whom = wanted ? std::atoi(wanted) : late_begin_default(device.driver_id);
    b.for_whom.store(for_whom);
    constexpr const char *kFor[] = {"never", "while the card is the limit", "for the card and the screen",
                                    "for the card, the screen and the frame limit"};
    bf::runtime::log_message(bf::runtime::LogLevel::info, "render: a frame begins late: {}{}",
                             {kFor[std::clamp(for_whom, 0, kForTheLimitToo)], wanted ? ", as BF_RENDER_LATE_BEGIN says" : ""});
    // The frame limit waits in front of the frame (frame_beat::Ways::limit_behind), on every PC: it needs nothing of the card,
    // and where a frame takes nearly as long as the limit gives it, it waits for none by itself. With V-Sync it counts where the
    // limit's time for a frame is no whole number of refreshes, or where the value above is less than 3.
    const char *const front = std::getenv("BF_RENDER_LIMIT_FRONT");
    const bool in_front = !(front && *front == '0');
    if (const RebornRender &reborn = reborn_render(); in_front && reborn.set_setting && reborn.set_setting("limit_behind", "1"))
        bf::runtime::log_message(bf::runtime::LogLevel::info, "render: the frame limit waits in front of the frame", {});
    else if (!in_front)
        bf::runtime::log_message(bf::runtime::LogLevel::info, "render: the frame limit waits behind the frame, as BF_RENDER_LIMIT_FRONT says", {});
    const char *const spare = std::getenv("BF_RENDER_LATE_SPARE");
    keep_in_hand(b.rule, spare && *spare ? std::atoi(spare) : 2);
    if (spare && *spare)
        bf::runtime::log_message(bf::runtime::LogLevel::info, "render: refreshes in hand with V-Sync: {}, and up to {} where pictures are lost, as BF_RENDER_LATE_SPARE says",
                                 {in_hand(std::atoi(spare)).first, in_hand(std::atoi(spare)).second});
    if (const char *const follow = std::getenv("BF_RENDER_FOLLOW_SCREEN"); follow && *follow == '0')
        b.may_follow.store(false);
    const auto listener = [&b](const char *name, void (Begin::*hear)()) {
        return std::thread([&b, name, hear] {
            bf::name_this_thread(name);
#if defined(_WIN32)
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); // it sleeps, and must wake up in time
#endif
            (b.*hear)();
        });
    };
    b.card = listener("BF Card", &Begin::hear_card);
    b.screen = listener("BF Screen", &Begin::hear_screen);
#if defined(_WIN32)
    // A screen that is switched off may hold the thread for ever, so nobody waits for its end.
    const bool may_count = b.for_whom.load() > 1 || std::getenv("BF_RENDER_FEEL");
    if (may_count && (b.never_tells || !device.features.present_wait || device.features.present_wait_2))
        listener("BF Refresh", &Begin::hear_refresh).detach();
#endif
    g_begin.store(&b, std::memory_order_release);
}

void begin_stop()
{
    Begin *const b = g_begin.exchange(nullptr);
    if (!b)
        return;
    b->stop.store(true);
    b->last.add_one();
    b->last_shown.add_one();
    b->card.join();
    b->screen.join();
}

void begin_late(int for_whom)
{
    if (Begin *const b = g_begin.load(std::memory_order_acquire))
        b->for_whom.store(for_whom, std::memory_order_relaxed);
}

void begin_spare(int how)
{
    if (Begin *const b = g_begin.load(std::memory_order_acquire))
        keep_in_hand(b->rule, how);
}

bool begins_late()
{
    Begin *const b = begin_on();
    if (!b)
        return false;
    const RebornRender &reborn = reborn_render();
    const bool late = b->for_whom.load(std::memory_order_relaxed) >= (b->paced.load(std::memory_order_relaxed) ? 2 : 1) &&
                      !(reborn.two_frames && reborn.two_frames());
    if (late && !b->was_late)
        b->rule.line(kLine);
    return b->was_late = late;
}

Clock::time_point begin_limited(std::uint64_t number, Clock::duration period)
{
    Begin *const b = begin_on();
    if (!b || b->for_whom.load(std::memory_order_relaxed) < kForTheLimitToo || !begins_late())
        return {};
    return moment_of(b->rule.limited(number, in_ms(Clock::now()), std::chrono::duration<double, std::milli>(period).count(),
                                     b->screen_counts()));
}

double begin_wait(std::uint64_t number, Clock::time_point limit)
{
    Begin *const b = begin_on();
    if (!b)
        return 0;
    constexpr double kShortestMs = 0.1; // the system's timer is not finer
    const std::uint64_t ticks = bf::sync::timeline_now();
    const double asked = in_ms(Clock::now());
    double now = asked, until = 0;
    b->waits_for.store(number, std::memory_order_relaxed);
    b->waits_limit.store(in_ms(limit), std::memory_order_relaxed);
    for (b->planned = 0;;)
    {
        const double at = b->begins(now);
        if (at - now < kShortestMs)
            break;
        if (at != until)
        {
            // Once more, for what the rule heard since: from now on `heard` tells.
            until = at;
            b->waits_until.store(until, std::memory_order_release);
            continue;
        }
        if (b->wait.until(moment_of(at)))
        {
            b->planned = at;
            break;
        }
        now = in_ms(Clock::now());
    }
    b->waits_until.store(0, std::memory_order_relaxed);
    const double waited = until > 0 ? in_ms(Clock::now()) - asked : 0;
    if (until > 0)
        bf::sync::timeline_add(bf::sync::Moment::kLate, ticks, bf::sync::timeline_now());
    std::lock_guard<std::mutex> hold(b->lock);
    ++b->times.frames;
    if (until > 0)
    {
        ++b->times.waited;
        b->times.ms += waited;
    }
    return waited;
}

void begin_begun(std::uint64_t number)
{
    if (Begin *const b = begin_on())
    {
        const double planned = std::exchange(b->planned, 0.0);
        b->rule.begun(number, planned > 0 ? planned : in_ms(Clock::now()));
    }
}

bool begin_submitted(std::uint64_t number, std::uint64_t point, bool paced, bool tells)
{
    Begin *const b = begin_on();
    if (!b)
        return false;
    b->paced.store(paced, std::memory_order_relaxed);
    b->tells.store(tells && !b->never_tells, std::memory_order_relaxed);
    b->points[number % Begin::kFrames].store(point, std::memory_order_relaxed);
    b->last.store(number);
    if ((b->tells.load(std::memory_order_relaxed) && (b->wants_screen() || b->follows.load(std::memory_order_relaxed))) ||
        b->noted.load(std::memory_order_relaxed))
        b->last_shown.store(number);
    return true;
}

void begin_screen(double (*rate)())
{
    Begin *const b = begin_on();
    if (!b)
        return;
    const double hertz = rate ? rate() : 0.0;
    if (b->hertz == hertz)
        return;
    b->hertz = hertz;
    b->rule.screen_rate(hertz);
    b->clock.screen_rate(hertz);
}

void begin_follow(bool limited)
{
    if (Begin *const b = g_begin.load(std::memory_order_acquire))
        b->follows.store(limited && b->may_follow.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

void begin_may_follow(bool may)
{
    if (Begin *const b = g_begin.load(std::memory_order_acquire))
        b->may_follow.store(may, std::memory_order_relaxed);
}

Clock::duration begin_push(std::uint64_t number, Clock::time_point due, Clock::duration period, bool waits)
{
    Begin *const b = g_begin.load(std::memory_order_acquire);
    if (!b || !b->follows.load(std::memory_order_relaxed))
        return {};
    const double ms = std::chrono::duration<double, std::milli>(period).count();
    return std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double, std::milli>(b->clock.push(number, in_ms(Clock::now()), in_ms(due), ms, waits)));
}

bf::sync::ScreenClock::Known begin_follows()
{
    Begin *const b = g_begin.load(std::memory_order_acquire);
    return b && b->follows.load(std::memory_order_relaxed) ? b->clock.known() : bf::sync::ScreenClock::Known{};
}

void begin_given(std::uint64_t number)
{
    if (Begin *const b = begin_on())
    {
        b->rule.submitted(number, in_ms(Clock::now()));
        b->heard();
    }
}

void begin_held(std::uint64_t number, Clock::time_point since)
{
    if (Begin *const b = begin_on())
        b->rule.held(number, in_ms(since), in_ms(Clock::now()));
}

void begin_card(double ms)
{
    if (Begin *const b = begin_on())
        b->rule.worked(ms);
    begin_ours(ms);
}

void begin_ours(double ms)
{
    if (Begin *const b = g_begin.load(std::memory_order_acquire)) // the frame limit asks without the late begin too
        b->took(ms);
}

double begin_others_took()
{
    Begin *const b = g_begin.load(std::memory_order_acquire);
    return b ? b->others.exchange(0, std::memory_order_relaxed) : 0;
}

void begin_noted()
{
    if (Begin *const b = g_begin.load(std::memory_order_acquire))
        b->noted.store(true, std::memory_order_relaxed);
}

double begin_done(std::uint64_t number, std::chrono::milliseconds patience)
{
    Begin *const b = g_begin.load(std::memory_order_acquire);
    return b ? b->noted_at(number, &Begin::Note::done, patience) : 0;
}

double begin_seen(std::uint64_t number, std::chrono::milliseconds patience)
{
    Begin *const b = g_begin.load(std::memory_order_acquire);
    return b ? b->noted_at(number, &Begin::Note::seen, patience) : 0;
}

double begin_told(std::uint64_t number)
{
    Begin *const b = g_begin.load(std::memory_order_acquire);
    return b ? b->noted_at(number, &Begin::Note::told, {}) : 0;
}

BeginTimes begin_times()
{
    Begin *const b = begin_on();
    if (!b)
        return {};
    BeginTimes times;
    {
        std::lock_guard<std::mutex> hold(b->lock);
        times = b->times;
        b->times = {};
    }
    const bf::sync::LateBegin::Known known = b->rule.known();
    times.lead = known.lead;
    times.cost = known.cost;
    times.refresh = known.refresh;
    times.spare = known.spare;
    times.ahead = known.ahead;
    times.more = known.more;
    times.lost = known.lost;
    return times;
}

} // namespace bf::app::render
