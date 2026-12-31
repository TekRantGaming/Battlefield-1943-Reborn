#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif
// The sizes and the upscaler in play (bind_render_sizes.h).
#include "bind_render_sizes.h"

#include <chrono>
#include <cstdio>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

#include <bf/runtime/log.h>

#include "bind_render.h"
#include "platform/split/screen.h"
#include "renderer/draw/src/session.h"
#include "renderer/features/temporal/upscaler.h"

namespace bf::app::render
{

namespace draw = bf::render::draw;
namespace temporal = bf::render::features::temporal;
using bf::runtime::LogLevel;
using bf::runtime::write_log;
using namespace std::chrono_literals;

namespace
{

constexpr u64 kRunsWell = 60; // so many frames of an upscaler, and it is one to go back to

struct Follow
{
    PictureSizes waits; // wanted, and since when
    std::chrono::steady_clock::time_point since;
    u32 width = 0, height = 0;
    std::chrono::steady_clock::time_point sized; // the last time that the window had another size
    PictureSizes refused; // nothing came of it: not asked again
    bool has_refused = false, told_good = false, changing = false;
    u32 changes = 0;
};

bool same(const PictureSizes &a, const PictureSizes &b)
{
    return a.scale == b.scale && a.scale_y == b.scale_y && a.full == b.full && a.full_y == b.full_y && a.upscaler == b.upscaler;
}

PictureSizes running(const draw::HostSession &session)
{
    PictureSizes now;
    now.scale = session.render_scale().x, now.scale_y = session.render_scale().y;
    if (session.upscales())
        now.full = session.full_scale().x, now.full_y = session.full_scale().y;
    now.upscaler = temporal::running();
    return now;
}

void go_back(const std::string &why, const char *when)
{
    write_log(LogLevel::warn, "render: the temporal upscaler {}: {}. The one of before goes on", when, why);
    if (reborn_render().upscaler_failed)
        reborn_render().upscaler_failed();
}

void say_changing(Follow &f, bool changing)
{
    if (f.changing != changing && reborn_render().upscaler_changing)
        reborn_render().upscaler_changing(changing);
    f.changing = changing;
}

// The first player's menu has the rows, and all parts of a split screen follow them. Until 28 December 2026 the second
// player's game took them over at its start alone.
void share_scaling(const RebornRender &reborn)
{
    split::Block *const b = split::block();
    if (!b || !reborn.scaling_told || !reborn.take_scaling)
        return;
    if (split::role() == split::Role::kFirst)
    {
        static std::string told;
        static int of = 0; // so many of the others have it
        static std::chrono::steady_clock::time_point next;
        if (const auto time = std::chrono::steady_clock::now(); time < next)
            return;
        else
            next = time + 100ms;
        const std::string now = reborn.scaling_told();
        if ((of == split::players() && now == told) || now.size() >= sizeof b->scaling)
            return;
        of = split::players(), told = now;
        for (int i = 1; i < split::kMostPlayers; ++i)
            if (split::Block *const to = split::block(i))
            {
                to->scaled.fetch_add(1);
                std::memcpy(to->scaling, now.c_str(), now.size() + 1);
                to->scaled.fetch_add(1);
            }
    }
    else if (split::role() == split::Role::kSecond)
    {
        static u32 seen = 0;
        const u32 at = b->scaled.load();
        if (at == seen || at % 2)
            return;
        char text[sizeof b->scaling];
        std::memcpy(text, b->scaling, sizeof text);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (b->scaled.load() != at)
            return;
        text[sizeof text - 1] = 0;
        seen = at;
        reborn.take_scaling(text);
    }
}

} // namespace

void follow_sizes(draw::HostSession &session, u32 width, u32 height)
{
    session.set_window(width, height);
    static const bool off = [] {
        const char *const value = std::getenv("BF_RENDER_LIVE_SIZES");
        return value && *value == '0';
    }();
    static Follow f;
    const RebornRender &reborn = reborn_render();
    if (off || !reborn.sizes || !width || !height)
        return;
    const auto now = std::chrono::steady_clock::now();
    share_scaling(reborn);
    if (width != f.width || height != f.height)
    {
        f.sized = f.width ? now : now - 1h;
        f.width = width, f.height = height;
    }
    if (temporal::gave_up() && session.upscales())
    {
        if (!std::exchange(f.told_good, true)) // told once for each that is taken
            go_back(temporal::failure(), "failed");
    }
    else if (!f.told_good && (!temporal::running() || temporal::ran() > kRunsWell))
    {
        f.told_good = true;
        if (reborn.upscaler_good)
            reborn.upscaler_good();
    }
    PictureSizes wanted;
    if (!reborn.sizes(width, height, wanted))
        return say_changing(f, false);
    const PictureSizes runs = running(session);
    if (same(wanted, runs) || (f.has_refused && same(wanted, f.refused)))
    {
        f.waits = wanted;
        return say_changing(f, false);
    }
    say_changing(f, true);
    if (!same(wanted, f.waits))
        f.waits = wanted, f.since = now;
    if (now - f.since < 100ms || now - f.sized < 300ms)
        return;
    draw::RenderScale scale, full;
    scale.x = wanted.scale, scale.y = wanted.scale_y, full.x = wanted.full, full.y = wanted.full_y;
    std::string error;
    const bool possible = !wanted.upscaler || session.takes_upscalers() || wanted.upscaler == runs.upscaler;
    const temporal::Opening opening = possible ? temporal::open(wanted.upscaler, scale, full, &error)
                                               : temporal::Opening::kFailed;
    // What the draws need then is asked for beside it, so that the first frames have it.
    const bool foreseen = opening == temporal::Opening::kFailed || session.foreseen(static_cast<bool>(wanted.upscaler));
    if (opening == temporal::Opening::kStarting || !foreseen)
        return; // what runs goes on until then
    f.has_refused = true, f.refused = wanted; // unless it is taken below
    say_changing(f, false);
    if (!possible)
    {
        write_log(LogLevel::info, "render: the graphics card's device was made without what the upscaler wants: it comes "
                                  "with the next start");
        return;
    }
    if (opening == temporal::Opening::kFailed)
        return go_back(error, "does not start");
    if (!session.set_scales(scale, wanted.full > 0.0f ? &full : nullptr))
    {
        temporal::open({}, scale, full, nullptr); // lets it go again
        write_log(LogLevel::info, "render: the picture's size cannot change in this run");
        return;
    }
    temporal::take(wanted.upscaler);
    f.has_refused = f.told_good = false;
    // The memory is that of the time before: what the change lets go goes behind the card, over the next frames.
    char text[200];
    std::snprintf(text, sizeof(text), "render: change %u in play: the view at %.3f x %.3f, the picture at %.3f x %.3f%s, %.1f ms; "
                  "%llu MB of the card's memory until now",
                  ++f.changes, scale.x, scale.y, wanted.full > 0.0f ? full.x : scale.x, wanted.full > 0.0f ? full.y : scale.y,
                  wanted.upscaler ? " by a temporal upscaler" : "",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - now).count(),
                  static_cast<unsigned long long>(session.device().card_memory().used >> 20));
    write_log(LogLevel::info, "{}", text);
}

} // namespace bf::app::render
