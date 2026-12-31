// Swap harness counters in the generated functions (task T-0010).
//
// port/swap/swap.py adds this header to the bf-swap build of the private copy of Reborn as the last precompiled
// header of the recompiled code, after the generated bf1943_pch.h and the coverage header of T-0001. No generated
// file is changed. It replaces the function prologue macro once more. It keeps both earlier parts: the alignment
// assumption on the guest memory base, and the first run call of the coverage counter (port/coverage). It adds one
// static word per function:
//   -2  not looked at yet: the first run passes the function's name to bf_swap_generated_run, which records a
//       function that has no source yet (the work left) and finds the function among the swapped ones;
//   -1  not swapped: later runs cost one load and one branch;
//   n   swapped function number n: every run of the generated body is counted, apart for ours switched on (should
//       never happen) and switched off. For a run while ours is on, the guest link register is kept too (the first
//       ones), so the counter file names the guest caller that reached the generated body.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif
void bf_coverage_hit(const char *name);
void bf_swap_generated_run(volatile int *slot, const char *name, unsigned long long lr);
#ifdef __cplusplus
}
#endif

#undef REX_FUNC_PROLOGUE
#define REX_FUNC_PROLOGUE()                                    \
    __builtin_assume(((__SIZE_TYPE__)base & 0x1F) == 0);       \
    do {                                                       \
        static volatile unsigned char bf_coverage_seen_;       \
        if (__builtin_expect(bf_coverage_seen_ == 0, 0)) {     \
            bf_coverage_seen_ = 1;                             \
            bf_coverage_hit(__func__);                         \
        }                                                      \
        static volatile int bf_swap_slot_ = -2;                \
        if (__builtin_expect(bf_swap_slot_ != -1, 0))          \
            bf_swap_generated_run(&bf_swap_slot_, __func__, ctx.lr); \
    } while (0)
