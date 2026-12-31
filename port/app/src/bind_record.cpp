// The writer's side of the stream (bind_record.h).
#include "bind_record.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <bf/runtime/log.h>

#include "bind_play.h"
#include "bind_render.h"
#include "bind_render_draw.h"
#include "renderer/cmdbuf/src/command_lists.h"
#include "renderer/device/src/broken_bones.h"
#include "renderer/device/src/context.h"
#include "renderer/draw/src/programs.h"
#include "renderer/draw/src/resolve.h"
#include "renderer/shaders/keys.h"

namespace bf::app::render
{
namespace
{

namespace cb = bf::render::cmdbuf;
namespace draw = bf::render::draw;
using bf::device::Fields;
using bf::device::Guest;
using bf::device::State;
using namespace stream;

constexpr u32 kTextureFetch = 28; // of a texture object: its fetch constant
constexpr u32 kPhysicalView = 0xA0000000;
constexpr u64 kPhysicalBytes = 0x20000000;
// So many commands may stand unseen by the reader.
constexpr u32 kUnseen = 24;
// Lists kept for buffers that were not used for a while go first.
constexpr std::size_t kLists = 1024;
constexpr u64 kUnusedFrames = 600;

struct Counts
{
    std::atomic<u64> kept{0}, lost{0}, unknown{0};
};
Counts g_counts;

// ---- the program's stream ----

// The game has one thread at a time on its main device. This lock costs nothing then, and keeps the stream whole if
// another device ever draws beside it.
std::atomic<bool> g_writing{false};
u32 g_unseen = 0;       // commands since the last publish
u32 g_last_device = 0;  // that wrote
u32 g_runs = 0;         // how many lists were run

std::atomic<Same> &same_ones()
{
    static std::atomic<Same> same = []
    {
        const char *const text = std::getenv("BF_RENDER_SAME");
        return !text ? Same::kLeftOut : *text == '1' ? Same::kAgain : *text == 'c' ? Same::kCheck : Same::kLeftOut;
    }();
    return same;
}

struct Writing
{
    Writing()
    {
        while (g_writing.exchange(true, std::memory_order_acquire))
            g_writing.wait(true, std::memory_order_relaxed);
    }
    ~Writing()
    {
        g_writing.store(false, std::memory_order_release);
        g_writing.notify_one();
    }
    Writing(const Writing &) = delete;
    Writing &operator=(const Writing &) = delete;
};

u64 publish_locked()
{
    g_unseen = 0;
    return publish();
}

// ---- the shaders ----

// The hash of the microcode at an address, checked once a frame: a level's shaders go and others take their place.
struct Hashes
{
    struct One
    {
        u32 address = 0, bytes = 0;
        u64 frame = ~u64(0), hash = 0;
    };
    static constexpr u32 kPlaces = 2048;
    std::vector<One> ones = std::vector<One>(kPlaces);
};

std::mutex g_told_mutex;
std::unordered_set<u64> g_told; // the microcode the reader's maker was given

u64 microcode_hash(u32 type, const draw::ProgramRange &range, const Guest &guest, u64 frame)
{
    const u32 physical = range.address & 0x1FFFFFFF;
    if (!range.bytes || u64(physical) + range.bytes > kPhysicalBytes)
        return 0;
    static thread_local Hashes t_hashes;
    Hashes::One &one = t_hashes.ones[(range.address >> 5) * 0x9E3779B1u >> 21];
    if (one.address == range.address && one.bytes == range.bytes && one.frame == frame)
        return one.hash;
    const u8 *const code = guest.host(kPhysicalView + physical);
    const u64 hash = bf_shaders::MicrocodeHash(code, range.bytes);
    const bool known = one.address == range.address && one.bytes == range.bytes && one.hash == hash;
    one = {range.address, range.bytes, frame, hash};
    if (!known)
    {
        bool fresh;
        {
            std::lock_guard<std::mutex> hold(g_told_mutex);
            fresh = g_told.insert(hash ^ (u64(type) << 63)).second;
        }
        if (fresh)
            tell_microcode(type, hash, code, range.bytes);
    }
    return hash;
}

// BF_RENDER_BONES=1 (renderer/device/src/broken_bones.h): a line for each of the first draws with broken bones, and one for
// what stands in their place 20 ms later.
[[gnu::noinline]] void tell_broken_bones(const Guest &guest, const Programs &programs, u64 frame)
{
    // Particles and other draws of many small things take all 180 vectors always, however few of them they fill and use.
    // A soldier, a weapon, a vehicle or a house takes as many as it has.
    constexpr u32 kAll = 180;
    using Clock = std::chrono::steady_clock;
    static thread_local bf::device::BrokenBones again;
    static thread_local Clock::time_point again_at;
    if (again.broken && Clock::now() >= again_at)
    {
        const bf::device::BrokenBones now = bf::device::find_broken(guest.host(again.from), again.from, again.vectors);
        bf::runtime::write_log(bf::runtime::LogLevel::warn, "render: broken bones at {:08X}, 20 ms later: {} of {} vectors were broken, {} are now",
                               again.from, again.broken, again.vectors, now.broken);
        again.broken = 0;
    }
    const bf::device::BrokenBones bones = std::exchange(bf::device::t_broken_bones, {});
    if (!bones.broken || bones.vectors >= kAll)
        return;
    const u64 number = bf::device::g_broken_bones.fetch_add(1, std::memory_order_relaxed) + 1;
    if (number > 200 && (number & (number - 1)) != 0)
        return;
    bf::runtime::write_log(bf::runtime::LogLevel::warn,
                           "render: broken bones {}: vertex shader {:016X}, pixel shader {:016X}, frame {}: {} of {} vectors at {:08X}, the first bone is {}: "
                           "{:08X} {:08X} {:08X} {:08X}, {:08X} {:08X} {:08X} {:08X}, {:08X} {:08X} {:08X} {:08X}",
                           number, programs.vertex_hash, programs.pixel_hash, frame, bones.broken, bones.vectors, bones.from, bones.first, bones.words[0],
                           bones.words[1], bones.words[2], bones.words[3], bones.words[4], bones.words[5], bones.words[6], bones.words[7],
                           bones.words[8], bones.words[9], bones.words[10], bones.words[11]);
    if (!again.broken)
        again = bones, again_at = Clock::now() + std::chrono::milliseconds(20);
}

const Programs &bound_programs(Device &device, const Guest &guest)
{
    const State &state = device.state;
    Device::Bound &bound = device.bound;
    const u32 vertex = state.programs.vertex_shader.value, pixel = state.programs.pixel_shader.value;
    const u64 frame = stream_frame();
    if (bound.vertex != vertex || bound.pixel != pixel || bound.frame != frame)
    {
        const draw::ProgramRegisters p = draw::program_registers(
            vertex, pixel, device.interpolators, [&](u32 address) { return guest.load32(address); });
        if (p.pixel)
            device.interpolators = p.interpolator_control;
        bound.vertex = vertex;
        bound.pixel = pixel;
        bound.frame = frame;
        bound.programs.program_control = p.program_control;
        bound.programs.context_misc = p.context_misc;
        bound.programs.interpolator_control = p.interpolator_control;
        bound.programs.pixel_loaded = p.pixel;
        bound.programs.vertex_hash =
            p.vertex ? microcode_hash(u32(bf_shaders::ShaderType::kVertex), p.vertex_range, guest, frame) : 0;
        bound.programs.pixel_hash =
            p.pixel ? microcode_hash(u32(bf_shaders::ShaderType::kPixel), p.pixel_range, guest, frame) : 0;
    }
    if (bf::device::look_at_bones()) [[unlikely]]
        tell_broken_bones(guest, bound.programs, frame);
    bound.programs.vertex_shader = state.sent.vertex_shader;
    bound.programs.pixel_shader = state.sent.pixel_shader;
    bound.programs.vertex_variant = state.sent.vertex_variant;
    bound.programs.mode = state.sent.mode;
    return bound.programs;
}

// ---- the lists ----

std::mutex g_lists_mutex;
std::unordered_map<u32, List *> g_lists; // each holds its list

List *find_list(u32 buffer)
{
    std::lock_guard<std::mutex> hold(g_lists_mutex);
    const auto found = g_lists.find(buffer);
    return found == g_lists.end() ? nullptr : found->second;
}

// ---- the commands ----

// The predicate of a recorded command. The device that draws for the program runs all of its own.
void predicate(const State &state, const Guest &guest, bool recording, u16 &flags, u32 &bin_mask)
{
    bin_mask = 0xFFFFFFFFu;
    if (!recording || !guest.load32(state.device + cb::at::kPredicate))
        return;
    flags |= kPredicated;
    bin_mask = guest.load32(state.device + cb::at::kBinMaskLow);
}

struct Surfaces
{
    GuestSurface now[5];
    u32 words[5][4] = {}; // Carried::surface_words
    bool changed = false;

    Surfaces(Writer &writer, const State &state, const Guest &guest)
    {
        // Most draws have the surfaces of the one before, and the words of the objects say so.
        for (u32 i = 0; i < 5; ++i)
            if (const u32 object = state.targets.surface.value[i])
            {
                words[i][0] = object;
                guest.read(object + draw::kSurfaceInfoWords, &words[i][1], 8);
                guest.read(object + draw::kSurfaceSizeWord, &words[i][3], 4);
            }
        if (!writer.carried.all_surfaces && !std::memcmp(words, writer.carried.surface_words, sizeof(words)))
            return;
        GuestSurface bound[5];
        bound_surfaces_of(guest, state, bound);
        // Field by field, so that the bytes between them are always 0 and may be compared.
        std::memset(static_cast<void *>(now), 0, sizeof(now));
        for (u32 i = 0; i < 5; ++i)
        {
            now[i].object = bound[i].object;
            now[i].surface_info = bound[i].surface_info;
            now[i].info = bound[i].info;
            now[i].width = bound[i].width;
            now[i].height = bound[i].height;
            now[i].depth = bound[i].depth;
        }
        changed = writer.carried.all_surfaces || std::memcmp(now, writer.carried.surfaces, sizeof(now)) != 0;
        if (!changed)
            std::memcpy(writer.carried.surface_words, words, sizeof(words));
    }
    u32 bytes() const { return changed ? u32(sizeof(now)) : 0u; }
    u8 *write(Writer &writer, u8 *at)
    {
        if (!changed)
            return at;
        std::memcpy(at, now, sizeof(now));
        std::memcpy(writer.carried.surfaces, now, sizeof(now));
        std::memcpy(writer.carried.surface_words, words, sizeof(words));
        writer.carried.all_surfaces = false;
        return at + sizeof(now);
    }
};

// The changes and the parts, into `writer`. The program's stream is held by the caller. Every processor that the program
// runs on (x86-64-v2) counts bits by itself.
#if defined(__x86_64__)
[[gnu::target("popcnt")]]
#endif
void write_draw(Writer &writer, Device &device, const Guest &guest, const DrawPart *parts, u32 count, u32 vertices,
                u32 bytes, bool recording)
{
    State &state = device.state;
    Carried &carried = writer.carried;
    bf::device::Written &written = state.written;
    Draw command;
    command.op = Op::kDraw;
    command.flags = 0;
    if (!recording && device.runs != g_runs)
    {
        device.runs = g_runs;
        device.reader_has = {};
    }
    const Same same = same_ones().load(std::memory_order_relaxed);
    if (same == Same::kAgain) [[unlikely]]
        device.reader_has = {};
    command.vertex = written.vertex | (written.same_vertex & ~device.reader_has.vertex);
    command.pixel = written.pixel | (written.same_pixel & ~device.reader_has.pixel);
    command.fetch = written.fetch;
    if (written.bool_loop)
        command.flags |= kBoolLoop;
    if (written.clip_plane)
        command.flags |= kClipPlanes;
    if (!recording && g_last_device != state.device)
    {
        // What another device sent is not this one's.
        g_last_device = state.device;
        command.vertex = command.pixel = ~u64(0);
        command.fetch = ~0u;
        command.flags |= kBoolLoop | kClipPlanes;
    }
    device.reader_has.vertex |= command.vertex;
    device.reader_has.pixel |= command.pixel;
    command.lines = take_changed_lines(carried, state);
    const Programs &programs = bound_programs(device, guest);
    if (carried.all || std::memcmp(&programs, &carried.programs, sizeof(Programs)) != 0)
        command.flags |= kPrograms;
    Surfaces surfaces(writer, state, guest);
    if (surfaces.changed)
        command.flags |= kSurfaces;
    command.parts = count;
    predicate(state, guest, recording, command.flags, command.bin_mask);
    command.vertices = vertices;
    command.vertex_bytes = bytes;
    const bf::device::Sent &sent = state.sent;
    const u32 groups = u32(__builtin_popcountll(command.vertex) + __builtin_popcountll(command.pixel));
    LeftOut left_out;
    u32 left_out_bytes = 0;
    if (same == Same::kCheck) [[unlikely]]
    {
        left_out = {written.same_vertex & ~command.vertex, written.same_pixel & ~command.pixel, written.same_fetch & ~command.fetch};
        if (const int all = __builtin_popcountll(left_out.vertex) + __builtin_popcountll(left_out.pixel); all || left_out.fetch)
        {
            left_out_bytes = 64 * u32(all) + 24 * u32(__builtin_popcountll(left_out.fetch)) + u32(sizeof(LeftOut));
            command.flags |= kLeftOut;
        }
    }
    const u32 size = left_out_bytes + aligned(
        sizeof(Draw) + u64(kLineBytes) * (u32(__builtin_popcount(command.lines)) + groups) +
        24 * u64(__builtin_popcount(command.fetch)) + (command.flags & kBoolLoop ? sizeof(sent.bool_loop) : 0) +
        (command.flags & kClipPlanes ? sizeof(sent.clip_plane) : 0) +
        (command.flags & kPrograms ? sizeof(Programs) : 0) + surfaces.bytes() + u64(count) * sizeof(Part));
    command.bytes = size;
    u8 *at = writer.room(size);
    std::memcpy(at, &command, sizeof(command));
    at += sizeof(command);
    const u8 *const fields = reinterpret_cast<const u8 *>(static_cast<const Fields *>(&state));
    for (u32 left = command.lines; left; left &= left - 1)
    {
        const u32 line = u32(__builtin_ctz(left));
        std::memcpy(at, fields + line * kLineBytes, line_bytes(line));
        at += kLineBytes;
    }
    const auto copy_groups = [&](u64 mask, const u32 *from) {
        while (mask)
        {
            const u32 group = u32(__builtin_clzll(mask));
            std::memcpy(at, from + 16 * group, 64);
            at += 64;
            mask &= ~((u64(1) << 63) >> group);
        }
    };
    copy_groups(command.vertex, &sent.constants[0]);
    copy_groups(command.pixel, &sent.constants[1024]);
    const auto copy_slots = [&](u32 left) {
        while (left)
        {
            const u32 slot = u32(__builtin_clz(left));
            std::memcpy(at, &sent.fetch[6 * slot], 24);
            at += 24;
            left &= ~(0x80000000u >> slot);
        }
    };
    copy_slots(command.fetch);
    if (command.flags & kBoolLoop)
    {
        std::memcpy(at, sent.bool_loop.data(), sizeof(sent.bool_loop));
        at += sizeof(sent.bool_loop);
    }
    if (command.flags & kClipPlanes)
    {
        std::memcpy(at, sent.clip_plane.data(), sizeof(sent.clip_plane));
        at += sizeof(sent.clip_plane);
    }
    if (command.flags & kPrograms)
    {
        std::memcpy(at, &programs, sizeof(Programs));
        at += sizeof(Programs);
        carried.programs = programs;
    }
    at = surfaces.write(writer, at);
    for (u32 i = 0; i < count; ++i)
    {
        const Part part{parts[i].draw.initiator, parts[i].draw.dma_base, parts[i].draw.dma_size, parts[i].index_offset};
        std::memcpy(at, &part, sizeof(part));
        at += sizeof(part);
    }
    if (left_out_bytes) [[unlikely]]
    {
        at += (0 - reinterpret_cast<std::uintptr_t>(at)) & 7;
        copy_groups(left_out.vertex, &sent.constants[0]);
        copy_groups(left_out.pixel, &sent.constants[1024]);
        copy_slots(u32(left_out.fetch));
        std::memcpy(at, &left_out, sizeof(left_out));
    }
    carried.all = false;
    written = {};
    writer.commit(size);
}

bool anything_written(const bf::device::Written &w)
{
    return w.vertex || w.pixel || w.same_vertex || w.same_pixel || w.fetch || w.bool_loop || w.clip_plane;
}

// A command of a program's device: those before it may be played by now.
void before_program_command()
{
    if (++g_unseen >= kUnseen)
        publish_locked();
}

template <class Write> void write_command(Device &device, const Guest &guest, Write write)
{
    // A list is written by one thread, so it counts for itself: five threads record at once.
    if (List *const list = device.list)
    {
        write(list->writer, true);
        ++list->commands;
        return;
    }
    // Nobody reads the stream before the renderer's start and after its end.
    if (!started())
        return;
    if (guest.load8(device.state.device + bf::device::at::kFlags0) & cb::kCommandBufferDevice)
    {
        g_counts.lost.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    Writing writing;
    before_program_command();
    write(program_stream(), false);
}

} // namespace

void record_draw(Device &device, const Guest &guest, const std::vector<DrawPart> &parts, u32 vertices, u32 bytes)
{
    if (parts.empty())
        return;
    write_command(device, guest, [&](Writer &writer, bool recording) {
        write_draw(writer, device, guest, parts.data(), u32(parts.size()), vertices, bytes, recording);
    });
}

void record_clear(Device &device, const Guest &guest, const draw::ClearArgs &args)
{
    const draw::ClearRead read = draw::read_clear(guest, device.state, args);
    const draw::ClearPlan plan = draw::plan_clear(read.device, read.call);
    if (plan.ops.empty())
        return;
    write_command(device, guest, [&](Writer &writer, bool recording) {
        Clear command;
        command.op = Op::kClear;
        command.flags = 0;
        std::memcpy(command.color, plan.color, sizeof(command.color));
        command.z = plan.z;
        command.stencil = plan.stencil;
        command.operations = u32(plan.ops.size());
        predicate(device.state, guest, recording, command.flags, command.bin_mask);
        Surfaces surfaces(writer, device.state, guest);
        if (surfaces.changed)
            command.flags |= kSurfaces;
        const u64 operations = plan.ops.size() * sizeof(draw::ClearOp);
        command.bytes = aligned(sizeof(Clear) + surfaces.bytes() + operations);
        u8 *at = writer.room(command.bytes);
        std::memcpy(at, &command, sizeof(command));
        at = surfaces.write(writer, at + sizeof(command));
        std::memcpy(at, plan.ops.data(), operations);
        writer.commit(command.bytes);
    });
}

bool record_resolve(Device &device, const Guest &guest, const draw::ResolveArgs &args, u32 caller)
{
    const draw::ResolveRead read = draw::read_resolve(guest, device.state, args);
    draw::ResolvePlan plan;
    if (!read.texture_missing)
        plan = draw::plan_resolve(read.device, read.call);
    if (read.texture_missing || plan.fault != draw::ResolveFault::kNone)
    {
        g_counts.lost.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    write_command(device, guest, [&](Writer &writer, bool recording) {
        Resolve command;
        command.op = Op::kResolve;
        command.flags = 0;
        command.link = caller;
        command.texture = args.texture;
        command.unused = 0;
        predicate(device.state, guest, recording, command.flags, command.bin_mask);
        command.plan = plan;
        command.call = draw::host_resolve_call(read.call, plan);
        Surfaces surfaces(writer, device.state, guest);
        if (surfaces.changed)
            command.flags |= kSurfaces;
        command.bytes = aligned(sizeof(Resolve) + surfaces.bytes());
        u8 *at = writer.room(command.bytes);
        std::memcpy(at, &command, sizeof(command));
        surfaces.write(writer, at + sizeof(command));
        writer.commit(command.bytes);
    });
    return true;
}

// ---- the lists ----

void carry_same(Same same) { same_ones() = same; }

void record_list_begin(Device &device, u32 buffer)
{
    List *const made = new List;
    made->buffer = buffer;
    const u64 frame = stream_frame();
    made->used = frame;
    std::vector<List *> gone;
    {
        std::lock_guard<std::mutex> hold(g_lists_mutex);
        List *&place = g_lists[buffer];
        if (place)
            gone.push_back(place);
        place = made;
        if (g_lists.size() > kLists)
        {
            for (auto it = g_lists.begin(); it != g_lists.end();)
            {
                List *const list = it->second;
                if (!list->ended || list->used + kUnusedFrames > frame)
                {
                    ++it;
                    continue;
                }
                gone.push_back(list);
                it = g_lists.erase(it);
            }
        }
    }
    for (List *list : gone)
        leave_list(list);
    device.list = made;
    device.reader_has = {};
    // What the device sent before belongs to no list.
    device.state.written = {};
}

void record_list_end(Device &device, const Guest &guest, bool predicated)
{
    List *const list = device.list;
    if (!list)
        return;
    // What it sent after its last draw stays with the device that runs the list.
    if (anything_written(device.state.written))
        write_draw(list->writer, device, guest, nullptr, 0, 0, 0, true);
    list->bytes = list->writer.written();
    list->predicated = predicated;
    list->ended = true;
    device.list = nullptr;
    device.reader_has = {};
    g_counts.kept.fetch_add(list->commands, std::memory_order_relaxed);
}

List *record_run(Device &device, const Guest &guest, u32 buffer, u32 select)
{
    List *const list = find_list(buffer);
    if (!list || !list->ended)
    {
        g_counts.unknown.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    list->used = stream_frame();
    write_command(device, guest, [&](Writer &writer, bool recording) {
        // What the device sent before is what the list goes on from.
        if (anything_written(device.state.written))
            write_draw(writer, device, guest, nullptr, 0, 0, 0, recording);
        hold_list(list);
        if (recording)
            device.list->inner.push_back(list);
        Run command;
        command.op = Op::kRun;
        command.flags = 0;
        command.list = list;
        command.select = list->predicated ? select : 0xFFFFFFFFu;
        command.unused = 0;
        Surfaces surfaces(writer, device.state, guest);
        if (surfaces.changed)
            command.flags |= kSurfaces;
        command.bytes = aligned(sizeof(Run) + surfaces.bytes());
        u8 *at = writer.room(command.bytes);
        std::memcpy(at, &command, sizeof(command));
        surfaces.write(writer, at + sizeof(command));
        // The list has sent constants of its own.
        if (recording)
            device.reader_has = {};
        else
            ++g_runs;
        writer.commit(command.bytes);
        if (!recording)
            publish_locked();
    });
    return list;
}

// ---- the frame ----

void record_swap(u32 interval, u32 threshold)
{
    if (!started())
        return;
    stream::Swap command;
    command.bytes = sizeof(command);
    command.op = Op::kSwap;
    command.flags = 0;
    command.interval = interval;
    command.threshold = threshold;
    Writing writing;
    Writer &writer = program_stream();
    std::memcpy(writer.room(sizeof(command)), &command, sizeof(command));
    writer.commit(sizeof(command));
    next_stream_frame();
    publish_locked();
}

void record_stamp(u8 *to)
{
    if (!started())
        return;
    stream::Stamp command;
    command.bytes = sizeof(command);
    command.op = Op::kStamp;
    command.flags = 0;
    command.to = to;
    Writing writing;
    Writer &writer = program_stream();
    std::memcpy(writer.room(sizeof(command)), &command, sizeof(command));
    writer.commit(sizeof(command));
    publish_locked();
}

void record_present(u32 texture, u64 number, const Guest &guest)
{
    if (!started())
        return;
    stream::Present command;
    command.bytes = sizeof(command);
    command.op = Op::kPresent;
    command.flags = 0;
    command.texture = texture;
    command.fetch1 = texture ? guest.load32(texture + kTextureFetch + 4) : 0;
    command.fetch3 = texture ? guest.load32(texture + kTextureFetch + 12) : 0;
    command.unused = 0;
    command.number = number;
    Writing writing;
    Writer &writer = program_stream();
    std::memcpy(writer.room(sizeof(command)), &command, sizeof(command));
    writer.commit(sizeof(command));
    publish_locked();
}

u64 publish_program()
{
    Writing writing;
    return publish_locked();
}

void drain_program()
{
    Writing writing;
    g_unseen = 0;
    drain();
}

RecordCounts record_counts()
{
    RecordCounts out;
    out.kept = g_counts.kept.load(std::memory_order_relaxed);
    out.lost = g_counts.lost.load(std::memory_order_relaxed);
    out.unknown = g_counts.unknown.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> hold(g_lists_mutex);
    out.lists = g_lists.size();
    return out;
}

} // namespace bf::app::render
