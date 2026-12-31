// The calls of the Direct3D library in the host program, and the native state of each device (docs/app-render.md).
//
// Our own code answers the calls: the entries of our native device (port/renderer/device) with Mode::kMirror, and the
// draws, clears, resolves and command buffers here. bind_frame.cpp has the frame, the fences, the queries and the locks.
// No packet is written and nothing reads one. What a call draws goes into the stream (bind_record.h).
//
// The library's own code still makes and frees its objects (textures, buffers, surfaces, shaders) in the game's memory,
// and works out where a texture's texels lie. bind_library_gone.cpp names the rest of it, which nothing calls any more.
// The fields of the guest device that the engine reads are kept as the library keeps them.
#include "bind_library.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <bf/runtime/dispatch.h>
#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

#include "bind_apart.h"
#include "bind_play.h"
#include "bind_render.h"
#include "bind_render_draw.h"
#include "renderer/cmdbuf/src/command_lists.h"
#include "renderer/device/src/constants.h"
#include "renderer/device/src/draw_state.h"
#include "renderer/device/src/entries.h"
#include "renderer/device/src/lifecycle.h"
#include "renderer/device/src/render_states.h"
#include "renderer/device/src/samplers.h"

namespace bf::app::render
{
namespace
{

namespace at = bf::device::at;
namespace cb = bf::render::cmdbuf;
namespace draw = bf::render::draw;
using bf::device::Args;
using bf::device::Context;
using bf::device::Entry;
using bf::device::Guest;
using bf::device::Masks;
using bf::device::Mode;
using bf::device::Returns;
using bf::device::State;
using bf::runtime::LogLevel;
using bf::runtime::write_log;

constexpr u32 kCreateDevice = 0x8216B890, kReleaseDevice = 0x8216B9D0;
constexpr u32 kPhysicalAttributes = 0xB5800000;

// The device's fields that only the command buffers and the inline draws use (src/d3d/c1092/views.h, c1094/views.h).
constexpr u32 kDepthCompare = 12712, kDepthControl = 10548, kValue12728 = 12728;
constexpr u32 kTileCount = 12756, kTileRects = 12760, kTileOrigins = 13000, kValue13196 = 13196;
constexpr u32 kSurfaces = 12448, kVertexShader = 12704;
constexpr u32 kVertexEnd = 13444, kVertexData = 13448, kVertexWords = 13456;
// Of a resource: the fence of its last use, and of its last resolve.
constexpr u32 kResourceFence = 8, kResolveFence = 12;
// Fetch slot 31, the vertex fetches of streams 0 to 2, which an inline draw points at its own vertices.
constexpr u32 kOwnVerticesFetch = 6 * 31;
// Bits of BeginCommandBuffer's flags.
constexpr u32 kTiles = 3, kTiledReplay = 2, kSecondPass = 4, kAllPending = 8, kKeepBit7 = 0x10, kFlushAtEnd = 0x20,
              kSetUpTiles = 0x40;
// ClearF: every target, the depth and the stencil.
constexpr u32 kClearAll = 63;
constexpr u32 kAll = 0x7FFFFFFF;

// ---- the devices ----

std::mutex g_devices_mutex;
std::unordered_map<u32, std::unique_ptr<Device>> g_devices;

// The device this thread used last.
struct Near
{
    u32 address;
    Device *device;
};
thread_local Near t_near{0, nullptr};

// Of a call that runs apart (bind_apart.h): copies of the devices it names, each with a list of its own that nobody plays.
struct DevicesApart
{
    std::vector<std::unique_ptr<Device>> devices;
};
thread_local DevicesApart *t_apart = nullptr;

[[gnu::noinline]] Device &find_device(u32 address)
{
    if (DevicesApart *const apart = std::exchange(t_apart, nullptr)) [[unlikely]]
    {
        for (const std::unique_ptr<Device> &one : apart->devices)
        {
            if (one->state.device != address)
                continue;
            t_near = {address, one.get()};
            t_apart = apart;
            return *one;
        }
        apart->devices.push_back(std::make_unique<Device>(find_device(address)));
        Device &copy = *apart->devices.back();
        copy.list = new stream::List;
        copy.list->vertices.push_back({kVerticesApart, kVerticesApartBytes});
        t_near = {address, &copy};
        t_apart = apart;
        return copy;
    }
    std::lock_guard<std::mutex> hold(g_devices_mutex);
    std::unique_ptr<Device> &slot = g_devices[address];
    if (!slot)
    {
        slot = std::make_unique<Device>();
        slot->state.device = address;
    }
    t_near = {address, slot.get()};
    return *slot;
}

Device &device_of(u32 address)
{
    const Near &near_one = t_near;
    return near_one.device && near_one.address == address ? *near_one.device : find_device(address);
}

[[gnu::noinline]] void meet(Device &device, u8 *base)
{
    device.state.ownership.clear();
    adopt(device.state, guest_of(base));
    device.reader_has = {};
    device.met = true;
}

} // namespace

void devices_apart_begin()
{
    t_apart = new DevicesApart;
    t_near = {0, nullptr};
}

void devices_apart_end(std::vector<std::uint8_t> &drawn)
{
    const std::unique_ptr<DevicesApart> apart(std::exchange(t_apart, nullptr));
    t_near = {0, nullptr};
    const auto add = [&](const void *from, std::size_t bytes)
    { drawn.insert(drawn.end(), static_cast<const u8 *>(from), static_cast<const u8 *>(from) + bytes); };
    for (const std::unique_ptr<Device> &device : apart->devices)
    {
        const stream::List &list = *device->list;
        for (stream::Reader at{list.writer.first(), list.writer.first() ? list.writer.first()->data : nullptr};
             at.read < list.writer.written();)
        {
            const u32 bytes = at.head().bytes;
            if (at.head().op == stream::Op::kNext)
            {
                at.read += bytes;
                at.chunk = at.chunk->next;
                at.at = at.chunk->data;
                continue;
            }
            const std::size_t command = drawn.size();
            add(at.at, bytes);
            if (at.head().op == stream::Op::kDraw)
            {
                // The last line of the fields is shorter than its room, and nobody writes the rest.
                const u32 lines = static_cast<const stream::Draw &>(at.head()).lines;
                if (lines >> (stream::kLines - 1))
                    std::fill_n(drawn.begin() + std::ptrdiff_t(command + sizeof(stream::Draw) +
                                                               stream::kLineBytes * (u32(std::popcount(lines)) - 1) +
                                                               stream::line_bytes(stream::kLines - 1)),
                                stream::kLineBytes - stream::line_bytes(stream::kLines - 1), u8(0));
            }
            at.pass(at.head());
        }
        for (const stream::KeptResource &kept : list.resources)
        {
            const u32 words[2] = {kept.address, kept.written};
            add(words, sizeof(words));
        }
        add(static_cast<const bf::device::Fields *>(&device->state), sizeof(bf::device::Fields));
        const bf::device::Written &w = device->state.written;
        const u64 left[] = {w.vertex, w.pixel, w.same_vertex, w.same_pixel, w.fetch, w.bool_loop, w.clip_plane};
        add(left, sizeof(left));
        device->list->vertices.clear();
        stream::leave_list(device->list);
    }
}

Device &met_device(u32 address, u8 *base)
{
    Device &device = device_of(address);
    if (!device.met) [[unlikely]]
        meet(device, base);
    return device;
}

u32 main_device(const Guest &guest)
{
    const u32 variable = guest.load32(bf::device::game::kMainDeviceImport);
    return variable ? guest.load32(variable) : 0;
}

// ---- the calls out ----

u64 GameHost::call(uint32_t address, const uint32_t *args, uint32_t count)
{
    u64 wide[8] = {};
    count = std::min<uint32_t>(count, 8);
    for (uint32_t i = 0; i < count; ++i)
        wide[i] = args[i];
    return bf::runtime::FunctionTable::current()->execute(ctx_, address, wide, count);
}

// The memory of the new device is cleared, and so is its record. A device that ended may have had the same address.
State &GameHost::created(uint32_t address)
{
    Device &made = device_of(address);
    made.state.reset();
    made.met = true;
    made.list = nullptr;
    made.bound = {};
    made.interpolators = 0;
    return made.state;
}

void GameHost::fault(uint32_t code) { write_log(LogLevel::error, "render: a call of the library is wrong ({})", code); }

bool GameHost::keeps_resource(uint32_t, uint32_t resource)
{
    if (device_.list)
        device_.list->resources.push_back({resource, false});
    return true;
}

namespace
{

// Whether the draws after this one are for each tile (bit 0 of +10940), as SetPredication and BeginCommandBuffer have it.
bool state_per_tile(const Guest &guest, u32 device, u8 flags)
{
    if ((flags & 0x0C) || guest.load8(device + at::kDrawFlagsIndex))
        return false;
    if (flags & 0x10)
        return true;
    if (!(flags & 0x20))
        return false;
    for (u32 i = 0; i < 5; ++i)
    {
        const u32 bound = guest.load32(device + kSurfaces + 4 * i);
        if (bound && guest.load32(device + at::kTiledSurfaces + 4 * i) != bound)
            return false;
    }
    return true;
}

} // namespace

void set_predication(Guest &guest, u32 device, u32 low, u32 high)
{
    const bool some = low || high;
    const u8 flags = guest.load8(device + at::kFlags0);
    const bool each_tile = !some && state_per_tile(guest, device, flags);
    guest.store8(device + at::kFlags0, u8((flags & ~1u) | (each_tile ? 1u : 0u)));
    guest.store32(device + cb::at::kPredicate, some ? 1 : 0);
    guest.store32(device + cb::at::kBinMaskLow, some ? low : 0xFFFFFFFFu);
    guest.store32(device + cb::at::kBinMaskHigh, high);
    guest.store32(device + at::kPredication, low);
    guest.store32(device + at::kPredication + 4, high);
}

namespace
{

// ---- the calls that draw ----

// What is dirty is sent: the state has it, and no mask is left.
void send(Call &c, const Masks &masks)
{
    prepare_draw(c.context, masks);
    for (u32 offset = 0; offset < 40; offset += 8)
        c.guest.store64(c.at + offset, 0);
}

std::vector<DrawPart> &parts_of_thread()
{
    static thread_local std::vector<DrawPart> parts;
    parts.clear();
    return parts;
}

void draw_vertices(Call &c)
{
    send(c, Masks::load(c.guest, c.at));
    std::vector<DrawPart> &parts = parts_of_thread();
    draw::split_vertices(c.w(1), c.w(2), c.w(3), parts);
    record_draw(c.device, c.guest, parts);
}

void draw_indexed(Call &c)
{
    send(c, Masks::load(c.guest, c.at));
    std::vector<DrawPart> &parts = parts_of_thread();
    draw::IndexBufferView indices;
    if (const u32 object = c.state.geometry.indices.value)
    {
        indices.common = c.guest.load32(object + draw::IndexBufferView::kCommon);
        indices.address = c.guest.load32(object + draw::IndexBufferView::kAddress);
    }
    draw::split_indexed(c.w(1), c.w(2), c.w(3), c.w(4), indices, parts);
    record_draw(c.device, c.guest, parts);
}

// ---- the draws with vertices of their own ----

// Guest memory for the vertices of the device that draws for the program. A block is taken again once the reader has
// passed the last draw that uses it.
struct Rooms
{
    struct Busy
    {
        std::pair<u32, u32> block;
        u64 place;
    };
    std::vector<Busy> busy;
    std::pair<u32, u32> now{0, 0};
    u32 used = 0;
};
Rooms g_rooms;

// {0, 0} when the game has no memory left.
std::pair<u32, u32> new_block(Call &c, u32 bytes)
{
    std::pair<u32, u32> block{0, 0};
    if (stream::take_vertices(bytes, block))
        return block;
    const u32 size = std::max(bytes, stream::kVertexBlock);
    const u32 args[] = {size, kPhysicalAttributes};
    const u32 address = u32(c.game.call(bf::device::game::kAllocate, args, 2));
    if (!address)
        return block;
    // What we know of the memory is of whoever had it before. From now on it holds such vertices alone, and nobody
    // announces those.
    tell_range(bf::device::gpu_address(address), size, kSourceOther);
    return {address, size};
}

u32 room_for_vertices(Call &c, u32 bytes)
{
    bytes = std::max(16u, (bytes + 15) & ~15u);
    if (stream::List *list = c.device.list)
    {
        if (list->vertices.empty() || list->vertices_used + bytes > list->vertices.back().second)
        {
            const std::pair<u32, u32> block = new_block(c, bytes);
            if (!block.first)
                return 0;
            list->vertices.push_back(block);
            list->vertices_used = 0;
        }
        const u32 room = list->vertices.back().first + list->vertices_used;
        list->vertices_used += bytes;
        return room;
    }
    Rooms &rooms = g_rooms;
    if (rooms.used + bytes > rooms.now.second)
    {
        if (rooms.now.first)
            rooms.busy.push_back({rooms.now, program_stream().written()});
        const u64 passed = played();
        for (std::size_t i = 0; i < rooms.busy.size();)
        {
            if (rooms.busy[i].place > passed)
            {
                ++i;
                continue;
            }
            stream::give_vertices(rooms.busy[i].block);
            rooms.busy[i] = rooms.busy.back();
            rooms.busy.pop_back();
        }
        rooms.now = new_block(c, bytes);
        rooms.used = 0;
        if (!rooms.now.first)
            return 0;
    }
    const u32 room = rooms.now.first + rooms.used;
    rooms.used += bytes;
    return room;
}

// The state's part of 8217F388: what is dirty is sent, and slot 31 is dirty after it.
void prepare_inline(Call &c, u32 stride)
{
    Masks masks = Masks::load(c.guest, c.at);
    if (u8(stride >> 2) != c.guest.load8(c.at + at::kStreamState) && c.guest.load32(c.at + kVertexShader))
        masks.state |= bf::device::dirty::kVertexProgram;
    masks.fetch &= ~u64(1);
    send(c, masks);
    c.guest.store64(c.at + at::kFetchDirty, 1);
}

// The draw's own packets point fetch slot 31 at its vertices.
void record_inline(Call &c, u32 data, u32 words)
{
    const u32 fetch[6] = {1, 0, 1, 0, bf::device::gpu_address(data) | 3, 0x10000002u | ((words << 2) & 0x03FFFFFCu)};
    for (u32 i = 0; i < 6; ++i)
        c.state.sent.fetch[kOwnVerticesFetch + i] = fetch[i];
    c.state.written.fetch |= 1;
    std::vector<DrawPart> &parts = parts_of_thread();
    DrawPart part;
    part.draw.initiator = (c.w(1) & 0x3F) | (c.w(2) << 16) | 0x80;
    part.index_offset = 0;
    parts.push_back(part);
    record_draw(c.device, c.guest, parts, bf::device::gpu_address(data) & 0x1FFFFFFCu, words * 4);
}

// BeginVertices 8217F388(device, primitive, count, stride) and DrawVerticesUP 8217F820(device, primitive, count, data,
// stride). The game writes behind BeginVertices' result: the reader sees the draw at the next call.
void draw_inline(Call &c, bool copies)
{
    const u32 stride = copies ? c.w(4) : c.w(3), words = (c.w(2) * stride) >> 2;
    prepare_inline(c, stride);
    const u32 data = room_for_vertices(c, words * 4);
    if (data)
    {
        // The game ends the draw by setting the write pointer to the draw's end: it stays where it is.
        c.guest.store32(c.at + kVertexEnd, c.guest.load32(c.at + at::kWritePointer));
        c.guest.store32(c.at + kVertexData, data);
        c.guest.store32(c.at + kVertexWords, words);
        if (copies)
            std::memmove(c.guest.host(data), c.guest.host(c.w(3)), u64(words) * 4);
        record_inline(c, data, words);
    }
    if (!copies)
        c.ctx.r3.u64 = data;
}

// ---- the resolve ----

void resolve(Call &c, const draw::ResolveArgs &args)
{
    if (!record_resolve(c.device, c.guest, args, c.link))
        return;
    const u32 fence = c.guest.load32(c.at + at::kFence);
    c.guest.store32(args.texture + kResourceFence, fence);
    if (fence)
        c.guest.store32(args.texture + kResolveFence, fence);
    else if ((c.guest.load32(c.at + at::kPendingMask) & c.guest.load32(args.texture)) && c.device.list)
        c.device.list->resources.push_back({args.texture, true});
}

// ---- tiled passes ----
//
// The console's chip kept what is drawn in 10 MB of memory of its own. A larger picture was drawn in tiles: the same
// draws once for each, and each tile copied out at the end. Our pictures have the size they need, so such a pass is
// drawn once. BeginTiling 82172B98(device, flags, tiles, rectangles, color, depth, stencil) only clears, and EndTiling
// 82172F10(device, flags, rectangles, texture, color, depth, stencil, parameters) resolves the whole picture. The game
// asks for tiles only when a picture does not fit, which none of its own does.

void tell_tiles(const char *what)
{
    static std::atomic<bool> told{false};
    if (!told.exchange(true))
        write_log(LogLevel::warn, "render: the game asked for a picture in tiles ({}): it is drawn as a whole", what);
}

void begin_tiling(Call &c)
{
    constexpr u32 kKeeps = 1, kKeepsToo = 2; // no clear with either flag
    tell_tiles("BeginTiling");
    set_viewport(c.context, bf::device::game::kViewportAll);
    set_scissor(c.context, 0, 0, kAll, kAll);
    if (c.w(1) & (kKeeps | kKeepsToo))
        return;
    draw::ClearArgs args;
    args.device = c.at;
    args.flags = kClearAll;
    args.color = c.w(4);
    args.z = std::bit_cast<float>(bf::device::narrow(c.f1));
    args.stencil = c.w(6); // r9: f1 took the place of r8
    record_clear(c.device, c.guest, args);
}

void end_tiling(Call &c)
{
    tell_tiles("EndTiling");
    if (!c.w(3))
        return;
    draw::ResolveArgs args;
    args.device = c.at;
    args.flags = c.w(1);
    args.texture = c.w(3);
    args.color = c.w(4);
    args.z = std::bit_cast<float>(bf::device::narrow(c.f1));
    args.stencil = c.w(6);
    args.parameters = c.w(7);
    resolve(c, args);
}

// ---- the command buffers ----

// BeginCommandBuffer 82177190(device, buffer, flags, inherited, persisted, tiles, count), in the order of
// src/d3d/c1092/command_buffer_begin.cpp. The buffer gets no memory: nothing is written into it.
void begin_command_buffer(Call &c)
{
    Guest &g = c.guest;
    const u32 device = c.at, buffer = c.w(1), flags = c.w(2), inherited = c.w(3), persisted = c.w(4), tiles = c.w(5),
              count = c.w(6);
    u32 kept = (g.load32(buffer + cb::at::kBufferFlags) & ~0xFu) | 2;
    g.store32(buffer + cb::at::kBufferFlags, kept);
    if (const u32 busy = g.load32(buffer + kResourceFence))
    {
        wait_for_fence(g, busy);
        g.store32(buffer + kResourceFence, 0);
    }
    if (flags & kSetUpTiles)
        tell_tiles("BeginCommandBuffer");
    g.store32(device + cb::at::kRecordingInto, buffer);
    for (const u32 word : {112u, 116u, 120u, 124u, 128u, 132u, 144u})
        g.store32(buffer + word, 0);

    const Masks from = inherited ? cb::load_masks(g, inherited) : Masks{};
    cb::store_masks(g, buffer + cb::at::kBufferInherited, from);
    cb::store_masks(g, buffer + cb::at::kBufferPersisted, persisted ? cb::load_masks(g, persisted) : from);
    kept = (kept & ~(0x70u | 0x8080u | 0x400u | 0x21800u)) | (flags & kKeepBit7 ? 0x80u : 0) |
           (flags & kFlushAtEnd ? 0x8000u : 0) | (flags & kAllPending ? 0x400u : 0);
    g.store32(device + at::kPendingMask, flags & kAllPending ? 0xFFFFFFFFu : 0x400000u);
    g.store64(device + at::kTileDependentDirty, 0);
    const u8 flags3 = g.load8(device + at::kFlags3) & u8(~0x30u);
    g.store8(device + at::kFlags3, flags3);
    u8 flags0 = g.load8(device + at::kFlags0) & u8(~0x78u);
    if (flags & kTiles)
    {
        kept |= flags & kTiledReplay ? 0x800 : 0x1000;
        flags0 |= flags & kTiledReplay ? 0x38 : 0x30;
        g.store32(device + kTileCount, count);
        u32 right = 0, bottom = 0;
        for (u32 i = 0; i < count && i < 15; ++i)
        {
            u32 rect[4];
            for (u32 j = 0; j < 4; ++j)
            {
                rect[j] = g.load32(tiles + 16 * i + 4 * j);
                g.store32(device + kTileRects + 16 * i + 4 * j, rect[j]);
            }
            g.store32(device + kTileOrigins + 8 * i, rect[0] & ~31u);
            g.store32(device + kTileOrigins + 8 * i + 4, rect[1] & ~31u);
            right = std::max(right, rect[2]);
            bottom = std::max(bottom, rect[3]);
        }
        g.store32(device + at::kTiledWidth, right);
        g.store32(device + at::kTiledHeight, bottom);
        g.store32(device + kValue13196, 0);
        g.store32(device + kValue12728, 2);
    }
    if (flags & kSecondPass)
    {
        flags0 |= 0x40;
        g.store32(device + kDepthCompare, (g.load32(device + kDepthControl) >> 4) & 7);
    }
    g.store32(buffer + cb::at::kBufferFlags, kept);
    g.store32(device + cb::at::kPredicate, 0);
    const bool each_tile = state_per_tile(g, device, flags0);
    g.store32(device + cb::at::kBinMaskLow, 0xFFFFFFFFu);
    g.store32(device + cb::at::kBinMaskHigh, 0);
    g.store64(device + at::kPredication, 0);
    g.store8(device + at::kFlags0, u8((flags0 & ~1u) | (each_tile ? 1u : 0u)));
    static const u8 zero[4 * cb::at::kFetchWords] = {};
    g.write(device + at::kFetchConstants, zero, sizeof(zero));
    cb::store_masks(g, device, cb::masks_not(from));
    record_list_begin(c.device, buffer);
}

// EndCommandBuffer 82177780(device).
void end_command_buffer(Call &c)
{
    const u32 buffer = c.guest.load32(c.at + cb::at::kRecordingInto);
    if (!buffer)
        return;
    const u32 flags = c.guest.load32(buffer + cb::at::kBufferFlags);
    if (flags & 0x8000)
        send(c, Masks::load(c.guest, c.at));
    record_list_end(c.device, c.guest, (flags & cb::kBufferPredicated) != 0);
    reset_bindings(c.context);
    c.guest.store32(c.at + cb::at::kRecordingInto, 0);
    c.guest.store32(buffer + cb::at::kBufferFlags, (flags & ~0xFu) | 1);
    c.ctx.r3.u64 = 0;
}

// What the recorded calls let go gets the fence of the run, also in the lists that this one runs.
void give_fences(Guest &g, const stream::List &list, u32 fence, u32 depth)
{
    for (const stream::KeptResource &kept : list.resources)
    {
        g.store32(kept.address + kResourceFence, fence);
        if (kept.written)
            g.store32(kept.address + kResolveFence, fence);
    }
    if (depth >= 8)
        return;
    for (const stream::List *inner : list.inner)
    {
        g.store32(inner->buffer + kResourceFence, fence);
        give_fences(g, *inner, fence, depth + 1);
    }
}

// RunCommandBuffer 82177CF8(device, buffer, select).
void run_command_buffer(Call &c)
{
    Guest &g = c.guest;
    const u32 device = c.at, buffer = c.w(1), select = c.w(2);
    prepare_draw(c.context, cb::masks_and(Masks::load(c.guest, device),
                                          cb::load_masks(c.guest, buffer + cb::at::kBufferInherited)));
    const stream::List *const list = record_run(c.device, c.guest, buffer, select);
    const u32 flags = g.load32(buffer + cb::at::kBufferFlags);
    if (g.load8(device + at::kFlags0) & cb::kCommandBufferDevice)
    {
        if (const u32 outer = g.load32(device + cb::at::kRecordingInto))
            g.store32(outer + cb::at::kBufferFlags,
                      g.load32(outer + cb::at::kBufferFlags) | 0x20 | (flags & cb::kBufferPredicated));
    }
    else
    {
        const u32 fence = g.load32(device + at::kFence);
        g.store32(buffer + kResourceFence, fence);
        if (list)
            give_fences(g, *list, fence, 0);
    }
    const Masks persisted = cb::load_masks(g, buffer + cb::at::kBufferPersisted);
    cb::store_masks(g, device, cb::masks_not(persisted));
    if (persisted.fetch && !c.device.state.every_stream) [[unlikely]]
    {
        c.device.state.every_stream = true;
        write_log(LogLevel::warn, "render: the list {:08X} keeps fetch constants of its own ({:016X}): every stream is sent from now on",
                  buffer, persisted.fetch);
    }
}

// ---- small ones ----

// SetPredication 82177B58(device, low, high) of a recording, whose buffer is then run with a mask.
void set_wide_predication(Call &c)
{
    if (const u32 buffer = c.guest.load32(c.at + cb::at::kRecordingInto))
        c.guest.store32(buffer + cb::at::kBufferFlags,
                        c.guest.load32(buffer + cb::at::kBufferFlags) | cb::kBufferPredicated);
    set_predication(c.guest, c.at, c.w(1), c.w(2));
}

// SetShaderGPRAllocation 8217B898(device, flags, vertex registers, pixel registers): the chip's shaders shared 128
// registers. A card of today has no such setting: the word is kept, and what the library sent again after it is dirty.
void share_registers(Call &c)
{
    constexpr u32 kAllocation = 10920;
    const auto bit = [](u32 n) { return u64(1) << n; };
    u32 vertices = c.w(2), pixels = c.w(3), allocation = 0;
    if (!vertices && !pixels)
        vertices = pixels = 64;
    if (!(c.w(1) & 1))
        allocation = bf::device::insert(bf::device::insert(c.guest.load32(c.at + kAllocation), pixels << 4, 0x7F0),
                                        vertices << 12, 0x7F000);
    c.guest.store32(c.at + kAllocation, allocation);
    c.context.mark(bit(44) | bit(41) | bit(40) | bit(39) | bit(37) | 0x1809E8);
    c.context.mark_fetch(bit(54) | bit(35) | bit(31));
    c.context.mark_misc(bit(35) | bit(19));
}

// ---- the device's life ----

// CreateDevice(adapter, type, 0, behavior, parameters, out): nothing is known of the device before it is made.
void create_device_call(PPCContext &ctx, u8 *base)
{
    Device none;
    Guest guest = guest_of(base);
    GameHost game(ctx, none);
    Context context{none.state, guest, game, Mode::kMirror};
    ctx.r3.u64 = bf::device::entry::CreateDevice(context, args_of(ctx));
}

// A device of the library is named by every call. Without one there is nothing to do.
[[gnu::cold]] void tell_no_device(u32 address)
{
    static std::atomic<bool> told{false};
    if (!told.exchange(true))
        write_log(LogLevel::error, "render: {:08X} was called with no device", address);
}
bool no_device(u32 address, PPCContext &ctx)
{
    if (ctx.r3.u32) [[likely]]
        return false;
    tell_no_device(address);
    ctx.r3.u64 = 0;
    return true;
}

} // namespace

// ---- what the hooks call ----

// A state call. The game makes some ten of them for each draw, so the entry is known where the hook is compiled and nothing is
// prepared that a setter does not use.
template <u32 kAddress> inline void entry_call(PPCContext &ctx, u8 *base)
{
    static constexpr Entry kEntry = bf::device::entry_at(kAddress);
    if constexpr (kAddress == kCreateDevice)
        return create_device_call(ctx, base);
    if (no_device(kAddress, ctx))
        return;
    Device &device = met_device(ctx.r3.u32, base);
    Guest guest = guest_of(base);
    GameHost game(ctx, device);
    Context context{device.state, guest, game, Mode::kMirror};
    const u64 result = kEntry.run(context, args_of(ctx));
    if constexpr (kEntry.returns == Returns::kWord)
        ctx.r3.u64 = result;
    if constexpr (kAddress == kReleaseDevice)
        if (!result)
            device.met = false;
}

void drawing_call(u32 address, PPCContext &ctx, u8 *base)
{
    if (no_device(address, ctx))
        return;
    Call c(ctx, base, ctx.r3.u32);
    switch (address)
    {
    case library::kDrawVertices: return draw_vertices(c);
    case library::kDrawIndexedVertices: return draw_indexed(c);
    case library::kDrawVerticesUP: return draw_inline(c, true);
    case library::kBeginVertices: return draw_inline(c, false);
    case library::kClearF: return record_clear(c.device, c.guest, draw::clear_args(c.args, c.f1));
    case library::kResolve: return resolve(c, draw::resolve_args(c.args, c.f1, c.stack, c.guest));
    case library::kBeginTiling: return begin_tiling(c);
    case library::kEndTiling: return end_tiling(c);
    case library::kBeginCommandBuffer: return begin_command_buffer(c);
    case library::kEndCommandBuffer: return end_command_buffer(c);
    case library::kRunCommandBuffer: return run_command_buffer(c);
    case library::kSetPredication: return set_predication(c.guest, c.at, c.w(1), 0);
    case library::kSetPredicationWide: return set_wide_predication(c);
    case library::kSetShaderGprAllocation: return share_registers(c);
    default: return;
    }
}

// The library's code ran, and told where the game's processor changed memory that the card reads. After the call: a draw
// that is played meanwhile reads it again.
void changed_call(u32 address, u32 first, u32 second, u8 *base)
{
    constexpr u32 kSourceTextureUnlock = 0, kSourceFlushCpuRange = 2;
    if (address == library::kFlushCpuRange)
        announce_virtual(first, second, kSourceFlushCpuRange);
    else
        announce_texture(first, base, kSourceTextureUnlock);
}

} // namespace bf::app::render

// ---- the hooks ----

#define BF_LIBRARY_HOOK(address, name)                                                                                 \
    REX_HOOK_RAW(sub_##address) { ::bf::app::render::entry_call<0x##address>(ctx, base); }
#define BF_DRAWING_HOOK(address, name)                                                                                 \
    REX_HOOK_RAW(sub_##address) { ::bf::app::render::drawing_call(0x##address, ctx, base); }
#define BF_CHANGED_HOOK(address, name)                                                                                 \
    REX_EXTERN(__imp__sub_##address);                                                                                  \
    REX_HOOK_RAW(sub_##address)                                                                                        \
    {                                                                                                                  \
        const ::bf::app::render::u32 first = ctx.r3.u32, second = ctx.r4.u32;                                          \
        __imp__sub_##address(ctx, base);                                                                               \
        ::bf::app::render::changed_call(0x##address, first, second, base);                                             \
    }

// The entries of the native device (port/renderer/device/src/entries.cpp).
BF_DEVICE_RENDER_STATES(BF_LIBRARY_HOOK)
BF_DEVICE_SAMPLER_STATES(BF_LIBRARY_HOOK)
BF_LIBRARY_HOOK(82163A10, SetScissorRect)
BF_LIBRARY_HOOK(82163B08, SetViewport)
BF_LIBRARY_HOOK(82163B88, SetIndices)
BF_LIBRARY_HOOK(82163C18, SetRenderTargetAlias)
BF_LIBRARY_HOOK(82163C20, SetRenderTarget)
BF_LIBRARY_HOOK(82163F70, SetDepthStencilSurface)
BF_LIBRARY_HOOK(82164248, GetRenderTarget)
BF_LIBRARY_HOOK(82164288, GetDepthStencilSurface)
BF_LIBRARY_HOOK(82164460, SetClipPlane)
BF_LIBRARY_HOOK(821644B0, SetStreamSource)
BF_LIBRARY_HOOK(8216B890, CreateDevice)
BF_LIBRARY_HOOK(8216B9D0, ReleaseDevice)
BF_LIBRARY_HOOK(8216BA28, AcquireThreadOwnership)
BF_LIBRARY_HOOK(8216BA68, ReleaseThreadOwnership)
BF_LIBRARY_HOOK(8216BB10, ResetBindings)
BF_LIBRARY_HOOK(8216BD20, SetBlockCallback)
BF_LIBRARY_HOOK(8216BD28, StateDefaults)
BF_LIBRARY_HOOK(82172788, SetTexture)
BF_LIBRARY_HOOK(8217AD60, SetVertexShaderConstantF)
BF_LIBRARY_HOOK(8217AE38, SetPixelShaderConstantF)
BF_LIBRARY_HOOK(8217AF10, SetVertexShaderConstantB)
BF_LIBRARY_HOOK(8217AF70, SetPixelShaderConstantB)
BF_LIBRARY_HOOK(8217AFD0, SetVertexShaderConstantI)
BF_LIBRARY_HOOK(8217B020, SetPixelShaderConstantI)
BF_LIBRARY_HOOK(8217B198, SetPixelShader)
BF_LIBRARY_HOOK(8217B540, SetVertexShader)
BF_LIBRARY_HOOK(8217B710, SetVertexDeclaration)
BF_LIBRARY_HOOK(8217C208, RegisterDefaults)
BF_LIBRARY_HOOK(82180200, GpuDisownAll)
BF_LIBRARY_HOOK(82180220, GpuBeginShaderConstantF4)
BF_LIBRARY_HOOK(821802A8, GpuLoadShaders)

// Draws, clears, resolves, tiled passes and command buffers.
BF_DRAWING_HOOK(8217FC58, DrawIndexedVertices)
BF_DRAWING_HOOK(8217F868, DrawVertices)
BF_DRAWING_HOOK(8217F820, DrawVerticesUP)
BF_DRAWING_HOOK(8217F388, BeginVertices)
BF_DRAWING_HOOK(8217F260, ClearF)
BF_DRAWING_HOOK(821685D0, Resolve)
BF_DRAWING_HOOK(82172B98, BeginTiling)
BF_DRAWING_HOOK(82172F10, EndTiling)
BF_DRAWING_HOOK(82177190, BeginCommandBuffer)
BF_DRAWING_HOOK(82177780, EndCommandBuffer)
BF_DRAWING_HOOK(82177CF8, RunCommandBuffer)
BF_DRAWING_HOOK(82172A28, SetPredication)
BF_DRAWING_HOOK(82177B58, SetPredicationWide)
BF_DRAWING_HOOK(8217B898, SetShaderGPRAllocation)

// Changed guest memory.
BF_CHANGED_HOOK(821722D0, TextureUnlock)
BF_CHANGED_HOOK(82178310, FlushCpuRange)
