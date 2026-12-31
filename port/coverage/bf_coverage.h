// Coverage counter for the recompiled functions (task T-0001).
//
// scripts/coverage/setup.py adds this header to the private copy of Reborn (local/reborn) as a second precompiled
// header of the recompiled code, after the generated bf1943_pch.h. No generated file is changed. The header replaces
// the function prologue macro of the code generator: each recompiled function keeps one static byte, and the first
// time the function runs it passes its own name to bf_coverage_hit (bf_coverage.cpp), which sets one bit of a
// bitmap. Later calls cost one load and one branch.
//
// The original prologue (clang branch of the generated header) is kept: the assumption that the guest memory base
// is aligned to 32 bytes.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif
void bf_coverage_hit(const char *name);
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
    } while (0)
