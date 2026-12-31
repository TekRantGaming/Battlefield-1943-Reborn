// What the game's code calls when SDK 0.12's generator wrote it: jump buffers, traps, and the slots of the two device
// blocks. The older code has the first two in its own header, and asks the device bus by name.
#pragma once

#include <csetjmp>
#include <span>

#include "context.h"
#include "devices.h"
#include "function.h"

namespace bf::runtime
{

// The host's jump buffer of this thread for a jump buffer of the guest, made when it is first asked for.
std::jmp_buf &jump_buffer(u32 guest_address);
// Jumps to it. With no such buffer the program stops.
[[noreturn]] void long_jump(u32 guest_address, int value);

// A trap instruction of the guest: a line of the log, and the game goes on.
void trap(PPCContext &ctx, u8 *base, u16 kind);

// An instruction the generator did not know.
[[noreturn]] void unknown_instruction(const char *name);

// The two blocks of registers that the generator found by their addresses: the graphics chip's at 7FC80000 and the
// sound decoder's at 7FEA0000. This program has neither chip, and both slots say so (devices.h).
struct DeviceSlot
{
    void *context;
    u32 (*read)(void *context, u32 address);
    void (*write)(void *context, u32 address, u32 value);
};
extern const DeviceSlot device_slots[2];

inline constexpr bool in_device_block(u32 address)
{
    return address - 0x7FC80000u < 0x10000u || address - 0x7FEA0000u < 0x10000u;
}

// A store of one or two bytes to a register of 32 bits: no device has one, the program stops.
[[noreturn]] void narrow_device_store(u32 address, u32 size);

// The game's code in this program: the linker puts it between two marks (Windows), or names its ends (Linux).
std::span<const u8> game_code();

} // namespace bf::runtime
