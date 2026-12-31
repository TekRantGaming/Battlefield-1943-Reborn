// The hook macros. A hook is a strong sub_<ADDR> over the generated weak one. The original stays at
// __imp__sub_<ADDR>.
//
// A typed hook takes integers, enums, floats and pointers to guest memory, and returns one of them or
// nothing. Reborn 0.4.8 has raw hooks only.
#pragma once

#include <cstring>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "context.h"
#include "function.h"
#include "log.h"

namespace bf::runtime
{

inline constexpr std::size_t kRegisterIntegers = 8; // r3 to r10
inline constexpr std::size_t kRegisterFloats = 13;  // f1 to f13
inline constexpr u32 kStackArguments = 0x54;        // from r1, 8 bytes each

inline u64 integer_argument(const PPCContext &ctx, u8 *base, std::size_t index)
{
    const PPCRegister *const in_registers[kRegisterIntegers] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6,
                                                               &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    // A register gives its low word only.
    if (index < kRegisterIntegers)
        return in_registers[index]->u32;
    const u32 at = ctx.r1.u32 + kStackArguments + static_cast<u32>(index - kRegisterIntegers) * 8;
    u32 word;
    std::memcpy(&word, guest_pointer(base, at), sizeof(word));
    return __builtin_bswap32(word);
}

inline double float_argument(const PPCContext &ctx, std::size_t index)
{
    const PPCRegister *const in_registers[kRegisterFloats] = {
        &ctx.f1, &ctx.f2, &ctx.f3, &ctx.f4, &ctx.f5, &ctx.f6, &ctx.f7,
        &ctx.f8, &ctx.f9, &ctx.f10, &ctx.f11, &ctx.f12, &ctx.f13};
    return index < kRegisterFloats ? in_registers[index]->f64 : 0.0;
}

template <typename T>
T hook_argument(PPCContext &ctx, u8 *base, std::size_t integer, std::size_t floating)
{
    if constexpr (std::is_floating_point_v<T>)
    {
        return static_cast<T>(float_argument(ctx, floating));
    }
    else if constexpr (std::is_pointer_v<T>)
    {
        const u32 address = static_cast<u32>(integer_argument(ctx, base, integer));
        return address ? reinterpret_cast<T>(guest_pointer(base, address)) : nullptr;
    }
    else
    {
        static_assert(std::is_integral_v<T> || std::is_enum_v<T>, "a typed hook cannot take this type");
        return static_cast<T>(integer_argument(ctx, base, integer));
    }
}

// How many arguments of the same kind come before this one.
template <typename... Args>
constexpr std::size_t ordinal([[maybe_unused]] std::size_t position, [[maybe_unused]] bool floating)
{
    const bool kinds[] = {std::is_floating_point_v<Args>..., false};
    std::size_t count = 0;
    for (std::size_t i = 0; i < position; ++i)
        count += kinds[i] == floating;
    return count;
}

template <auto Function, typename R, typename... Args, std::size_t... I>
void call_hook([[maybe_unused]] PPCContext &ctx, [[maybe_unused]] u8 *base, R (*)(Args...), std::index_sequence<I...>)
{
    std::tuple<Args...> args{
        hook_argument<Args>(ctx, base, ordinal<Args...>(I, false), ordinal<Args...>(I, true))...};
    if constexpr (std::is_void_v<R>)
    {
        std::apply(Function, args);
    }
    else
    {
        const R result = std::apply(Function, args);
        if constexpr (std::is_pointer_v<R>)
        {
            // The difference from base, also for the physical window, as the old runtime gave it.
            ctx.r3.u64 = result ? static_cast<u32>(reinterpret_cast<std::uintptr_t>(result) -
                                                   reinterpret_cast<std::uintptr_t>(base))
                                : 0;
        }
        else if constexpr (std::is_floating_point_v<R>)
        {
            ctx.f1.f64 = result;
        }
        else
        {
            ctx.r3.u64 = static_cast<u64>(result);
        }
    }
}

template <typename R, typename... Args>
constexpr auto argument_indexes(R (*)(Args...))
{
    return std::index_sequence_for<Args...>{};
}

template <auto Function>
__attribute__((noinline)) void host_to_guest(PPCContext &ctx, u8 *base)
{
    call_hook<Function>(ctx, base, Function, argument_indexes(Function));
}

// The functions exported by name, for the binding of the imports.
struct NamedFunction
{
    const char *name;
    PPCFunc *function;
};

std::vector<NamedFunction> &named_functions();
PPCFunc *find_named_function(const char *name);

struct NamedFunctionEntry
{
    NamedFunctionEntry(const char *name, PPCFunc *function) { named_functions().push_back({name, function}); }
};

} // namespace bf::runtime

#define REX_HOOK(subroutine, function)                     \
    extern "C" REX_FUNC(subroutine)                        \
    {                                                      \
        ::bf::runtime::host_to_guest<function>(ctx, base); \
    }

#define REX_HOOK_RAW(name) extern "C" REX_FUNC(name)

#define REX_STUB(subroutine)                  \
    extern "C" REX_FUNC(subroutine)           \
    {                                         \
        (void)base;                           \
        REXKRNL_WARN("{} STUB", #subroutine); \
    }

#define REX_STUB_LOG(subroutine, message)                    \
    extern "C" REX_FUNC(subroutine)                          \
    {                                                        \
        (void)base;                                          \
        REXKRNL_WARN("{} STUB: {}", #subroutine, (message)); \
    }

#define REX_STUB_RETURN(subroutine, value)                                              \
    extern "C" REX_FUNC(subroutine)                                                     \
    {                                                                                   \
        (void)base;                                                                     \
        REXKRNL_WARN("{} STUB, returns {:#x}", #subroutine, static_cast<u32>(value));   \
        ctx.r3.u64 = (value);                                                           \
    }

#define REX_EXPORT(name, function) \
    REX_HOOK(name, function)       \
    static ::bf::runtime::NamedFunctionEntry bf_named_##name(#name, &name);

#define REX_EXPORT_STUB(name) \
    REX_STUB(name)            \
    static ::bf::runtime::NamedFunctionEntry bf_named_##name(#name, &name);

#define REX_EXPORT_STUB_RETURN(name, value) \
    REX_STUB_RETURN(name, value)            \
    static ::bf::runtime::NamedFunctionEntry bf_named_##name(#name, &name);
