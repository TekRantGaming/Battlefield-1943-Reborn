// The session in the host program: what the reader of the stream (bind_play.cpp) and the present use of it, the
// surfaces bound, and the changed ranges of guest memory (docs/app-render.md).
//
// BF_DRAW_REPORT=<path>   the session's counts, written to <path>.<process id>.tsv every 120 frames
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

#include "bind_features.h"
#include "bind_play.h"
#include "bind_record.h"
#include "bind_render.h"
#include "bind_render_draw.h"
#include "bind_render_log.h"
#include "bind_render_report.h"
#include "bind_render_session.h"
#include "bind_render_times.h"
#include "renderer/device/src/context.h"
#include "renderer/device/src/draw_state.h"
#include "renderer/device/src/guest.h"
#include "renderer/device/src/state.h"
#include "renderer/resources/src/fetch.h"
#include "renderer/resources/src/layout.h"
#include "renderer/resources/src/load.h"
#include "renderer/draw/src/calls.h"
#include "renderer/draw/src/clear.h"
#include "renderer/draw/src/host_resolve.h"
#include "renderer/draw/src/lifted_ground.h"
#include "renderer/draw/src/resolve.h"
#include "renderer/draw/src/session.h"
#include "renderer/draw/src/targets.h"

namespace
{

using namespace bf::render::draw;
using bf::device::Guest;
using bf::device::State;
using bf::resources::Source;

constexpr uint32_t kTextureFetch = 28; // of a texture object: its fetch constant
constexpr uint64_t kReportFrames = 120;

struct Counts
{
    uint64_t frames = 0;
    uint64_t announcements[uint32_t(Source::kCount)] = {}; // of changed ranges, by source
    uint64_t announced_bytes = 0;
};

std::mutex g_mutex;
HostSession *g_session = nullptr;
// Whether there is a session at all: a server has none, and nobody would ever take the news for it.
std::atomic<bool> g_attached{false};
Counts g_count;
std::string g_report;

// The programs of the game's that a level of ours has changed (renderer/draw/src/lifted_ground.h), each once, as the game
// made them from the level's lists while it loaded. The session gets them one at a present: each costs it some
// milliseconds. Another session gets all of them again.
struct ChangedProgram
{
    uint64_t hash = 0, own = 0;
    std::vector<uint8_t> microcode;
};
std::mutex g_programs_mutex; // over the two below, never held with a call to anybody
std::deque<ChangedProgram> g_programs; // its elements stay where they are
size_t g_programs_told = 0;            // so many of them the session has

void tell_program_locked()
{
    const ChangedProgram *next = nullptr;
    {
        std::lock_guard<std::mutex> hold(g_programs_mutex);
        if (g_programs_told == g_programs.size())
            return;
        next = &g_programs[g_programs_told++];
    }
    g_session->add_program(next->hash, next->own, next->microcode.data(), next->microcode.size());
}

Guest guest_of(uint8_t *base) { return Guest(base); }

// The surface of an object of the device's, from its words (targets.h).
GuestSurface surface_of(const Guest &guest, uint32_t object, uint32_t place)
{
    return read_surface(object, place == bf::device::kDepthSurface, guest.load32(object + kSurfaceInfoWords),
                        guest.load32(object + kSurfaceInfoWords + 4), guest.load32(object + kSurfaceSizeWord));
}

void write_report()
{
    if (g_report.empty() || !g_session)
        return;
#if defined(_WIN32)
    const int process = _getpid();
#else
    const int process = int(getpid());
#endif
    FILE *file = bf::app::render::ReportFiles::open(g_report + "." + std::to_string(process) + ".tsv");
    if (!file)
        return;
    const auto line = [&](const char *name, uint64_t value) {
        std::fprintf(file, "count\t%s\t%llu\n", name, static_cast<unsigned long long>(value));
    };
    const Counts &c = g_count;
    const HostSession::Stats &s = g_session->stats();
    std::fprintf(file, "session\t%s\n", g_session->device_name());
    std::fprintf(file, "scale\t%g\n", double(g_session->scale()));
    line("frames", c.frames);
    for (uint32_t i = 0; i < uint32_t(Source::kCount); ++i)
        line((std::string("announced ") + bf::resources::source_name(Source(i))).c_str(), c.announcements[i]);
    line("announced bytes", c.announced_bytes);
    line("programs read", g_session->programs().reads());
    line("session translations", g_session->set().size());
    line("session frames", s.frames);
    line("session submits", s.submits);
    line("session failed submits", s.failed_submits);
    line("session draws", s.draws);
    line("session redrawn", s.redrawn);
    line("session clears", s.clears);
    line("session cleared", s.cleared);
    line("session clears done by the pass behind them", g_session->targets().clear_stats().with_draws);
    line("session clears in a pass of their own", g_session->targets().clear_stats().alone);
    line("session clear no target", s.clear_no_target);
    line("session clear empty", s.clear_empty);
    line("session clear predicated", s.clear_predicated);
    line("session resolves", s.resolves);
    line("session resolve copies", s.resolve_copies);
    line("session resolves that copied nothing", s.resolves_given);
    line("session resolve packed", s.resolve_packed);
    line("session resolve skipped", s.resolve_skipped);
    line("session resolve no source", s.resolve_no_source);
    line("session vertex resolve writes", s.vertex_resolve_writes);
    line("session vertex resolve failed", s.vertex_resolve_failed);
    line("session first vertex writes", s.first_vertex_writes);
    line("session first vertex failed", s.first_vertex_failed);
    line("session vertex row writes", s.row_writes);
    line("session targets", g_session->targets().count());
    const auto &given = g_session->given().stats();
    line("given pictures made", given.made);
    line("given pictures freed", given.freed);
    line("given pictures refused, the card had no room", given.refused);
    line("given pictures given back, the card was over its budget", given.back);
    line("session seconds over the card's budget", s.squeezed_seconds);
    line("session textures gone for the budget", s.squeezed_textures);
    line("session resolves gone for the budget", s.squeezed_resolves);
    line("vertex resolves marked", g_session->vertex_resolves().marked);
    line("vertex resolve parts kept", g_session->vertex_resolves().kept);
    for (uint32_t i = 0; i < uint32_t(DrawResult::kCount); ++i)
        line((std::string("result ") + draw_result_name(DrawResult(i))).c_str(), s.results[i]);
    const HostDraws::Stats &d = static_cast<const HostSession *>(g_session)->draws().stats();
    line("draw passes", d.passes);
    line("draw pass breaks", d.pass_breaks);
    line("draws in a pass with more targets", d.wide);
    line("draw texture updates", d.texture_updates);
    line("draw failed texture loads", d.failed_texture_loads);
    const HostTextures::Stats &t = g_session->textures().stats();
    line("textures made", t.made);
    line("textures refused", t.refused);
    line("textures failed creates", t.failed_creates);
    line("textures failed loads", t.failed_loads);
    for (uint32_t i = 0; i < 64; ++i)
        if (t.refused_formats[i])
            line(("textures refused of format " + std::to_string(i)).c_str(), t.refused_formats[i]);
    std::fclose(file);
}

} // namespace

namespace bf::app::render
{

// ---- the session (bind_render_session.h) ----

std::mutex &session_mutex() { return g_mutex; }
HostSession *session() { return g_session; }

void attach_session(HostSession *made, u8 *base)
{
    std::lock_guard<std::mutex> hold(g_mutex);
    if (const char *report = std::getenv("BF_DRAW_REPORT"))
        g_report = report;
    g_session = made;
    g_attached = true;
    {
        std::lock_guard<std::mutex> programs(g_programs_mutex);
        g_programs_told = 0;
    }
    features_attach(*g_session, base);
    log_attach_locked(*g_session);
}

HostSession *detach_session()
{
    std::lock_guard<std::mutex> hold(g_mutex);
    HostSession *held = g_session;
    g_attached = false;
    if (held)
    {
        features_detach();
        held->flush();
    }
    g_session = nullptr;
    return held;
}

u64 frame_swapped_locked()
{
    if ((++g_count.frames % kReportFrames) == 0)
        write_report();
    return g_count.frames;
}

void frame_features_locked(u64 number)
{
    log_frame_locked(*g_session, g_count.frames);
    tell_program_locked();
    const auto hidden = reborn_render().hud_hidden;
    InPhase in(Phase::kEffects);
    features_present(number, hidden && hidden());
    g_session->views().take_notes();
    g_session->views().take_stats();
}

std::string late_repeats()
{
    std::string said;
    if (!g_session)
        return said;
    for (const auto &one : g_session->draws().take_late_repeats())
        said += (said.empty() ? "" : ", ") + std::string(one.who) + " " + std::to_string(one.draws) + " draws in " +
                std::to_string(one.pictures) + " pictures (one pipeline in " + std::to_string(one.longest_pictures) +
                " of them, " + std::to_string(u64(one.longest_ms + 0.5)) + " ms)";
    return said;
}

std::string standing_pipelines()
{
    constexpr double kStands = 2000.0, kUnasked = 10000.0; // ms
    constexpr size_t kNamed = 4;
    std::string said;
    if (!g_session)
        return said;
    auto all = static_cast<const HostSession *>(g_session)->draws().pipelines()->standing(kStands);
    std::erase_if(all, [&](const auto &one) { return one.asked_ms < 0.0 && one.held_ms < kUnasked; });
    for (size_t i = 0; i < all.size() && i < kNamed; ++i)
    {
        const auto &one = all[i];
        char line[240];
        int at = std::snprintf(line, sizeof(line), "%sVS %016llX, PS %016llX", i ? "; " : "",
                               static_cast<unsigned long long>(one.vertex), static_cast<unsigned long long>(one.pixel));
        if (one.asked_ms >= 0.0)
            at += std::snprintf(line + at, sizeof(line) - size_t(at), ", asked for %.0f ms ago", one.asked_ms);
        if (one.held_ms < 0.0)
            std::snprintf(line + at, sizeof(line) - size_t(at), ", waits for a worker");
        else
            std::snprintf(line + at, sizeof(line) - size_t(at), ", a worker has it for %.0f ms and ran %.0f ms of them, %s",
                          one.held_ms, one.ran_ms, one.in_driver ? "in the driver" : "not in the driver");
        said += line;
    }
    if (all.size() > kNamed)
        said += "; and " + std::to_string(all.size() - kNamed) + " more";
    return said;
}

FrameCounts frame_counts()
{
    FrameCounts out;
    const RecordCounts recorded = record_counts();
    out.recorded = recorded.kept;
    out.recorded_lost = recorded.lost;
    out.runs_unknown = recorded.unknown;
    std::lock_guard<std::mutex> hold(g_mutex);
    const PlayCounts played = play_counts();
    out.frames = g_count.frames;
    out.runs = played.runs;
    out.replayed = played.listed;
    out.stream_bytes = played.bytes;
    out.slept = played.slept;
    if (g_session)
    {
        const HostSession::Stats &s = g_session->stats();
        out.draws = s.draws;
        out.drawn = s.results[uint32_t(DrawResult::kDrawn)] + s.results[uint32_t(DrawResult::kUploads)];
        out.clears = s.clears;
        out.resolves = s.resolves;
        out.submits = s.submits;
        out.late_frames = s.late_frames;
        for (uint32_t i = 0; i < uint32_t(DrawResult::kCount) && i < FrameCounts::kResults; ++i)
            out.results[i] = s.results[i];
        const bf::render::draw::HostDraws::Stats &d = static_cast<const HostSession *>(g_session)->draws().stats();
        out.waits = d.waits;
        out.waited_ms = d.waited_ms;
        out.longest_wait_ms = d.longest_wait_ms;
        out.pixels = d.pixels;
        out.matched = d.matched;
        out.matched_first = d.matched_first;
        if (const auto *matched = static_cast<const HostSession *>(g_session)->draws().matched())
        {
            const bf::render::draw::MatchedPipelines::Stats m = matched->stats();
            out.matched_asked = m.asked;
            out.matched_made = m.made;
            out.matched_cached = m.cached;
            out.matched_refused = m.refused;
            out.matched_over = m.over;
            out.general = m.general;
            out.matched_ms = m.ms;
            out.matched_longest_ms = m.longest_ms;
        }
    }
    return out;
}

// ---- how far the work is: places in the stream (bind_play.h) ----

bool work_passed(u64 place) { return played() >= place && features_read_back(place, false); }
void work_wait(u64 place)
{
    wait_played(place);
    InPhase in(Phase::kReadBack);
    features_read_back(place, true);
}

// ---- the surfaces ----

void bound_surfaces_of(const Guest &guest, const State &state, GuestSurface (&out)[5])
{
    for (uint32_t i = 0; i < 5; ++i)
        if (const uint32_t object = state.targets.surface.value[i])
            out[i] = surface_of(guest, object, i);
}

// ---- the changed ranges ----

// Our guest data there is read again at its next use, and the resolve registry gets its note (calls.h).
void announce_range_locked(u32 address, u32 size, u32 source)
{
    if (!size)
        return;
    const Source from = source < u32(Source::kCount) ? Source(source) : Source::kOther;
    ++g_count.announcements[u32(from)];
    g_count.announced_bytes += size;
    if (!g_session)
        return;
    g_session->announce(address, size, from);
    const RangeNote note = announcement_note(address, size, from);
    if (note.note)
        g_session->note_range(note.first, note.size, note.cpu_write);
}

void announce_virtual(u32 begin, u32 end, u32 source)
{
    // Only the physical views, from A0000000 on, are the GPU's.
    if (end <= begin || begin < 0xA0000000u || !g_attached.load(std::memory_order_relaxed))
        return;
    const u32 address = bf::device::gpu_address(begin);
    if (source == u32(Source::kNewMemory))
        log_given(address, end - begin);
    tell_range(address, end - begin, source);
}

void announce_texture(u32 texture, u8 *base, u32 source)
{
    if (!texture)
        return;
    const Guest guest = guest_of(base);
    bf::resources::FetchWords fetch;
    for (uint32_t i = 0; i < 6; ++i)
        fetch.dword[i] = guest.load32(texture + kTextureFetch + 4 * i);
    const bf::resources::TextureKey key = bf::resources::texture_key(fetch, true);
    if (!key.valid)
        return;
    const bf::resources::GuestRanges r = bf::resources::guest_ranges(key, bf::resources::guest_layout(key));
    tell_range(r.base_address, r.base_size, source);
    tell_range(r.mip_address, r.mip_size, source);
}

} // namespace bf::app::render

// ---- the programs of a level ----

// D3D's CreatePixelShader 8217B0A8 (the compiled program: a head of +4 bytes, then the microcode; at +24 in the head where it
// says which part of that is loaded). The game calls it for each pixel program of a level's lists when it loads them. Most
// are its own, and the renderer knows from earlier runs what it has to have ready for those. One that our levels changed
// it would meet at the first draw.
REX_EXTERN(__imp__sub_8217B0A8);
REX_HOOK_RAW(sub_8217B0A8)
{
    if (g_attached.load(std::memory_order_relaxed))
    {
        const Guest guest = guest_of(base);
        const uint32_t blob = ctx.r3.u32, head = guest.load32(blob + 4), part = blob + guest.load32(blob + 24);
        const uint8_t *const microcode = guest.host(blob + head + guest.load32(part));
        const uint32_t bytes = guest.load32(part + 4);
        const uint64_t hash = microcode_hash(microcode, bytes), own = own_program(hash);
        if (own != hash)
        {
            std::lock_guard<std::mutex> hold(g_programs_mutex);
            if (std::ranges::none_of(g_programs, [&](const ChangedProgram &one) { return one.hash == hash; }))
                g_programs.push_back({hash, own, {microcode, microcode + bytes}});
        }
    }
    __imp__sub_8217B0A8(ctx, base);
}

// ---- the writers of guest memory that name what they changed ----

namespace
{

constexpr uint32_t kSurfaceUnlock = 1, kEngineBufferFlush = 3, kEngineWrite = 6, kNewMemory = 8;
static_assert(kNewMemory == uint32_t(Source::kNewMemory) && kEngineWrite == uint32_t(Source::kEngineWrite));

// The engine's flush methods (slot 7 of their tables): [data, data + size), data at `data_offset` of the object and
// the size at +12.
void engine_flush(PPCContext &ctx, uint8_t *base, uint32_t data_offset, PPCFunc *original)
{
    const Guest guest = guest_of(base);
    const uint32_t object = ctx.r3.u32, data = guest.load32(object + data_offset), size = guest.load32(object + 12);
    original(ctx, base);
    bf::app::render::announce_virtual(data, data + size, kEngineBufferFlush);
}

} // namespace

// The surface unlock 82172708(surface): the whole texture of the surface (at +24).
REX_EXTERN(__imp__sub_82172708);
REX_HOOK_RAW(sub_82172708)
{
    const uint32_t texture = guest_of(base).load32(ctx.r3.u32 + 24);
    __imp__sub_82172708(ctx, base);
    bf::app::render::announce_texture(texture, base, kSurfaceUnlock);
}

// The particle step fn_827237E0 (emitter, c0724): for each of the `live` particles it returns, a 16 byte place (r9), a
// 16 byte order number (r10) and a 256 byte output record (r8).
//
// The order number says which particle of the frame before this one was, so that its light goes on from there; 10000 says
// that there was none. The caller asks for as many numbers as the effect had particles then. The step leaves out those
// that died since and counts down what is left to 0. For an effect that was not drawn in the frame before it is asked for
// none: once the first of its particles has died, the count is past 0 already, and every particle gets a number, of a
// particle that has nothing to do with it. A smoke that came into view took the light of another for as long as that
// lasted. Here such an effect gets 10000 for all, as it does while its first particle lives.
REX_EXTERN(__imp__sub_827237E0);
REX_HOOK_RAW(sub_827237E0)
{
    const uint32_t output = ctx.r8.u32, places = ctx.r9.u32, order = ctx.r10.u32;
    Guest guest = guest_of(base);
    const uint32_t ring = ctx.r4.u32, start_at = ctx.r1.u32 + 108, asked_at = ctx.r1.u32 + 116; // its 12th and 13th
    const uint32_t capacity = guest.load32(ring + 4), first = guest.load32(ring + 8), start = guest.load32(start_at);
    const uint32_t died = first < start ? capacity - start + first : first - start;
    if (died >= guest.load32(asked_at))
    {
        guest.store32(start_at, first);
        guest.store32(asked_at, 0);
    }
    __imp__sub_827237E0(ctx, base);
    const uint32_t live = ctx.r3.u32;
    bf::app::render::announce_virtual(places, places + live * 16, kEngineWrite);
    bf::app::render::announce_virtual(order, order + live * 16, kEngineWrite);
    bf::app::render::announce_virtual(output, output + live * 256, kEngineWrite);
}

// emitter_hide_low_curve_particles 825D3B18 (render, c0567): behind the step, for some effects, it takes the size out of
// the output records (r5) of the particles that are not to be seen. The reader of the stream may have read them already.
REX_EXTERN(__imp__sub_825D3B18);
REX_HOOK_RAW(sub_825D3B18)
{
    const Guest guest = guest_of(base);
    const uint32_t effects = ctx.r3.u32, count = ctx.r4.u32, output = ctx.r5.u32;
    __imp__sub_825D3B18(ctx, base);
    uint32_t live = 0;
    for (uint32_t i = 0; i < count; ++i)
        if (const uint32_t ring = guest.load32(guest.load32(effects + 4 * i) + 160))
            live += guest.load32(ring + 4) - guest.load32(ring + 12);
    bf::app::render::announce_virtual(output, output + live * 256, kEngineWrite);
}

// The culling of packed instances 825A74E0 (c0548): the stones along the edge of a broken wall ("EdgeModels", 823DC4C8)
// and the undergrowth (827AB008). Up to six jobs share one list and write the places of what is seen, 24 bytes each, to
// a vertex buffer of the frame. The undergrowth flushes that buffer before its draws. The wall's stones have none
// flushed, so they stayed where the card last had them: a row of stones in the air (TekRantGaming, 24 December 2026).
REX_EXTERN(__imp__sub_825A74E0);
REX_HOOK_RAW(sub_825A74E0)
{
    constexpr uint32_t kCapacity = 9516, kTaken = 9520, kPlaces = 9524, kPlaceBytes = 24;
    const uint32_t cull = ctx.r3.u32;
    __imp__sub_825A74E0(ctx, base);
    const Guest guest = guest_of(base);
    const uint32_t places = guest.load32(cull + kPlaces), taken_at = guest.load32(cull + kTaken);
    if (!places || !taken_at)
        return; // a list with nothing in it has no buffer
    const uint32_t taken = std::min(guest.load32(taken_at), guest.load32(cull + kCapacity));
    bf::app::render::announce_virtual(places, places + taken * kPlaceBytes, kEngineWrite);
}

// terrain_deformer_add_craters 825BDD28 (render, c0558): the height field (map +16, resolution at +232) as resolution
// squared 16 bit heights.
REX_EXTERN(__imp__sub_825BDD28);
REX_HOOK_RAW(sub_825BDD28)
{
    const Guest guest = guest_of(base);
    const uint32_t map = guest.load32(ctx.r3.u32);
    __imp__sub_825BDD28(ctx, base);
    if (!map)
        return;
    const uint32_t heights = guest.load32(map + 16), resolution = guest.load32(map + 232);
    bf::app::render::announce_virtual(heights, heights + resolution * resolution * 2, kEngineWrite);
}

// ---- memory newly given out ----
//
// The console's graphics card reads memory as it is when it draws. Ours keeps what it made of an address: textures,
// vertices, indices, resolved pictures. In the next map of a match a texture often gets the address, the size and the
// format that one of the map before had, and the engine's loaders fill new memory with no flush. So whatever is given
// out is announced: nothing that is kept of it is right any more. NativeXRenderer heard of it from the SDK's watch.
//
// All of the card's memory comes from one of two: XPhysicalAlloc 827D9010 (size) asks the kernel for pages, and the
// small blocks of XMemAlloc 82377B80 come from a heap in such pages, 82628858 (heap, size, where the size goes).
REX_EXTERN(__imp__sub_827D9010);
REX_HOOK_RAW(sub_827D9010)
{
    const uint32_t size = ctx.r3.u32;
    __imp__sub_827D9010(ctx, base);
    bf::app::render::announce_virtual(ctx.r3.u32, ctx.r3.u32 + size, kNewMemory);
}

REX_EXTERN(__imp__sub_82628858);
REX_HOOK_RAW(sub_82628858)
{
    const uint32_t size = ctx.r4.u32;
    __imp__sub_82628858(ctx, base);
    bf::app::render::announce_virtual(ctx.r3.u32, ctx.r3.u32 + size, kNewMemory);
}

// The two loaders that write into such memory with no flush. What they wrote is announced once it is there: the reader
// of the stream runs behind the game, and could have read the memory once more between the two.
//
// xenon_texture_load 8258F8F8 (render, c0540): a texture's file. The texture's bytes are at +12, its memory at +156.
REX_EXTERN(__imp__sub_8258F8F8);
REX_HOOK_RAW(sub_8258F8F8)
{
    __imp__sub_8258F8F8(ctx, base);
    const uint32_t texture = ctx.r3.u32;
    if (!texture)
        return;
    const Guest guest = guest_of(base);
    const uint32_t memory = guest.load32(texture + 156);
    bf::app::render::announce_virtual(memory, memory + guest.load32(texture + 12), kEngineWrite);
}

// 825BD120 (render, c0557): the ground of a map from its file, with the heights as at the craters above. The cells of a
// side are at +236.
REX_EXTERN(__imp__sub_825BD120);
REX_HOOK_RAW(sub_825BD120)
{
    __imp__sub_825BD120(ctx, base);
    const uint32_t map = ctx.r3.u32;
    if (!map)
        return;
    const Guest guest = guest_of(base);
    const uint32_t heights = guest.load32(map + 16), cells = guest.load32(map + 236);
    bf::app::render::announce_virtual(heights, heights + cells * cells * 2, kEngineWrite);
}

// The engine's two buffer flush methods.
REX_EXTERN(__imp__sub_825835B8);
REX_HOOK_RAW(sub_825835B8)
{
    engine_flush(ctx, base, 60, &__imp__sub_825835B8);
}

REX_EXTERN(__imp__sub_825849C8);
REX_HOOK_RAW(sub_825849C8)
{
    engine_flush(ctx, base, 56, &__imp__sub_825849C8);
}

// fn_82486B98 (xdk, c0391) copies into a texture with the game's memcpy fn_827BE2D0 and no flush: the water near a
// shore has such a texture. Each copy's destination is announced while it runs on this thread.
//
// Reborn hooks that memcpy itself (game_fixes.cpp, the host's memcpy for copies apart). render_build.py renames its
// hook in the object that is linked, and it runs in place of the original's body here. A program without Reborn's code
// (the host test) has the weak one below.
namespace
{
thread_local uint32_t t_in_82486B98 = 0;
}

REX_EXTERN(__imp__sub_82486B98);
REX_HOOK_RAW(sub_82486B98)
{
    ++t_in_82486B98;
    __imp__sub_82486B98(ctx, base);
    --t_in_82486B98;
}

REX_EXTERN(__imp__sub_827BE2D0);
extern "C" __attribute__((weak)) void bf_reborn_sub_827BE2D0(PPCContext &ctx, uint8_t *base)
{
    __imp__sub_827BE2D0(ctx, base);
}
REX_HOOK_RAW(sub_827BE2D0)
{
    const uint32_t destination = ctx.r3.u32, size = ctx.r5.u32;
    bf_reborn_sub_827BE2D0(ctx, base);
    if (t_in_82486B98)
        bf::app::render::announce_virtual(destination, destination + size, kEngineWrite);
}
