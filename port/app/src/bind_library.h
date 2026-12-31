// What the files share that answer the game's Direct3D library: bind_library.cpp has the states, the draws and the
// command buffers, bind_frame.cpp the frame, the fences and the locks (docs/app-render.md, "The library's calls").
#pragma once

#include <cstdint>
#include <vector>

#include <bf/runtime/context.h>
#include <bf/runtime/platform.h>

#include "bind_record.h"
#include "renderer/device/src/context.h"
#include "renderer/device/src/guest.h"

namespace bf::app::render
{

inline bf::device::Guest guest_of(u8 *base)
{
    static_assert(!bf::runtime::physical_host_offset(0xE0000000u), "Guest adds nothing to an address");
    return bf::device::Guest(base);
}

// The record of a device. Its state is taken from guest memory at the first call.
Device &met_device(u32 address, u8 *base);
// The device that draws for the program, by the kernel's variable. 0 before the game made it.
u32 main_device(const bf::device::Guest &guest);

inline bf::device::Args args_of(const PPCContext &ctx)
{
    return bf::device::Args{
        {ctx.r3.u64, ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64}};
}

// Calls into the game, on the guest thread that made the call we answer.
class GameHost final : public bf::device::Host
{
public:
    GameHost(PPCContext &ctx, Device &device) : ctx_(ctx), device_(device) {}
    uint64_t call(uint32_t address, const uint32_t *args, uint32_t count) override;
    bf::device::State &created(uint32_t device) override;
    void fault(uint32_t code) override;
    // The resources that leave a recording device get their fence when the list runs.
    bool keeps_resource(uint32_t device, uint32_t resource) override;
    // bind_frame.cpp
    Screen screen() override;
    uint32_t next_fence() override;
    void finish() override;

private:
    PPCContext &ctx_;
    Device &device_;
};

// One call on a device of the library: the registers as it got them, and what it works with.
struct Call
{
    PPCContext &ctx;
    u8 *const base;
    Device &device;
    bf::device::State &state;
    const u32 at; // the device
    const bf::device::Args args;
    const double f1;
    const u32 stack, link;
    bf::device::Guest guest;
    GameHost game;
    bf::device::Context context;

    Call(PPCContext &c, u8 *b, u32 address)
        : ctx(c), base(b), device(met_device(address, b)), state(device.state), at(state.device), args(args_of(c)),
          f1(c.f1.f64), stack(c.r1.u32), link(u32(c.lr)), guest(guest_of(b)), game(c, device),
          context{state, guest, game, bf::device::Mode::kMirror}
    {
    }
    Call(const Call &) = delete;
    Call &operator=(const Call &) = delete;

    u32 w(u32 i) const { return args.w(i); }
    void answer(u64 value) { ctx.r3.u64 = value; }
};

// A draw, a clear, a resolve or a command buffer: the function of the library at `address` with these registers.
void drawing_call(u32 address, PPCContext &ctx, u8 *base);

// Which tiles of a tiled pass the calls after it are for, as the engine says it (SetPredication 82172A28 and, for a
// recording, 82177B58): both masks 0, for all of them. A recorded list keeps it with its commands.
void set_predication(bf::device::Guest &guest, u32 device, u32 low, u32 high);

// Waits until everything in front of the fence is played (bind_frame.cpp). Any thread of the game.
void wait_for_fence(bf::device::Guest &guest, u32 fence);

} // namespace bf::app::render
