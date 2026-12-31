// The renderer's features in the host program (bind_features.h).
//
// BF_FEATURES=0           no feature: the game's picture alone (for a comparison of the cost)
// BF_FEATURES_D165=0      guest memory is not written at a Resolve (NativeXRenderer's D165 and D430)
// BF_FEATURES_D430=0      the undergrowth's masks stay zero, so the level has no undergrowth
// BF_DRAW_REPORT=<path>   the features' counts, written to <path>.features.<process id>.tsv every 120 frames
// BF_RENDER_PARTS=<n>     the graphics card's time of the frame's parts in the log every n frames, not every 600
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <utility>

#include <bf/runtime/log.h>
#include <rex/cvar.h>

#include "bind_features.h"
#include "bind_render_report.h"
#include "bind_render_session.h"
#include "renderer/draw/src/session.h"
#include "renderer/features/api/api.h"
#include "renderer/features/api/cpu_reads.h"
#include "renderer/features/api/gpu_parts.h"
#include "renderer/features/api/session_features.h"
#include "renderer/features/frame/frame_points.h"

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

REXCVAR_DECLARE(int32_t, native_x_renderer_msaa); // port/renderer/features/api/settings.cpp
REXCVAR_DECLARE(std::string, native_x_renderer_alpha_to_coverage);
REXCVAR_DECLARE(int32_t, native_x_renderer_compile_threads);
REXCVAR_DECLARE(int32_t, native_x_renderer_compile_threads_apu);
REXCVAR_DECLARE(int32_t, native_x_renderer_resolved_memory_mb);
REXCVAR_DECLARE(int32_t, native_x_renderer_read_back_frames_in_flight);
REXCVAR_DECLARE(int32_t, anisotropic_override); // port/reborn/src/shared_settings.cpp

namespace bf::app::render
{
namespace
{

namespace features = bf::render::features;

constexpr u32 kPhysicalView = 0xA0000000;
constexpr u64 kPhysicalBytes = 0x20000000;
constexpr u64 kReportFrames = 120;
constexpr u64 kPartsFrames = 600; // between two lines of the parts' times, as NativeXRenderer's
constexpr u64 kNothing = ~u64(0);

// A picture on its way to guest memory: its Resolve's place in the stream, and the submit that copies it.
struct Reading
{
    u64 place = 0, point = 0;
    std::chrono::steady_clock::time_point from;
};

struct Attached
{
    features::SessionFeatures features;
    features::CpuReads reads;
    bf::render::draw::HostSession *session = nullptr;
    u8 *physical = nullptr;
    std::string report;
    bool on = false;
    std::mutex reading_mutex;
    std::deque<Reading> reading;             // in the order of both
    std::atomic<u64> first_reading{kNothing}; // the place of the first
    ReadTimes read;                           // of those that are done, under the same lock
    u32 read_depth = 0;                       // how far behind the card may be while the game reads (D630)
};

// Lives to the end of the process: the features keep pointers into it.
Attached &attached()
{
    static Attached *const made = new Attached();
    return *made;
}

bool off(const char *name)
{
    const char *value = std::getenv(name);
    return value && value[0] == '0' && !value[1];
}

// What of the game's own draws follows a setting while playing: the texture filter, the transparent edges and the
// multisampling of the Graphics menu (NativeXRenderer's D44, D951 and EnsureMsaa).
void follow_settings(bf::render::draw::HostSession &session)
{
    static const bool fixed_msaa = std::getenv("BF_DRAW_MSAA") != nullptr;
    if (!fixed_msaa)
        session.set_msaa(REXCVAR_GET(native_x_renderer_msaa));
    session.samplers().anisotropic_override = REXCVAR_GET(anisotropic_override);
    const std::string edges = REXCVAR_GET(native_x_renderer_alpha_to_coverage);
    bf::render::draw::alpha_to_coverage_setting(edges.c_str(), session.draws().options().caps);
}

// The graphics card's time of each part of the frame since the last line, while its setting is on.
void log_parts()
{
    static double ms[64] = {};
    static u64 frames[64] = {};
    bf::render::api::GpuSectionTotal now[64];
    std::string text;
    const u32 count = bf::render::api::GpuSectionTotals(now, 64);
    for (u32 i = 0; i < count; ++i)
    {
        // The order is that of the parts' numbers, and a new part may come in between: found by its name.
        u32 place = 0;
        while (place < u32(features::GpuPart::kCount) &&
               std::strcmp(features::gpu_part_name(features::GpuPart(place)), now[i].name) != 0)
            ++place;
        const u64 timed = now[i].frames - frames[place];
        if (timed)
        {
            char part[96];
            std::snprintf(part, sizeof(part), "%s%s %.3f (%llu)", text.empty() ? "" : ", ", now[i].name,
                          (now[i].ms - ms[place]) / double(timed), static_cast<unsigned long long>(timed));
            text += part;
        }
        ms[place] = now[i].ms, frames[place] = now[i].frames;
    }
    if (!text.empty())
        bf::runtime::write_log(bf::runtime::LogLevel::info, "render: the graphics card's ms a frame by part: {}", text);
}

// `last`: the program ends, so the file is written before this returns.
void write_report(const Attached &a, bool last)
{
#if defined(_WIN32)
    const int process = _getpid();
#else
    const int process = int(getpid());
#endif
    const std::string path = a.report + ".features." + std::to_string(process) + ".tsv";
    if (FILE *file = last ? ReportFiles::open_last(path) : ReportFiles::open(path))
    {
        a.features.report(file);
        const features::CpuReads::Counts c = a.reads.counts();
        const auto line = [&](const char *name, u64 count) {
            std::fprintf(file, "reads\t%s\t%llu\n", name, static_cast<unsigned long long>(count));
        };
        line("Resolves the game reads, copied", c.recorded);
        line("not copied", c.refused);
        line("written to guest memory", c.written);
        line("of them not zero", c.held);
        line("buffers", c.buffers);
        line("bytes of the buffers", c.buffer_bytes);
        std::fclose(file);
    }
}

} // namespace

void features_config(bf::render::draw::SessionConfig &config)
{
    if (!std::getenv("BF_DRAW_MSAA"))
        config.msaa = REXCVAR_GET(native_x_renderer_msaa);
    config.alpha_to_coverage = REXCVAR_GET(native_x_renderer_alpha_to_coverage);
    // How many threads make pipelines (the launcher's "FULL CPU" says -1, all of them), and how much of the card's memory
    // old resolves may keep. What is not used for a minute goes, at any frame rate (D74).
    config.compile_threads = REXCVAR_GET(native_x_renderer_compile_threads);
    config.compile_threads_apu = REXCVAR_GET(native_x_renderer_compile_threads_apu);
    config.resolved_keep_bytes = u64(std::max(0, REXCVAR_GET(native_x_renderer_resolved_memory_mb))) << 20;
    config.unused_ms = 60000;
}

void features_attach(bf::render::draw::HostSession &session, u8 *base)
{
    Attached &a = attached();
    a.session = &session;
    follow_settings(session);
    bf::runtime::write_log(bf::runtime::LogLevel::info, "render: {} threads make the pipelines, old resolves keep {} MB",
                           session.draws().pipelines()->threads(), REXCVAR_GET(native_x_renderer_resolved_memory_mb));
    if (a.on || off("BF_FEATURES"))
        return;
    if (!off("BF_FEATURES_D165"))
        a.physical = base + kPhysicalView;
    if (const char *report = std::getenv("BF_DRAW_REPORT"))
        a.report = report;
    if (a.physical && !off("BF_FEATURES_D430"))
        a.reads.start(session, a.physical, kPhysicalBytes);
    a.read_depth = u32(std::max(0, REXCVAR_GET(native_x_renderer_read_back_frames_in_flight)));
    const u32 count = a.features.attach(session);
    a.on = true;
    std::string names;
    for (const features::GameFeature *f = features::game_features(); f; f = f->next)
        names += (names.empty() ? "" : ", ") + std::string(f->name);
    bf::runtime::write_log(bf::runtime::LogLevel::info, "render: {} features of our own: {}", count, names);
}

void features_detach()
{
    Attached &a = attached();
    if (a.on && !a.report.empty())
        write_report(a, true);
    a.reads.stop();
    a.features.detach();
    a.on = false;
    a.session = nullptr;
}

void features_resolve_before(u32 caller, const bf::render::draw::GuestSurface &source, const u32 *fetch, u32 level,
                             u32 slice)
{
    Attached &a = attached();
    if (!a.on)
        return;
    features::ResolveCall call;
    call.caller = caller;
    call.surface_bound = source.object != 0;
    call.surface_depth = source.depth;
    call.surface_width = source.width;
    call.surface_height = source.height;
    if (fetch)
    {
        call.has_texture = true;
        for (u32 i = 0; i < 6; ++i)
            call.fetch[i] = fetch[i];
    }
    call.level = level;
    call.slice = slice;
    a.features.resolve_before(call);
}

bool features_resolve_after(u64 place, u32 &address, u32 &size)
{
    Attached &a = attached();
    if (!a.on)
        return false;
    const features::ResolveOutcome &out = a.features.resolve_after(a.physical, kPhysicalBytes);
    if (out.points.zeroed && a.reads.record(out.points.destination.address))
    {
        a.session->flush(); // its copy starts now, so a fence behind it waits for little
        frame_reads_back(a.read_depth);
        std::lock_guard<std::mutex> hold(a.reading_mutex);
        if (a.reading.empty())
            a.first_reading.store(place, std::memory_order_release);
        a.reading.push_back({place, a.session->last_submit(), std::chrono::steady_clock::now()});
    }
    if (!out.zeroed)
        return false;
    address = out.points.destination.address;
    size = features::destination_guest_bytes(out.points.destination, a.features.resolve_call().fetch);
    return true;
}

bool features_read_back(u64 place, bool wait)
{
    Attached &a = attached();
    while (a.first_reading.load(std::memory_order_acquire) < place)
    {
        u64 point = 0;
        {
            std::lock_guard<std::mutex> hold(a.reading_mutex);
            if (a.reading.empty() || a.reading.front().place >= place)
                break;
            point = a.reading.front().point;
        }
        bf::render::draw::HostSession *const held = bf::app::render::session();
        if (!held)
            return true; // the end
        if (!(wait ? held->device().graphics.wait(point) : held->device().graphics.passed(point)))
            return false;
        a.reads.finish(point);
        std::lock_guard<std::mutex> hold(a.reading_mutex);
        const auto now = std::chrono::steady_clock::now();
        for (; !a.reading.empty() && a.reading.front().point <= point; a.reading.pop_front())
        {
            const double ms = std::chrono::duration<double, std::milli>(now - a.reading.front().from).count();
            ++a.read.count;
            a.read.ms += ms;
            a.read.longest = std::max(a.read.longest, ms);
        }
        a.first_reading.store(a.reading.empty() ? kNothing : a.reading.front().place, std::memory_order_release);
    }
    return true;
}

ReadTimes features_read_times()
{
    Attached &a = attached();
    std::lock_guard<std::mutex> hold(a.reading_mutex);
    return std::exchange(a.read, {});
}

void features_present(u64 number, bool hud_hidden)
{
    Attached &a = attached();
    if (a.session)
        follow_settings(*a.session);
    if (!a.on)
        return;
    a.features.present(number);
    a.features.set_hud_hidden(hud_hidden);
    static const u64 parts = [] {
        const char *value = std::getenv("BF_RENDER_PARTS");
        const int frames = value ? std::atoi(value) : 0;
        return frames > 0 ? u64(frames) : kPartsFrames;
    }();
    if (a.features.frame().frames() % parts == 0)
        log_parts();
    if (!a.report.empty() && a.features.frame().frames() % kReportFrames == 0)
        write_report(a, false);
}

} // namespace bf::app::render
