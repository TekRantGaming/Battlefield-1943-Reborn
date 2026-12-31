// A function with a weak alias, as the generated code has one for each of its functions.

#include "runtime_test.h"

__attribute__((alias("__imp__bf_test_hooked"))) __attribute__((weak, noinline)) extern "C" REX_FUNC(bf_test_hooked);

REX_EXTERN(__imp__bf_test_hooked)
{
    (void)base;
    ctx.r3.u64 = 1;
}

PPCFunc *bf_test_hooked_address()
{
    return &bf_test_hooked;
}
