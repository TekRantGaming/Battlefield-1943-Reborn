// The reader of the stream (bind_play.h).
#include "bind_play.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>

#include <bf/runtime/clock.h>
#include <bf/runtime/log.h>

#include "bind_features.h"
#include "bind_render.h"
#include "bind_render_draw.h"
#include "bind_render_log.h"
#include "bind_render_session.h"
#include "bind_render_times.h"
#include "platform/core/threads/host_sleep.h"
#include "renderer/draw/src/draw_changes.h"
#include "renderer/draw/src/session.h"
#include "renderer/sync/src/cores.h"
#include "renderer/sync/src/refresh.h"
#include "renderer/sync/src/thread_name.h"
#include "waited_number.h"

#if defined(_WIN32)
#include <windows.h>
#endif
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace bf::app::render
{
namespace
{

namespace draw = bf::render::draw;
using bf::device::Fields;
using bf::device::State;
using draw::HostSession;
using namespace stream;

constexpr u32 kAll = 0xFFFFFFFFu;
// How many commands are played before the session's lock is free for a moment.
constexpr u32 kBatch = 256;
// So many draws behind one that waits for its pipeline are looked at for theirs.
constexpr u32 kAhead = 512;
// The reader looks for more so often before it sleeps.
constexpr u32 kSpins = 2000;
// The writer waits when the reader is so far behind.
constexpr u64 kMostBehind = u64(64) << 20;
// No frame waits longer for its refresh of the screen, whatever the game's limit says. In nanoseconds.
constexpr u64 kLongestPace = 100'000'000;

// ---- the state of the player ----

// What a device had when it called: the commands bring it up to date.
struct Shown
{
    State state;
    GuestSurface surfaces[5];
    Programs programs;
};

// A list that is being played, or the program's stream.
struct Playing
{
    Reader reader;
    u64 end = 0;
    u32 select = kAll;
    // What the device that runs it has again behind it.
    Fields fields;
    Programs programs;
    GuestSurface surfaces[5];
    const GuestSurface (*over)[5] = nullptr; // the surfaces its commands use, null: their own
    bool looked = false; // ahead, while it is being played
};

struct Range
{
    u32 address, size, source;
};
struct Microcode
{
    u32 type;
    u64 hash;
    std::vector<u8> bytes;
};

struct Ahead final : draw::LookAhead
{
    void ahead(HostSession &held) override;
};

// What one thread writes and another reads lies on a line of its own. While the reader waits for more it looks at the
// first of these again and again, and a line that the writer changes with every command would go back and forth.
constexpr std::size_t kLine = 64;

struct Player
{
    Writer writer; // the program's stream

    // The writer's, at each publish. The reader sleeps on `signal`, which changes with every reason to look again.
    alignas(kLine) std::atomic<u64> published{0};
    std::atomic<u32> signal{0};
    // The reader's, at each batch.
    alignas(kLine) WaitedNumber played;
    std::atomic<u64> swaps{0};
    std::atomic<bool> sleeping{false}, ended{true};

    alignas(kLine) std::atomic<u64> frame{0};
    std::atomic<bool> stop{false}, on{false};
    bool threaded = true, raise_priority = false;
    u32 spins = kSpins; // 0 on a PC with few cores
    bool own_vertices = true; // a draw has the vertices that came with it (DrawCall::own_vertices)
    std::thread thread;

    // The reader's side, under the session's lock.
    alignas(kLine) Reader reader;
    u64 end = 0; // of what is being played now
    Shown shown;
    // The call of the session's last draw, and what is new since then (draw/src/draw_changes.h).
    draw::DrawCall call;
    draw::DrawChanges changes;
    u64 own_serial = 0; // of the last draw with vertices of its own
    std::vector<std::unique_ptr<Playing>> lists; // `depth` of them are being played, each in the one before it
    std::size_t depth = 0;
    Ahead ahead;
    std::unique_ptr<Shown> guess;
    u64 looked_frame = ~u64(0); // the frame in which a draw outside any list looked ahead
    draw::ClearPlan clear;
    u64 frames = 0;
    bf::sync::Refresh refresh;
    bf::sync::Pace pace;
    PlayCounts counts;

    std::mutex news_mutex;
    std::vector<Range> ranges, ranges_taken;
    std::vector<Microcode> microcode, microcode_taken;
};

Player &player()
{
    static Player *const made = new Player(); // the game's threads may still write as the program ends
    return *made;
}

void wake(Player &p)
{
    p.signal.fetch_add(1);
    if (p.sleeping.load())
        p.signal.notify_one();
}

// ---- the commands ----

template <class T> const T &command_of(const Head &head)
{
    return static_cast<const T &>(head);
}

const u8 *take_surfaces(const Head &head, const u8 *at, Shown &shown)
{
    if (!(head.flags & kSurfaces))
        return at;
    std::memcpy(shown.surfaces, at, sizeof(shown.surfaces));
    return at + sizeof(shown.surfaces);
}

void note_surfaces(draw::DrawChanges &changes, const Head &head)
{
    changes.surfaces |= (head.flags & kSurfaces) != 0;
}

void name_programs(Shown &shown)
{
    bf::device::Sent &sent = shown.state.sent;
    sent.vertex_shader = shown.programs.vertex_shader;
    sent.pixel_shader = shown.programs.pixel_shader;
    sent.vertex_variant = shown.programs.vertex_variant;
    sent.mode = shown.programs.mode;
}

// Brings `shown` up to what the device had at this draw. Returns the place of the command's parts.
const u8 *take_state(const Draw &command, Shown &shown)
{
    const u8 *at = reinterpret_cast<const u8 *>(&command + 1);
    bf::device::Sent &sent = shown.state.sent;
    u8 *const fields = reinterpret_cast<u8 *>(static_cast<Fields *>(&shown.state));
    for (u32 left = command.lines; left; left &= left - 1)
    {
        const u32 line = u32(__builtin_ctz(left));
        std::memcpy(fields + line * kLineBytes, at, line_bytes(line));
        at += kLineBytes;
    }
    const auto groups = [&](u64 mask, u32 *to) {
        while (mask)
        {
            const u32 group = u32(__builtin_clzll(mask));
            std::memcpy(to + 16 * group, at, 64);
            at += 64;
            mask &= ~((u64(1) << 63) >> group);
        }
    };
    groups(command.vertex, &sent.constants[0]);
    groups(command.pixel, &sent.constants[1024]);
    for (u32 left = command.fetch; left;)
    {
        const u32 slot = u32(__builtin_clz(left));
        std::memcpy(&sent.fetch[6 * slot], at, 24);
        at += 24;
        left &= ~(0x80000000u >> slot);
    }
    if (command.flags & kBoolLoop)
    {
        std::memcpy(sent.bool_loop.data(), at, sizeof(sent.bool_loop));
        at += sizeof(sent.bool_loop);
    }
    if (command.flags & kClipPlanes)
    {
        std::memcpy(sent.clip_plane.data(), at, sizeof(sent.clip_plane));
        at += sizeof(sent.clip_plane);
    }
    if (command.flags & kPrograms)
    {
        std::memcpy(&shown.programs, at, sizeof(Programs));
        at += sizeof(Programs);
        name_programs(shown);
    }
    return take_surfaces(command, at, shown);
}

// The parts of the session's call that the commands change.
void set_programs(draw::DrawCall &call, const Programs &programs)
{
    call.program_control = programs.program_control;
    call.context_misc = programs.context_misc;
    call.interpolator_control = programs.interpolator_control;
    call.vertex_hash = programs.vertex_hash;
    call.pixel_hash = programs.pixel_hash;
    call.pixel_loaded = programs.pixel_loaded != 0;
}

void set_surfaces(draw::DrawCall &call, const Shown &shown, const GuestSurface (*over)[5])
{
    std::memcpy(call.surfaces, over ? *over : shown.surfaces, sizeof(call.surfaces));
}

void set_part(draw::DrawCall &call, const u8 *parts, u32 index)
{
    Part part;
    std::memcpy(&part, parts + index * sizeof(Part), sizeof(Part));
    call.part.draw.initiator = part.initiator;
    call.part.draw.dma_base = part.dma_base;
    call.part.draw.dma_size = part.dma_size;
    call.part.index_offset = part.index_offset;
}

bool left_out(const Head &head, u32 bin_mask, u32 select)
{
    return (head.flags & kPredicated) && !(bin_mask & select);
}

// BF_RENDER_SAME=check: what the writer left out has to be here already, word for word as the device sent it last.
std::atomic<u64> g_same_looked{0}, g_same_wrong{0};
[[gnu::noinline]] void check_left_out(const Draw &command, const bf::device::Sent &sent)
{
    u64 looked = g_same_looked.load(std::memory_order_relaxed), wrong = g_same_wrong.load(std::memory_order_relaxed);
    LeftOut left;
    const u8 *const end = reinterpret_cast<const u8 *>(&command) + command.bytes - sizeof(left);
    std::memcpy(&left, end, sizeof(left));
    const u8 *at = end - 64 * (__builtin_popcountll(left.vertex) + __builtin_popcountll(left.pixel)) - 24 * __builtin_popcountll(left.fetch);
    const auto compare = [&](u64 mask, const u32 *have, u32 words, const char *what) {
        while (mask)
        {
            const u32 number = u32(__builtin_clzll(mask));
            const u32 *const has = have + words * number;
            if (std::memcmp(has, at, 4 * words) != 0 && wrong++ < 20)
            {
                u32 word = 0;
                std::memcpy(&word, at, 4);
                bf::runtime::write_log(bf::runtime::LogLevel::error,
                                       "render: a draw left out the {} {}, and the reader has others: {:08X}..., not {:08X}...", what, number,
                                       has[0], word);
            }
            if (++looked % (u64(1) << 22) == 0)
                bf::runtime::write_log(bf::runtime::LogLevel::info,
                                       "render: {} million groups and streams left out, {} of them were not there", looked >> 20, wrong);
            at += 4 * words;
            mask &= ~((u64(1) << 63) >> number);
        }
    };
    compare(left.vertex, &sent.constants[0], 16, "vertex constants");
    compare(left.pixel, &sent.constants[1024], 16, "pixel constants");
    compare(left.fetch << 32, &sent.fetch[0], 6, "fetch constant");
    g_same_looked.store(looked, std::memory_order_relaxed);
    g_same_wrong.store(wrong, std::memory_order_relaxed);
}

void play_draw(Player &p, const Draw &command, Shown &shown, const GuestSurface (*over)[5], bool listed, u32 select)
{
    draw::DrawChanges &changes = p.changes;
    changes.vertex |= command.vertex;
    changes.pixel |= command.pixel;
    changes.fetch |= command.fetch;
    changes.lines |= command.lines;
    changes.bool_loop |= (command.flags & kBoolLoop) != 0;
    changes.clip_planes |= (command.flags & kClipPlanes) != 0;
    changes.programs |= (command.flags & kPrograms) != 0;
    changes.surfaces |= (command.flags & kSurfaces) != 0;
    const u8 *const parts = take_state(command, shown);
    if (command.flags & kLeftOut) [[unlikely]]
        check_left_out(command, shown.state.sent);
    if (!command.parts)
        return;
    if (left_out(command, command.bin_mask, select))
    {
        ++p.counts.skipped;
        return;
    }
    draw::DrawCall &call = p.call;
    call.own_vertices = {};
    if (command.vertex_bytes && p.own_vertices)
        call.own_vertices = {command.vertices, command.vertices + command.vertex_bytes, ++p.own_serial};
    else if (command.vertex_bytes)
        announce_range_locked(command.vertices, command.vertex_bytes, kSourceOther);
    call.state = &shown.state;
    call.frame = p.frames;
    call.changes = &changes;
    if (changes.programs)
        set_programs(call, shown.programs);
    if (changes.surfaces)
        set_surfaces(call, shown, over);
    HostSession *const held = session();
    for (u32 i = 0; i < command.parts; ++i)
    {
        set_part(call, parts, i);
        held->draw(call);
        changes.none();
    }
    if (listed)
        p.counts.listed += command.parts;
}

void play_clear(Player &p, const Clear &command, Shown &shown, const GuestSurface (*over)[5], u32 select)
{
    note_surfaces(p.changes, command);
    const u8 *at = take_surfaces(command, reinterpret_cast<const u8 *>(&command + 1), shown);
    if (left_out(command, command.bin_mask, select))
    {
        ++p.counts.skipped;
        return;
    }
    p.clear.ops.resize(command.operations);
    std::memcpy(p.clear.ops.data(), at, command.operations * sizeof(draw::ClearOp));
    std::memcpy(p.clear.color, command.color, sizeof(p.clear.color));
    p.clear.z = command.z;
    p.clear.stencil = u8(command.stencil);
    InPhase in(Phase::kClears);
    session()->clear(p.clear, over ? *over : shown.surfaces);
}

void play_resolve(Player &p, const Resolve &command, Shown &shown, const GuestSurface (*over)[5], u32 select)
{
    note_surfaces(p.changes, command);
    take_surfaces(command, reinterpret_cast<const u8 *>(&command + 1), shown);
    if (left_out(command, command.bin_mask, select))
    {
        ++p.counts.skipped;
        return;
    }
    const GuestSurface(&surfaces)[5] = over ? *over : shown.surfaces;
    const draw::HostResolveCall &call = command.call;
    // The surface it reads: the bound one of index flags & 7, at most 4.
    {
        InPhase in(Phase::kEffects);
        features_resolve_before(command.link, surfaces[std::min(call.flags & 7u, 4u)],
                                call.has_texture ? call.fetch : nullptr, call.level, call.slice);
    }
    {
        InPhase in(Phase::kResolves);
        session()->resolve(command.plan, call, surfaces);
    }
    u32 cleared = 0, bytes = 0;
    InPhase in(Phase::kEffects);
    if (features_resolve_after(p.reader.read, cleared, bytes))
        announce_range_locked(cleared, bytes, kSourceFlushedZero);
}

void play_run(Player &p, const Run &command, Shown &shown, const GuestSurface (*over)[5], u32 select);

void play_command(Player &p, const Head &head, Shown &shown, const GuestSurface (*over)[5], bool listed, u32 select)
{
    switch (head.op)
    {
    case Op::kDraw: play_draw(p, command_of<Draw>(head), shown, over, listed, select); break;
    case Op::kClear: play_clear(p, command_of<Clear>(head), shown, over, select); break;
    case Op::kResolve: play_resolve(p, command_of<Resolve>(head), shown, over, select); break;
    // A list run by a list has the select of the outer run.
    case Op::kRun: play_run(p, command_of<Run>(head), shown, over, listed ? select : command_of<Run>(head).select); break;
    default: break;
    }
}

// Behind kNext: the next chunk.
void turn_page(Reader &reader)
{
    const Head &head = reader.head();
    reader.read += head.bytes;
    reader.chunk = command_of<Next>(head).chunk;
    reader.at = reader.chunk->data;
}

// Begins a list: `shown` stays what the device that runs it had, and is kept for what follows the list.
void enter_list(Playing &playing, const Run &command, Shown &shown, const GuestSurface (*over)[5], u32 select)
{
    take_surfaces(command, reinterpret_cast<const u8 *>(&command + 1), shown);
    playing.reader.chunk = command.list->writer.first();
    playing.reader.at = playing.reader.chunk ? playing.reader.chunk->data : nullptr;
    playing.reader.read = 0;
    playing.end = command.list->bytes;
    playing.select = select;
    playing.looked = false;
    playing.fields = shown.state;
    playing.programs = shown.programs;
    std::memcpy(playing.surfaces, shown.surfaces, sizeof(playing.surfaces));
    // The surfaces of the device that runs the list, when it has one bound (NativeXRenderer's D131).
    bool bound = false;
    for (const GuestSurface &surface : playing.surfaces)
        bound = bound || surface.object;
    playing.over = over ? over : bound ? &playing.surfaces : nullptr;
}

void leave(const Playing &playing, Shown &shown)
{
    static_cast<Fields &>(shown.state) = playing.fields;
    shown.programs = playing.programs;
    name_programs(shown);
    std::memcpy(shown.surfaces, playing.surfaces, sizeof(shown.surfaces));
}

// The commands of a list, with the fields and the surfaces that its own device had. What it sent stays sent, as on the
// console: the constants and the fetch slots of the device that runs it are those of the list after it.
void play_run(Player &p, const Run &command, Shown &shown, const GuestSurface (*over)[5], u32 select)
{
    ++p.counts.runs;
    if (p.lists.size() == p.depth)
        p.lists.push_back(std::make_unique<Playing>());
    Playing &playing = *p.lists[p.depth++];
    enter_list(playing, command, shown, over, select);
    p.changes.surfaces = true; // those of `over`, or of the list
    while (playing.reader.read < playing.end)
    {
        const Head &head = playing.reader.head();
        if (head.op == Op::kNext)
        {
            turn_page(playing.reader);
            continue;
        }
        play_command(p, head, shown, playing.over, true, select);
        playing.reader.pass(head);
    }
    leave(playing, shown);
    p.changes.lines = ~0u;
    p.changes.programs = p.changes.surfaces = true;
    --p.depth;
}

// ---- the look ahead ----

// The draws from `reader` on, up to `end`: each asks for its pipeline. The command at `reader` is being played.
u32 look(Player &p, HostSession &held, Reader reader, u64 end, Shown &shown, const GuestSurface (*over)[5], bool listed,
         u32 select, bool first, u32 left)
{
    while (left && reader.read < end)
    {
        const Head &head = reader.head();
        if (head.op == Op::kNext)
        {
            turn_page(reader);
            continue;
        }
        if (head.op == Op::kDraw)
        {
            const Draw &command = command_of<Draw>(head);
            const u8 *const parts = take_state(command, shown);
            if (!first && command.parts && !left_out(command, command.bin_mask, select))
            {
                --left;
                draw::DrawCall call; // not the player's: a draw that asks counts for nothing
                call.state = &shown.state;
                call.frame = p.frames;
                set_programs(call, shown.programs);
                set_surfaces(call, shown, over);
                for (u32 i = 0; i < command.parts; ++i)
                {
                    set_part(call, parts, i);
                    held.ask(call);
                }
            }
        }
        else if (head.op == Op::kClear)
            take_surfaces(head, reinterpret_cast<const u8 *>(&command_of<Clear>(head) + 1), shown);
        else if (head.op == Op::kResolve)
            take_surfaces(head, reinterpret_cast<const u8 *>(&command_of<Resolve>(head) + 1), shown);
        else if (head.op == Op::kRun && !first)
        {
            const Run &command = command_of<Run>(head);
            const u32 inside = listed ? select : command.select;
            const auto playing = std::make_unique<Playing>();
            enter_list(*playing, command, shown, over, inside);
            left = look(p, held, playing->reader, playing->end, shown, playing->over, true, inside, false, left);
            leave(*playing, shown);
        }
        reader.pass(head);
        first = false;
    }
    return left;
}

// The first draw of a list that waits for its pipeline looks through the rest of the list and what follows it. A draw
// outside any list does so once a frame.
void Ahead::ahead(HostSession &held)
{
    Player &p = player();
    if (p.depth ? p.lists[p.depth - 1]->looked : p.looked_frame == p.frames)
        return;
    if (p.depth)
        p.lists[p.depth - 1]->looked = true;
    else
        p.looked_frame = p.frames;
    if (!p.guess)
        p.guess = std::make_unique<Shown>();
    Shown &shown = *p.guess;
    shown = p.shown;
    u32 left = kAhead;
    for (std::size_t i = p.depth; i-- > 0 && left;)
    {
        const Playing &playing = *p.lists[i];
        left = look(p, held, playing.reader, playing.end, shown, playing.over, true, playing.select, true, left);
        leave(playing, shown);
    }
    if (left)
        look(p, held, p.reader, p.end, shown, nullptr, false, kAll, true, left);
}

// ---- the news ----

void take_news_locked(Player &p)
{
    {
        std::lock_guard<std::mutex> hold(p.news_mutex);
        if (p.ranges.empty() && p.microcode.empty())
            return;
        p.ranges_taken.swap(p.ranges);
        p.microcode_taken.swap(p.microcode);
    }
    for (const Range &range : p.ranges_taken)
        announce_range_locked(range.address, range.size, range.source);
    p.ranges_taken.clear();
    for (const Microcode &one : p.microcode_taken)
        session()->maker().Add({u8(one.type), one.hash}, one.bytes.data(), one.bytes.size());
    p.microcode_taken.clear();
}

// ---- the reader ----

// Fences pass up to here.
void tell_played(Player &p, u64 place)
{
    p.played.store(place);
}

void lock_session(std::unique_lock<std::mutex> &hold)
{
    InPhase in(Phase::kLock);
    hold.lock();
}

u64 clock_ns()
{
    return u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                   .count());
}

// The game holds its frames to the screen (its lock at 30 a second): what follows its Swap waits here until the frame's
// refresh. Without the session's lock.
void keep_pace(Player &p, const stream::Swap &swap)
{
    u64 now = clock_ns();
    p.refresh.rate(refresh_period(), now);
    const u64 target = p.pace.target(p.refresh.at(now), swap.interval, swap.threshold);
    if (p.pace.at_once())
        return;
    InPhase in(Phase::kLimit);
    for (const u64 end = std::min(p.refresh.time_of(target), now + kLongestPace); now < end && !p.stop.load();
         now = clock_ns())
        bf::platform::threads::host_sleep_for_us(std::min<u64>((end - now) / 1000 + 1, 20'000));
}

// The time base as the game's own code reads it, in the game's byte order.
void write_stamp(const Stamp &command)
{
    const u64 now = __builtin_bswap64(bf::runtime::TimeBase::QueryGuestTickCount());
    std::memcpy(command.to, &now, sizeof(now));
}

// Plays the stream up to `place`, which was published. Only one thread at a time.
void play_to(Player &p, u64 place)
{
    p.end = place;
    while (p.reader.read < place)
    {
        overlay_ahead();
        std::unique_lock<std::mutex> hold(session_mutex(), std::defer_lock);
        lock_session(hold);
        HostSession *const held = session();
        if (!held)
        {
            // The end: the calls are dropped, and nothing waits for them.
            p.reader.read = place;
            tell_played(p, place);
            return;
        }
        take_news_locked(p);
        if (!p.reader.chunk)
        {
            p.reader.chunk = p.writer.first();
            p.reader.at = p.reader.chunk->data;
        }
        for (u32 commands = 0; commands < kBatch && p.reader.read < place; ++commands)
        {
            const Head &head = p.reader.head();
            switch (head.op)
            {
            case Op::kNext:
            {
                Chunk *const old = p.reader.chunk;
                turn_page(p.reader);
                give_chunk(old);
                continue;
            }
            case Op::kSwap:
            {
                p.frames = frame_swapped_locked();
                p.swaps.fetch_add(1, std::memory_order_relaxed);
                const stream::Swap &swap = command_of<stream::Swap>(head);
                if (!swap.interval)
                    break;
                hold.unlock();
                tell_played(p, p.reader.read);
                keep_pace(p, swap);
                lock_session(hold);
                if (!session())
                {
                    p.reader.pass(head);
                    continue;
                }
                break;
            }
            case Op::kStamp: write_stamp(command_of<Stamp>(head)); break;
            case Op::kPresent:
            {
                const stream::Present &shown = command_of<stream::Present>(head);
                hold.unlock();
                // The present waits for the graphics card. What is in front of it is played, so its fences pass now.
                tell_played(p, p.reader.read);
                present_frame(shown.texture, shown.fetch1, shown.fetch3, shown.number);
                lock_session(hold);
                if (!session())
                {
                    p.reader.pass(head);
                    continue;
                }
                break;
            }
            case Op::kRun:
                play_command(p, head, p.shown, nullptr, false, kAll);
                leave_list(command_of<Run>(head).list);
                break;
            default: play_command(p, head, p.shown, nullptr, false, kAll); break;
            }
            p.reader.pass(head);
        }
        p.counts.bytes = p.reader.read;
        tell_played(p, p.reader.read);
    }
}

void run()
{
    Player &p = player();
    bf::name_this_thread("BF Draw");
#if defined(_WIN32)
    if (p.raise_priority)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
    for (;;)
    {
        const u32 seen = p.signal.load();
        const bool stop = p.stop.load();
        const u64 place = p.published.load(std::memory_order_acquire);
        if (p.reader.read < place)
        {
            play_to(p, place);
            continue;
        }
        if (stop)
            break;
        InPhase in(Phase::kStream);
        bool more = false;
        for (u32 i = 0; i < p.spins && !more; ++i)
        {
#if defined(__SSE2__)
            _mm_pause();
#endif
            more = p.signal.load(std::memory_order_relaxed) != seen;
        }
        if (more)
            continue;
        ++p.counts.slept;
        p.sleeping.store(true);
        p.signal.wait(seen);
        p.sleeping.store(false);
    }
    p.ended.store(true);
}

} // namespace

void play_start(bool raise_priority, u32 spin_cores)
{
    Player &p = player();
    if (p.on.load())
        return;
    p.raise_priority = raise_priority;
    p.spins = bf::processor_cores() >= spin_cores ? kSpins : 0;
    const char *threaded = std::getenv("BF_RENDER_THREAD");
    p.threaded = !(threaded && threaded[0] == '0');
    // The look for changes that nobody announced (BF_RENDER_CHECK) goes by the announcements.
    const char *own = std::getenv("BF_RENDER_OWN_VERTICES");
    p.own_vertices = !(own && own[0] == '0') && !check_wanted();
    p.stop.store(false);
    {
        std::lock_guard<std::mutex> hold(session_mutex());
        session()->set_look_ahead(&p.ahead);
    }
    p.on.store(true);
    if (p.threaded)
    {
        p.ended.store(false);
        p.thread = std::thread(run);
    }
    bf::runtime::write_log(bf::runtime::LogLevel::info, "render: the game's calls are played {}{}",
                           !p.threaded     ? "on the thread that calls"
                           : raise_priority ? "by a thread of our own, one step above normal"
                                            : "by a thread of our own",
                           p.spins ? "" : ", which sleeps at once: this PC has few cores");
}

void play_stop()
{
    Player &p = player();
    if (!p.on.exchange(false))
        return;
    if (p.threaded)
    {
        p.stop.store(true);
        wake(p);
        // The reader may be in a call that this thread, the UI's, must answer. It is not waited for then.
        for (u32 i = 0; i < 100 && !p.ended.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (p.ended.load())
            p.thread.join();
        else
            p.thread.detach();
    }
    p.played.wake();
}

Writer &program_stream()
{
    return player().writer;
}

u64 publish()
{
    Player &p = player();
    const u64 place = p.writer.written();
    if (place == p.published.load(std::memory_order_relaxed))
        return place;
    if (bf::sync::timeline_on())
        bf::sync::timeline_add(bf::sync::Moment::kPublished, bf::sync::timeline_now(), 0);
    p.published.store(place, std::memory_order_release);
    if (!p.threaded)
    {
        play_to(p, place);
        return place;
    }
    wake(p);
    const auto too_far = [&] { return place - p.played.load(std::memory_order_acquire) > kMostBehind && p.on.load(); };
    if (too_far())
    {
        InPhase in(Phase::kRoom);
        while (too_far())
            std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    return place;
}

u64 played()
{
    return player().played.load(std::memory_order_acquire);
}

void wait_played(u64 place)
{
    Player &p = player();
    InPhase in(Phase::kPlayed);
    for (u64 at = p.played.load(std::memory_order_acquire); at < place && p.on.load();
         at = p.played.load(std::memory_order_acquire))
        p.played.wait(at, [&] { return p.on.load(); });
}

void drain() { wait_played(publish()); }

u64 stream_frame()
{
    return player().frame.load(std::memory_order_relaxed);
}

void next_stream_frame()
{
    player().frame.fetch_add(1, std::memory_order_relaxed);
}

u64 swaps_played() { return player().swaps.load(std::memory_order_relaxed); }

void tell_range(u32 gpu_address, u32 size, u32 source)
{
    if (!size)
        return;
    Player &p = player();
    std::lock_guard<std::mutex> hold(p.news_mutex);
    p.ranges.push_back({gpu_address, size, source});
}

void tell_microcode(u32 type, u64 hash, const void *microcode, u32 size)
{
    Microcode one;
    one.type = type;
    one.hash = hash;
    one.bytes.assign(static_cast<const u8 *>(microcode), static_cast<const u8 *>(microcode) + size);
    Player &p = player();
    std::lock_guard<std::mutex> hold(p.news_mutex);
    p.microcode.push_back(std::move(one));
}

SameCounts same_counts()
{
    return {g_same_looked.load(std::memory_order_relaxed), g_same_wrong.load(std::memory_order_relaxed)};
}

PlayCounts play_counts()
{
    Player &p = player();
    return p.counts;
}

} // namespace bf::app::render
