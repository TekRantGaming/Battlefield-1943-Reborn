// Swap harness (task T-0010): what the generated glue (build/swap/bf_swap_glue.cpp) needs besides the counters.
//
// Our lowered functions run on guest memory with the guest stack pointer in bf_sp (scripts/verify/ir_lower.py).
// In the game many guest threads run, so bf_sp, the context of the running call (bf_ctx) and the back chain
// word (bf_swap_link) are thread local, and every entry saves and restores them, so that our function can call
// game code that calls another of ours. Only the glue includes this header: it needs the SDK headers of the
// Reborn build. Nothing from the game is in this file.
#pragma once
#include <cstdint>
#include <rex/ppc/context.h>

#include "bf_swap.h"
#include "ppc_fp.h"  // scripts/verify: bf_ppc_fpext and bf_ppc_reg_single, the NaN rules of the Level 1 model

extern "C" {
extern thread_local uint32_t bf_sp;
extern thread_local PPCContext *bf_ctx;
// The guest stack pointer our running function was called with: the back chain word of its frame.
extern thread_local uint32_t bf_swap_link;
}

// The control word cache of the context: SDK 0.10 names its calls disableFlushMode and getcsr, SDK 0.11 and later
// (Reborn 0.4.8.7 is on 0.12) DisableFlushMode and GetCSR. The glue works with either (task T-0234).
template <class Fpscr> static inline void bf_fpscr_flush_off(Fpscr &fpscr) {
    if constexpr (requires { fpscr.DisableFlushMode(); })
        fpscr.DisableFlushMode();
    else
        fpscr.disableFlushMode();
}
template <class Fpscr> static inline void bf_fpscr_reload(Fpscr &fpscr) {
    if constexpr (requires { fpscr.GetCSR(); })
        fpscr.csr = fpscr.GetCSR();
    else
        fpscr.csr = fpscr.getcsr();
}

// One entry into our code. The generated code keeps its own state in the context; we keep ours in the thread
// locals above, so they are put back when our function returns, also after a nested entry.
struct bf_swap_frame {
    PPCContext *ctx_;
    uint32_t sp_, link_;
    explicit bf_swap_frame(PPCContext &ctx) : ctx_(bf_ctx), sp_(bf_sp), link_(bf_swap_link) {
        bf_ctx = &ctx;
        bf_sp = ctx.r1.u32;
        bf_swap_link = ctx.r1.u32;
        // Our lowered scalar code runs with flush to zero off, as the generated scalar code does. The context
        // caches the host control word, so it is changed through the context.
        bf_fpscr_flush_off(ctx.fpscr);
    }
    ~bf_swap_frame() {
        bf_ctx = ctx_;
        bf_sp = sp_;
        bf_swap_link = link_;
    }
    bf_swap_frame(const bf_swap_frame &) = delete;
    bf_swap_frame &operator=(const bf_swap_frame &) = delete;
};

// The lvx and stvx of a vector argument or result between a register and guest memory (rexmin.h of the harness).
static inline void bf_vector_to_memory(uint8_t *base, uint32_t address, const PPCVRegister &v) {
    for (int i = 0; i < 16; i++) base[address + i] = v.u8[15 - i];
}
static inline void bf_vector_from_memory(const uint8_t *base, uint32_t address, PPCVRegister &v) {
    for (int i = 0; i < 16; i++) v.u8[15 - i] = base[address + i];
}
// An aggregate argument slot: up to eight bytes of guest memory, the first byte highest.
static inline uint64_t bf_pack(uint8_t *base, uint32_t address, int size) {
    uint64_t value = 0;
    for (int i = 0; i < size; i++) value |= uint64_t(base[address + i]) << (56 - 8 * i);
    return value;
}
// The generated code caches the host control word in the context. Read it again before a call into it.
static inline void bf_sync_fpscr(PPCContext &ctx) { bf_fpscr_reload(ctx.fpscr); }
