// The registers of one guest thread, as the generated code and Reborn's hooks reach them.
//
// The order and the sizes are an interface: hooks, the swap glue and the generated code read the fields by
// name, and prebuilt objects by offset.
#pragma once

#include "fpscr.h"
#include "platform.h"

namespace bf::runtime
{

union Register
{
    ::i8 s8;
    ::u8 u8;
    ::i16 s16;
    ::u16 u16;
    ::i32 s32;
    ::u32 u32;
    ::i64 s64;
    ::u64 u64;
    ::f32 f32;
    ::f64 f64;
};

struct XERRegister
{
    u8 so;
    u8 ov;
    u8 ca;
};

struct CRRegister
{
    u8 lt;
    u8 gt;
    u8 eq;
    union
    {
        u8 so;
        u8 un;
    };

    u32 raw() const noexcept { return (lt << 3) | (gt << 2) | (eq << 1) | so; }

    void set_raw(u32 value) noexcept
    {
        lt = (value >> 3) & 1;
        gt = (value >> 2) & 1;
        eq = (value >> 1) & 1;
        so = value & 1;
    }

    // An integer compare.
    template <typename T>
    void compare(T left, T right, const XERRegister &xer) noexcept
    {
        lt = left < right;
        gt = left > right;
        eq = left == right;
        so = xer.so;
    }

    // A float compare: a NaN sets only un.
    void compare(double left, double right) noexcept
    {
        un = __builtin_isnan(left) || __builtin_isnan(right);
        lt = !un && (left < right);
        gt = !un && (left > right);
        eq = !un && (left == right);
    }

    // A vector compare: cr6 says all lanes or no lane.
    void setFromMask(__m128 mask, int all) noexcept { setAllOrNone(_mm_movemask_ps(mask), all); }
    void setFromMask(__m128i mask, int all) noexcept { setAllOrNone(_mm_movemask_epi8(mask), all); }

    // The names of SDK 0.12, which its generated code and Reborn 0.4.8.12's hooks write. The same work.
    u32 GetRaw() const noexcept { return raw(); }
    void SetRaw(u32 value) noexcept { set_raw(value); }
    template <typename T>
    void Compare(T left, T right, const XERRegister &xer) noexcept
    {
        compare<T>(left, right, xer);
    }
    void Compare(double left, double right) noexcept { compare(left, right); }
    void SetFromMask(__m128 mask, int all) noexcept { setFromMask(mask, all); }
    void SetFromMask(__m128i mask, int all) noexcept { setFromMask(mask, all); }

    void setAllOrNone(int bits, int all) noexcept
    {
        lt = bits == all;
        gt = 0;
        eq = bits == 0;
        so = 0;
    }
};

// The vector status register, as SDK 0.12's generated code keeps it.
struct VSCRRegister
{
    u8 sat = 0; // 1 once a saturating operation clamped a lane
    // Vector code takes denormals as zero. SDK 0.12 sets this for each guest thread it starts, and no instruction of
    // the game changes it (mtvscr). So it is a constant, and the 6,000 places that ask for it need no test.
#if defined(BF_RUNTIME_COMPARE_CODE)
    u8 nj = 1; // a byte as in SDK 0.12, for tests/compare_code.py
#else
    static constexpr bool nj = true;
#endif
};

// Guest byte i is u8[15 - i].
union alignas(16) VRegister
{
    ::i8 s8[16];
    ::u8 u8[16];
    ::i16 s16[8];
    ::u16 u16[8];
    ::i32 s32[4];
    ::u32 u32[4];
    ::i64 s64[2];
    ::u64 u64[2];
    ::f32 f32[4];
    ::f64 f64[2];
};

} // namespace bf::runtime

using PPCRegister = bf::runtime::Register;
using PPCXERRegister = bf::runtime::XERRegister;
using PPCCRRegister = bf::runtime::CRRegister;
using PPCVRegister = bf::runtime::VRegister;
using PPCFPSCRRegister = bf::runtime::FPSCRRegister;
using PPCVSCRRegister = bf::runtime::VSCRRegister;

// clang-format off
struct alignas(0x40) PPCContext
{
    // r3 is first: it is the register most used.
    PPCRegister r3, r0, r1, r2,
                r4, r5, r6, r7, r8, r9, r10, r11, r12, r13,
                r14, r15, r16, r17, r18, r19, r20, r21, r22, r23,
                r24, r25, r26, r27, r28, r29, r30, r31;

    u64 lr;
    PPCRegister ctr;
    PPCXERRegister xer;
    PPCRegister reserved;
    u32 msr = 0x200A000;
    PPCCRRegister cr0, cr1, cr2, cr3, cr4, cr5, cr6, cr7;
    PPCFPSCRRegister fpscr;
    union
    {
        PPCVSCRRegister vscr{};
        u8 vscr_sat; // its first byte, by the name SDK 0.10's generated code writes
    };

    // The target of the last call through a pointer that missed the table.
    u32 last_indirect_target = 0;

#if !defined(BF_RUNTIME_SDK_0_10)
    // SDK 0.12 has two pointers of its own here. Nothing of ours uses the place. With it every register lies where
    // SDK 0.12 has it, and the machine code of the two can be compared (tests/compare_code.py).
    void *of_the_sdk[2] = {};
#endif

    PPCRegister f0, f1, f2, f3, f4, f5, f6, f7, f8, f9,
                f10, f11, f12, f13, f14, f15, f16, f17, f18, f19,
                f20, f21, f22, f23, f24, f25, f26, f27, f28, f29,
                f30, f31;

    PPCVRegister v0, v1, v2, v3, v4, v5, v6, v7, v8, v9,
                 v10, v11, v12, v13, v14, v15, v16, v17, v18, v19,
                 v20, v21, v22, v23, v24, v25, v26, v27, v28, v29,
                 v30, v31, v32, v33, v34, v35, v36, v37, v38, v39,
                 v40, v41, v42, v43, v44, v45, v46, v47, v48, v49,
                 v50, v51, v52, v53, v54, v55, v56, v57, v58, v59,
                 v60, v61, v62, v63, v64, v65, v66, v67, v68, v69,
                 v70, v71, v72, v73, v74, v75, v76, v77, v78, v79,
                 v80, v81, v82, v83, v84, v85, v86, v87, v88, v89,
                 v90, v91, v92, v93, v94, v95, v96, v97, v98, v99,
                 v100, v101, v102, v103, v104, v105, v106, v107, v108, v109,
                 v110, v111, v112, v113, v114, v115, v116, v117, v118, v119,
                 v120, v121, v122, v123, v124, v125, v126, v127;
};
// clang-format on

static_assert(sizeof(PPCRegister) == 8 && sizeof(PPCVRegister) == 16 && sizeof(PPCCRRegister) == 4);
#if !defined(BF_RUNTIME_SDK_0_10)
static_assert(offsetof(PPCContext, vscr) == 0x148 && offsetof(PPCContext, last_indirect_target) == 0x14C &&
                  offsetof(PPCContext, f0) == 0x160 && offsetof(PPCContext, v0) == 0x260,
              "the registers where SDK 0.12 has them");
#endif
