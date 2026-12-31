// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

#include "call.h"

// The game's functions lie together in the program (bf::runtime::game_code).
#if REX_PLATFORM_WIN32
#define REX_RECOMPILED_CODE_SECTION __attribute__((section(".text$game$m")))
#else
#define REX_RECOMPILED_CODE_SECTION __attribute__((section("bf_game")))
#endif
#define REX_RECOMPILED_CODE() ::bf::runtime::game_code()

// The generator lets a hook replace every function of the game: sub_X is a weak name of __imp__sub_X. The compiler can
// then merge no function into its callers, although only about 530 of 48,614 have a hook. The build knows them
// (runtime_build.hooked_names) and gives each file a header with BF_HOOKED_sub_X for those that it defines. They keep
// both names. Any other is a plain function with the name sub_X alone. A hook of one that the list does not know is
// told by the linker: two functions of one name.
#ifdef BF_HOOKED_ONLY
#define BF_SECOND_(a, b, ...) b
#define BF_SECOND(...) BF_SECOND_(__VA_ARGS__)
#define BF_DEFINE_JOIN_(a, b) a##b
#define BF_DEFINE_JOIN(a, b) BF_DEFINE_JOIN_(a, b)
#define BF_DEFINE_0(name) REX_RECOMPILED_CODE_SECTION REX_EXTERN(name)
#define BF_DEFINE_1(name)                                                                                              \
    __attribute__((alias("__imp__" #name))) __attribute__((weak, noinline)) extern "C" REX_FUNC(name);                 \
    REX_RECOMPILED_CODE_SECTION REX_EXTERN(__imp__##name)
#define DEFINE_REX_FUNC(name) BF_DEFINE_JOIN(BF_DEFINE_, BF_SECOND(BF_HOOKED_##name, 0, ))(name)

// A copy of a small function that another file of the game's code defines (port/runtime/build/game_order.py). The
// compiler merges it into its callers in this file and makes no code of it. A hooked one is not taken: its callers have
// to reach the hook.
#define BF_COPY_0(name) extern "C" inline __attribute__((gnu_inline)) REX_FUNC(name)
#define BF_COPY_1(name) [[maybe_unused]] static REX_FUNC(bf_hooked_##name)
#define COPY_REX_FUNC(name) BF_DEFINE_JOIN(BF_COPY_, BF_SECOND(BF_HOOKED_##name, 0, ))(name)

// What a function does for a hook of it alone (without_idle_work in game_order.py).
#define BF_FOR_HOOK_0(...)
#define BF_FOR_HOOK_1(...) __VA_ARGS__
#define ONLY_FOR_HOOK(name, ...) BF_DEFINE_JOIN(BF_FOR_HOOK_, BF_SECOND(BF_HOOKED_##name, 0, ))(__VA_ARGS__)
#else
#define ONLY_FOR_HOOK(name, ...) __VA_ARGS__
#endif
