// The sound's counters for Reborn's diagnostics (rex/apu/diagnostics.h, SDK 0.12's rex::apu::diag). Task T-0243.
//
// Reborn 0.4.8.7 turns them on from Settings > Diagnostics (SetOn), names the scene (SetScene) and reads the run's
// totals and the timings (RunTotals, TakeTimes) for its own report. The sound output and the decoder of the game's
// sounds (port/platform/audio) note what happens, through port/app/reborn_side/audio_reborn.cpp. While on, a summary
// line goes to the log every 5 seconds in which sound went wrong (an underrun, a sound with a gap or a frame that cannot
// be read, the game's mixer late, or a gap over 50 ms between the game's frames), and one line a minute says whether that
// minute was clean. That is what SDK 0.12 does.

#include <rex/apu/diagnostics.h>

#include <bf/reborn/log.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

namespace
{

using rex::apu::diag::Timed;

constexpr std::int64_t kWindowUs = 5000000;   // a summary of faults at most every 5 seconds
constexpr std::int64_t kMinuteUs = 60000000;  // and a line every minute
constexpr std::int64_t kGapWorthUs = 50000;   // a gap between the game's frames worth a line on its own
constexpr std::int64_t kNoMinimum = INT64_MAX;

std::atomic<bool> g_on{false};
std::atomic<const char *> g_scene{nullptr};

std::int64_t now_us()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void raise_to(std::atomic<std::int64_t> &value, std::int64_t candidate)
{
    std::int64_t seen = value.load(std::memory_order_relaxed);
    while (candidate > seen && !value.compare_exchange_weak(seen, candidate, std::memory_order_relaxed))
    {
    }
}

void lower_to(std::atomic<std::int64_t> &value, std::int64_t candidate)
{
    std::int64_t seen = value.load(std::memory_order_relaxed);
    while (candidate < seen && !value.compare_exchange_weak(seen, candidate, std::memory_order_relaxed))
    {
    }
}

std::int64_t take(std::atomic<std::int64_t> &value, std::int64_t reset = 0)
{
    return value.exchange(reset, std::memory_order_relaxed);
}

void bump(std::atomic<std::int64_t> &value)
{
    value.fetch_add(1, std::memory_order_relaxed);
}

// The counts of one window of 5 seconds. The summary takes and clears them.
struct Window
{
    std::atomic<std::int64_t> frames_in{0};
    std::atomic<std::int64_t> frames_out{0};
    std::atomic<std::int64_t> silent_chunks{0};
    std::atomic<std::int64_t> underruns{0};
    std::atomic<std::int64_t> underrun_us_max{0};
    std::atomic<std::int64_t> queue_min{kNoMinimum};
    std::atomic<std::int64_t> queue_max{0};
    std::atomic<std::int64_t> in_gap_us_max{0};
    std::atomic<std::int64_t> starved{0};
    std::atomic<std::int64_t> starved_ms_max{0};
    std::atomic<std::int64_t> bad_frames{0};
    std::atomic<std::int64_t> mixer_waits{0};
    std::atomic<std::int64_t> mixer_wait_us_max{0};
    std::atomic<std::int64_t> mixer_late{0};
};
Window g_window;

// The whole run's faults (RunTotals). Counted beside the window's.
struct Run
{
    std::atomic<std::int64_t> underruns{0};
    std::atomic<std::int64_t> silent_chunks{0};
    std::atomic<std::int64_t> starved{0};
    std::atomic<std::int64_t> bad_frames{0};
    std::atomic<std::int64_t> mixer_late{0};
};
Run g_run;

// The minute's sums. Only the thread that notes the game's frames (NoteFrameIn) writes them, through summarize.
struct Minute
{
    std::int64_t frames_in = 0, frames_out = 0, underruns = 0, silent_chunks = 0, starved = 0, bad_frames = 0,
                 mixer_waits = 0, mixer_late = 0;
};
Minute g_minute;
std::int64_t g_window_start_us = 0;
std::int64_t g_minute_start_us = 0;
std::int64_t g_last_frame_in_us = 0;

// The device's callback only: a run of empty chunks after the first frame. A frame that ends it is an underrun.
bool g_output_started = false;
bool g_in_gap = false;
std::int64_t g_gap_chunks = 0;

std::atomic<std::int64_t> g_time_count[int(Timed::kCount)] = {};
std::atomic<std::int64_t> g_time_ns[int(Timed::kCount)] = {};
std::atomic<std::int64_t> g_time_max_ns[int(Timed::kCount)] = {};

std::string scene_tag()
{
    const char *scene = g_scene.load(std::memory_order_relaxed);
    return scene ? std::string(" [") + scene + "]" : std::string();
}

void summarize(std::int64_t now)
{
    const double seconds = double(now - g_window_start_us) / 1e6;
    g_window_start_us = now;
    Window &w = g_window;
    const std::int64_t in = take(w.frames_in);
    const std::int64_t out = take(w.frames_out);
    const std::int64_t silent = take(w.silent_chunks);
    const std::int64_t underruns = take(w.underruns);
    const std::int64_t underrun_us = take(w.underrun_us_max);
    const std::int64_t queue_min = take(w.queue_min, kNoMinimum);
    const std::int64_t queue_max = take(w.queue_max);
    const std::int64_t gap_us = take(w.in_gap_us_max);
    const std::int64_t starved = take(w.starved);
    const std::int64_t starved_ms = take(w.starved_ms_max);
    const std::int64_t bad = take(w.bad_frames);
    const std::int64_t mixer_waits = take(w.mixer_waits);
    const std::int64_t mixer_us = take(w.mixer_wait_us_max);
    const std::int64_t late = take(w.mixer_late);

    Minute &m = g_minute;
    m.frames_in += in;
    m.frames_out += out;
    m.underruns += underruns;
    m.silent_chunks += silent;
    m.starved += starved;
    m.bad_frames += bad;
    m.mixer_waits += mixer_waits;
    m.mixer_late += late;

    if (underruns || starved || bad || late || gap_us > kGapWorthUs)
        REXLOG_INFO("audio diagnostics{}: {:.1f} s: {} underrun(s) (longest {:.0f} ms of silence, {} empty device "
                    "chunks); queue {}..{} frames; longest gap between the game's frames {:.1f} ms; {} sound(s) with a "
                    "gap (longest {} ms), {} unreadable frame(s); game mixer: {} wait(s) (longest {:.1f} ms), {} late",
                    scene_tag(), seconds, underruns, double(underrun_us) / 1000.0, silent,
                    queue_min == kNoMinimum ? 0 : queue_min, queue_max, double(gap_us) / 1000.0, starved, starved_ms,
                    bad, mixer_waits, double(mixer_us) / 1000.0, late);

    if (now - g_minute_start_us >= kMinuteUs)
    {
        const bool clean = !m.underruns && !m.starved && !m.bad_frames && !m.mixer_late;
        REXLOG_INFO("audio diagnostics{}: the last {:.0f} s {}: {} frames in, {} out, {} underrun(s) ({} empty "
                    "chunks), {} sound(s) with a gap, {} unreadable frame(s), {} mixer wait(s) ({} late)",
                    scene_tag(), double(now - g_minute_start_us) / 1e6, clean ? "were clean" : "had faults",
                    m.frames_in, m.frames_out, m.underruns, m.silent_chunks, m.starved, m.bad_frames, m.mixer_waits,
                    m.mixer_late);
        g_minute = {};
        g_minute_start_us = now;
    }
}

} // namespace

namespace rex::apu::diag
{

bool On()
{
    return g_on.load(std::memory_order_relaxed);
}

void SetOn(bool on)
{
    g_on.store(on, std::memory_order_relaxed);
}

void NoteDevice(const char *name, int channels, int rate, int buffer_frames, std::uint32_t game_frame_samples)
{
    if (!On())
        return;
    REXLOG_INFO("audio diagnostics: on; device '{}', {} channel(s) at {} Hz, its buffer {} sample frames ({:.1f} ms); "
                "the game's frames are {} samples ({:.2f} ms)",
                name ? name : "?", channels, rate, buffer_frames, rate ? 1000.0 * buffer_frames / rate : 0.0,
                game_frame_samples, rate ? 1000.0 * game_frame_samples / rate : 0.0);
}

void NoteFrameIn(std::size_t queued)
{
    if (!On())
        return;
    const std::int64_t now = now_us();
    bump(g_window.frames_in);
    raise_to(g_window.queue_max, std::int64_t(queued));
    if (g_last_frame_in_us)
        raise_to(g_window.in_gap_us_max, now - g_last_frame_in_us);
    g_last_frame_in_us = now;
    if (!g_window_start_us)
        g_window_start_us = g_minute_start_us = now;
    if (now - g_window_start_us >= kWindowUs)
        summarize(now);
}

void NoteFrameOut(std::size_t queued_after, std::int64_t chunk_us)
{
    if (!On())
        return;
    g_output_started = true;
    bump(g_window.frames_out);
    lower_to(g_window.queue_min, std::int64_t(queued_after));
    if (g_in_gap)
    {
        g_in_gap = false;
        bump(g_window.underruns);
        bump(g_run.underruns);
        raise_to(g_window.underrun_us_max, g_gap_chunks * chunk_us);
    }
}

void NoteSilentChunk()
{
    // The silence before the game's first frame is no underrun.
    if (!On() || !g_output_started)
        return;
    if (!g_in_gap)
    {
        g_in_gap = true;
        g_gap_chunks = 0;
    }
    ++g_gap_chunks;
    bump(g_window.silent_chunks);
    bump(g_run.silent_chunks);
}

void NoteSoundGap(std::int64_t ms)
{
    if (!On())
        return;
    bump(g_window.starved);
    bump(g_run.starved);
    raise_to(g_window.starved_ms_max, ms);
}

void NoteBadFrame()
{
    if (!On())
        return;
    bump(g_window.bad_frames);
    bump(g_run.bad_frames);
}

void NoteMixerWait(bool ready, std::int64_t waited_us)
{
    if (!On())
        return;
    bump(g_window.mixer_waits);
    raise_to(g_window.mixer_wait_us_max, waited_us);
    if (!ready)
    {
        bump(g_window.mixer_late);
        bump(g_run.mixer_late);
    }
}

void SetScene(const char *scene)
{
    g_scene.store(scene, std::memory_order_relaxed);
}

Totals RunTotals()
{
    Totals totals;
    totals.underruns = g_run.underruns.load(std::memory_order_relaxed);
    totals.silent_chunks = g_run.silent_chunks.load(std::memory_order_relaxed);
    totals.starved = g_run.starved.load(std::memory_order_relaxed);
    totals.bad_frames = g_run.bad_frames.load(std::memory_order_relaxed);
    totals.mixer_late = g_run.mixer_late.load(std::memory_order_relaxed);
    return totals;
}

// Counted whether or not the diagnostics are on, as SDK 0.12 does: Reborn's black box reads them on its own.
void NoteTime(Timed what, std::int64_t ns)
{
    const int i = int(what);
    g_time_count[i].fetch_add(1, std::memory_order_relaxed);
    g_time_ns[i].fetch_add(ns, std::memory_order_relaxed);
    raise_to(g_time_max_ns[i], ns);
}

void TakeTimes(TimeTotals out[int(Timed::kCount)])
{
    for (int i = 0; i < int(Timed::kCount); ++i)
    {
        out[i].count = take(g_time_count[i]);
        out[i].total_ns = take(g_time_ns[i]);
        out[i].max_ns = take(g_time_max_ns[i]);
    }
}

} // namespace rex::apu::diag
