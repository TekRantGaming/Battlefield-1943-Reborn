// The game's three XamInput imports on the input system, as ReXGlue answered them (xam_input.cpp). No platform
// group has them (docs/platform-net.md leaves them to the input group, which is this layer). They are registered
// by name: the loader binds them, and Reborn's own GetState and SetState find their original there.

#include <bf/reborn/input.h>
#include <bf/runtime/hook.h>

#include <atomic>

namespace
{

constexpr u32 kFlagGamepad = 1;
constexpr u32 kFlagAnyUser = 1u << 30;
constexpr u32 kAnyUser = 0xFF;

std::atomic<rex::system::IInputSystem *> g_input{nullptr};

template <typename T>
T *guest(u8 *base, u32 address)
{
    return address ? reinterpret_cast<T *>(bf::runtime::guest_pointer(base, address)) : nullptr;
}

// Another kind of device than a gamepad is asked for.
bool other_device(u32 flags)
{
    return (flags & 0xFF) && !(flags & kFlagGamepad);
}

void get_capabilities(PPCContext &__restrict ctx, u8 *base)
{
    auto *out = guest<rex::input::X_INPUT_CAPABILITIES>(base, ctx.r5.u32);
    const u32 flags = ctx.r4.u32;
    u32 user = ctx.r3.u32;
    u32 result = X_ERROR_DEVICE_NOT_CONNECTED;
    if (!out)
        result = X_ERROR_BAD_ARGUMENTS;
    else if (!other_device(flags))
    {
        if ((user & 0xFF) == kAnyUser || (flags & kFlagAnyUser))
            user = 0;
        if (rex::system::IInputSystem *input = g_input.load(std::memory_order_acquire))
            result = input->GetCapabilities(user, flags, out);
    }
    ctx.r3.u64 = result;
}

void get_state(PPCContext &__restrict ctx, u8 *base)
{
    // A null pointer is allowed: the game asks whether a pad is there.
    auto *out = guest<rex::input::X_INPUT_STATE>(base, ctx.r5.u32);
    const u32 flags = ctx.r4.u32;
    u32 user = ctx.r3.u32;
    u32 result = X_ERROR_DEVICE_NOT_CONNECTED;
    if (!other_device(flags))
    {
        if ((user & 0xFF) == kAnyUser || (flags & kFlagAnyUser))
            user = 0;
        if (rex::system::IInputSystem *input = g_input.load(std::memory_order_acquire))
            result = input->GetState(user, out);
    }
    ctx.r3.u64 = result;
}

void set_state(PPCContext &__restrict ctx, u8 *base)
{
    auto *vibration = guest<rex::input::X_INPUT_VIBRATION>(base, ctx.r5.u32);
    u32 user = ctx.r3.u32;
    u32 result = X_ERROR_DEVICE_NOT_CONNECTED;
    if (!vibration)
        result = X_ERROR_BAD_ARGUMENTS;
    else
    {
        if ((user & 0xFF) == kAnyUser)
            user = 0;
        if (rex::system::IInputSystem *input = g_input.load(std::memory_order_acquire))
            result = input->SetState(user, vibration);
    }
    ctx.r3.u64 = result;
}

const bf::runtime::NamedFunctionEntry g_capabilities("__imp__XamInputGetCapabilities", &get_capabilities);
const bf::runtime::NamedFunctionEntry g_get_state("__imp__XamInputGetState", &get_state);
const bf::runtime::NamedFunctionEntry g_set_state("__imp__XamInputSetState", &set_state);

} // namespace

void bf::reborn::set_game_input(rex::system::IInputSystem *input)
{
    g_input.store(input, std::memory_order_release);
}
