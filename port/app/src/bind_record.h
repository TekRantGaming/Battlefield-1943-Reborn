// What a call of the Direct3D library becomes in the stream (bind_stream.h): the writer's side of the draws, clears,
// resolves, recorded lists and presents. bind_library.cpp calls it with the state of the device the call was made on.
#pragma once

#include <cstdint>
#include <vector>

#include "bind_stream.h"
#include "renderer/device/src/guest.h"
#include "renderer/device/src/state.h"
#include "renderer/draw/src/calls.h"

namespace bf::app::render
{

// A device's state. The game's rule holds: one thread at a time uses a device. A record is never freed, since
// another thread may still name it.
struct Device
{
    bf::device::State state;
    bool met = false;            // the state was taken from the guest device
    stream::List *list = nullptr; // what it records, from Begin to End

    // The programs of its last draw, looked up again when the shaders or the frame change.
    struct Bound
    {
        u32 vertex = 0, pixel = 0;
        u64 frame = ~u64(0);
        stream::Programs programs;
    } bound;
    u32 interpolators = 0; // SQ_INTERPOLATOR_CNTL of the last pixel shader it drew with

    // The groups of constants that the reader has as this device sent them last, up to which list that was run. A list
    // sends its own: none are left after one, and none are there when one begins.
    struct
    {
        u64 vertex = 0, pixel = 0;
    } reader_has;
    u32 runs = 0;
};

using bf::render::draw::DrawPart;

// The parts of a draw with all that changed on the device since its last one. `vertices` and `bytes`: guest physical
// memory written for this draw alone. Nothing is published here: what the game writes behind the call's result is
// there at the next call.
void record_draw(Device &device, const bf::device::Guest &guest, const std::vector<DrawPart> &parts, u32 vertices = 0,
                 u32 bytes = 0);
void record_clear(Device &device, const bf::device::Guest &guest, const bf::render::draw::ClearArgs &args);
// `caller`: the address the call returns to. False: the call does nothing (no destination, or the original traps).
bool record_resolve(Device &device, const bf::device::Guest &guest, const bf::render::draw::ResolveArgs &args,
                    u32 caller);

// The recorded lists, by the address of the game's command buffer.
// Constants that a draw sends with the values they had: left out, when the reader has them, or carried again
// (BF_RENDER_SAME=1). kCheck (BF_RENDER_SAME=check): left out, and the reader compares them with what it has.
enum class Same : u8
{
    kLeftOut,
    kAgain,
    kCheck
};
void carry_same(Same same);

void record_list_begin(Device &device, u32 buffer);
void record_list_end(Device &device, const bf::device::Guest &guest, bool predicated);
// RunCommandBuffer, once the first sends are prepared. Returns the list, or null for a buffer nobody recorded. It stays
// valid until the buffer is recorded again.
stream::List *record_run(Device &device, const bf::device::Guest &guest, u32 buffer, u32 select);

// `interval` and `threshold`: the game's own frame limit (bind_stream.h).
void record_swap(u32 interval, u32 threshold);
void record_present(u32 texture, u64 number, const bf::device::Guest &guest);
// The time base is written to `to`, in guest memory, once everything called up to now is played.
void record_stamp(u8 *to);

// What is written may be played. Returns its place in the stream.
u64 publish_program();
// The same, and waits until it is played: the caller may use the session under its lock.
void drain_program();

struct RecordCounts
{
    u64 kept = 0;    // calls written into lists
    u64 lost = 0;    // calls of a recording device outside of a recording, and those with no plan
    u64 unknown = 0; // runs of a buffer nobody recorded
    u64 lists = 0;   // held now
};
RecordCounts record_counts();

} // namespace bf::app::render
