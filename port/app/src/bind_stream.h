// The stream of small commands between the threads that call the Direct3D library and the thread that records for the
// GPU (docs/app-render.md, "The stream").
//
// A call of the library becomes a command that holds what changed since the command before it: the state's fields by
// lines of 64 bytes, the shader constants by groups of four, the fetch constants by slot. Everything a command needs of
// a guest object is read at the call. Vertices, indices and texels stay in guest memory until the command is played,
// as the console's GPU read them.
//
// The program's stream has one writer at a time (the thread that has the main device) and one reader. A recording
// device writes a list of its own in the same form, which a command of the stream runs.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vector>

#include "renderer/device/src/state.h"
#include "renderer/draw/src/clear.h"
#include "renderer/draw/src/draw_call.h"
#include "renderer/draw/src/host_resolve.h"
#include "renderer/draw/src/resolve.h"
#include "renderer/draw/src/targets.h"

namespace bf::app::render
{
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
} // namespace bf::app::render

namespace bf::app::render::stream
{

using bf::device::Fields;
using bf::render::draw::GuestSurface;

// The state's fields in lines.
constexpr u32 kLineBytes = 64;
constexpr u32 kLines = (sizeof(Fields) + kLineBytes - 1) / kLineBytes;
static_assert(kLines <= 32);
constexpr u32 line_bytes(u32 line)
{
    return line + 1 < kLines ? kLineBytes : u32(sizeof(Fields)) - (kLines - 1) * kLineBytes;
}

enum class Op : u16
{
    kNext,    // the commands go on in another chunk
    kDraw,    // changes, then the parts of a draw. No part: the changes alone
    kClear,
    kResolve,
    kRun,     // a recorded list
    kSwap,    // the game's Swap: the frame counts, and waits for its turn when the game holds its frames to the screen
    kPresent, // the game's Present: the frame ends
    kStamp,   // the game wants to know when everything before this was played
};

enum Flags : u16
{
    kBoolLoop = 1,
    kClipPlanes = 2,
    kPrograms = 4,
    kSurfaces = 8,    // five surfaces follow
    kPredicated = 16, // a recorded command that runs only where its bin mask and the run's select meet
    kLeftOut = 32,    // BF_RENDER_SAME=check: LeftOut ends the command, in front of it the groups and slots it names
};

// The first eight bytes of each command. `bytes` is the whole command's, a multiple of 8.
struct Head
{
    u32 bytes;
    Op op;
    u16 flags;
};

struct Chunk;

struct Next : Head
{
    Chunk *chunk;
};

// The registers and programs of the shader objects bound, and the words of Sent that name them.
struct Programs
{
    u32 program_control = 0, context_misc = 0, interpolator_control = 0;
    u32 pixel_loaded = 0;
    u64 vertex_hash = 0, pixel_hash = 0;
    u32 vertex_shader = 0, pixel_shader = 0, vertex_variant = 0, mode = 0;
};
static_assert(std::is_trivially_copyable_v<Programs> && sizeof(Programs) == 48);

// What a draw did not send because the reader has it: the masks of a Draw.
struct LeftOut
{
    u64 vertex = 0, pixel = 0;
    u64 fetch = 0;
};

// One draw of the parts of a call.
struct Part
{
    u32 initiator, dma_base, dma_size, index_offset;
};

// After it, in this order: the lines, the groups of the vertex and of the pixel constants (64 bytes each), the fetch
// slots (24 each), the bools and loops, the clip planes, the programs, the surfaces, the parts.
struct Draw : Head
{
    u64 vertex, pixel; // the groups, the first in the top bit
    u32 fetch, lines;  // the slots, the first in the top bit; the lines, the first in the low bit
    u32 parts;
    u32 bin_mask;
    u32 vertices, vertex_bytes; // guest physical: vertices written for this draw alone (0 bytes: none)
};

// After it: the surfaces, then the operations.
struct Clear : Head
{
    float color[4];
    float z;
    u32 stencil;
    u32 operations;
    u32 bin_mask;
};

// After it: the surfaces.
struct Resolve : Head
{
    u32 link;    // where the call returns to
    u32 texture; // the destination's object
    u32 bin_mask;
    u32 unused;
    bf::render::draw::ResolvePlan plan;
    bf::render::draw::HostResolveCall call;
};

struct List;

// After it: the surfaces of the device that runs the list.
struct Run : Head
{
    List *list; // the command holds it
    u32 select; // the run's bin select
    u32 unused;
};

struct Swap : Head
{
    u32 interval;  // so many refreshes of the screen each frame stays (sync/src/refresh.h), 0: it is shown at once
    u32 threshold; // percent of a refresh
};

struct Stamp : Head
{
    u8 *to; // guest memory: the time base goes there, 8 bytes
};

struct Present : Head
{
    u32 texture;        // the front buffer's object, 0: none
    u32 fetch1, fetch3; // two words of its fetch constant
    u32 unused;
    u64 number;         // of the swap, from 1 on
};

static_assert(std::is_trivially_copyable_v<GuestSurface> && sizeof(GuestSurface) % 8 == 0);
static_assert(std::is_trivially_copyable_v<bf::render::draw::ClearOp>);
static_assert(std::is_trivially_copyable_v<bf::render::draw::ResolvePlan>);
static_assert(std::is_trivially_copyable_v<bf::render::draw::HostResolveCall>);

constexpr u32 aligned(u64 bytes)
{
    return u32((bytes + 7) & ~u64(7));
}

// ---- the memory ----

constexpr u32 kChunkBytes = 128 * 1024;

struct Chunk
{
    Chunk *next = nullptr; // the one its last command names
    alignas(64) u8 data[kChunkBytes];
};

// From a pool that keeps what was given back. Any thread.
Chunk *take_chunk();
void give_chunk(Chunk *chunk);

// What the reader has after the last command: a writer's side of the changes.
struct Carried
{
    bool all = true;          // nothing yet: the next draw carries every field and the programs
    bool all_surfaces = true; // the next command carries the surfaces
    Fields fields;
    Programs programs;
    GuestSurface surfaces[5];
    u32 surface_words[5][4] = {}; // what they were made of: each object and three words of it, as guest memory has them
};

// The lines of the fields that differ from those the reader has. It has them from now on (`all` stays as it is).
u32 take_changed_lines(Carried &carried, const Fields &now);

class Writer
{
public:
    Writer() = default;
    Writer(const Writer &) = delete;
    Writer &operator=(const Writer &) = delete;

    // Room for one command, of 8 byte alignment. It is part of the stream once commit is called.
    u8 *room(u32 bytes)
    {
        if (!chunk_ || std::size_t(end_ - at_) < std::size_t(bytes) + sizeof(Next))
            turn();
        return at_;
    }
    void commit(u32 bytes)
    {
        at_ += bytes;
        written_ += bytes;
    }
    // Every byte of every command so far.
    u64 written() const { return written_; }
    Chunk *first() const { return first_; }

    Carried carried;

private:
    void turn();

    Chunk *first_ = nullptr, *chunk_ = nullptr;
    u8 *at_ = nullptr, *end_ = nullptr;
    u64 written_ = 0;
};

// A place in a stream.
struct Reader
{
    Chunk *chunk = nullptr;
    const u8 *at = nullptr;
    u64 read = 0;

    const Head &head() const { return *reinterpret_cast<const Head *>(at); }
    void pass(const Head &head)
    {
        read += head.bytes;
        at += head.bytes;
    }
};

// ---- a recorded list ----

// A resource that left the recording device: it gets the fence of each run.
struct KeptResource
{
    u32 address;
    bool written; // the resolves' second fence too
};

// The recording of one command buffer. The recording thread writes it up to its end, then nobody does.
struct List
{
    std::atomic<u32> holders{1};
    Writer writer;
    u32 buffer = 0; // the game's object
    u64 bytes = 0;  // at its end
    u32 commands = 0;
    u64 used = 0;   // the frame of its last begin or run
    bool ended = false, predicated = false;
    std::vector<KeptResource> resources;
    std::vector<List *> inner; // the lists it runs. It holds each
    std::vector<std::pair<u32, u32>> vertices; // blocks of guest memory: address and bytes
    u32 vertices_used = 0;                     // of the last block
};

inline void hold_list(List *list)
{
    list->holders.fetch_add(1, std::memory_order_relaxed);
}
// The last one gives the memory back, on any thread.
void leave_list(List *list);

// Blocks of guest physical memory for the vertices of a draw's own. A block that nobody reads any more is taken again.
constexpr u32 kVertexBlock = 256 * 1024;
bool take_vertices(u32 bytes, std::pair<u32, u32> &out); // false: none free of that size
void give_vertices(const std::pair<u32, u32> &block);

} // namespace bf::app::render::stream
