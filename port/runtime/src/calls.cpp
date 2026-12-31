// What the game's code calls when SDK 0.12's generator wrote it.

#include "bf/runtime/calls.h"

#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>

#include "bf/runtime/log.h"

#if REX_PLATFORM_WIN32
// Between these two the linker puts every function of the section .text$game$m (rex/ppc/recompiled_code.h): it sorts
// by what follows the $. The two bodies differ, so that no linker folds them into one.
extern "C" __attribute__((section(".text$game$a"), used, noinline)) int bf_game_code_begin() { return 0x42463430; }
extern "C" __attribute__((section(".text$game$z"), used, noinline)) int bf_game_code_end() { return 0x42463431; }
#else
extern "C" __attribute__((weak, visibility("hidden"))) const u8 __start_bf_game[];
extern "C" __attribute__((weak, visibility("hidden"))) const u8 __stop_bf_game[];
#endif

namespace bf::runtime
{
namespace
{

struct Buffer
{
    std::jmp_buf value;
};

std::unordered_map<u32, Buffer> &buffers()
{
    thread_local std::unordered_map<u32, Buffer> of_this_thread;
    return of_this_thread;
}

u32 read_device(void *, u32 address)
{
    u32 value = 0;
    DeviceBus::global_handler()->CheckLoad(address, &value);
    return value;
}

void write_device(void *, u32 address, u32 value)
{
    DeviceBus::global_handler()->CheckStore(address, value);
}

} // namespace

constinit const DeviceSlot device_slots[2] = {{nullptr, read_device, write_device},
                                              {nullptr, read_device, write_device}};

std::jmp_buf &jump_buffer(u32 guest_address)
{
    return buffers()[guest_address].value;
}

void long_jump(u32 guest_address, int value)
{
    const auto found = buffers().find(guest_address);
    if (found != buffers().end())
        std::longjmp(found->second.value, value);
    write_log(LogLevel::fatal, "longjmp to {:08X}, which no setjmp of this thread has filled", guest_address);
    std::abort();
}

void trap(PPCContext &ctx, u8 *base, u16 kind)
{
    switch (kind)
    {
    case 20:
    case 26: // a text of the debugger
        REXCPU_DEBUG("(service trap) {}",
                     std::string_view(reinterpret_cast<const char *>(guest_pointer(base, ctx.r3.u32)), ctx.r4.u16));
        break;
    case 0:
    case 22:
        REXCPU_WARN("tw/td trap hit (type {})", kind);
        break;
    case 25:
        break;
    default:
        REXCPU_WARN("Unknown trap type {}", kind);
        break;
    }
}

void unknown_instruction(const char *name)
{
    throw std::runtime_error(std::string("Unimplemented PPC instruction: ") + name);
}

void narrow_device_store(u32 address, u32 size)
{
    write_log(LogLevel::fatal, "a store of {} bytes to the device register {:08X}, which has four", size, address);
    std::abort();
}

std::span<const u8> game_code()
{
#if REX_PLATFORM_WIN32
    const u8 *const begin = reinterpret_cast<const u8 *>(&bf_game_code_begin);
    const u8 *const end = reinterpret_cast<const u8 *>(&bf_game_code_end);
#else
    const u8 *const begin = __start_bf_game, *const end = __stop_bf_game;
#endif
    return {begin, end};
}

} // namespace bf::runtime
