// The part of the game's Direct3D library that drove the console's graphics chip: its command ring, the packets in it, the
// chip's registers and interrupts, its picture memory and the display. 165 functions, and nothing calls them any more:
// bind_library.cpp and bind_frame.cpp answer every call of the game that led to one (docs/app-render.md, "What is left of
// the library").
//
// Each has its answer here, so the game's own code of it is no part of the program. Should one be called all the same, the
// log names it once, and nothing happens.
#include <atomic>

#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>

#include "bind_common.h"

namespace
{

void gone(unsigned address, PPCContext &ctx, std::atomic<bool> &told)
{
    if (!told.exchange(true, std::memory_order_relaxed))
        bf::runtime::write_log(bf::runtime::LogLevel::error,
                               "render: {:08X} was called from {:08X}. It drove the console's graphics chip, which this "
                               "program does not have",
                               address, ctx.lr);
    ctx.r3.u64 = 0;
}

} // namespace

#define BF_GONE(address)                                                                                               \
    REX_HOOK_RAW(sub_##address)                                                                                        \
    {                                                                                                                  \
        static std::atomic<bool> told{false};                                                                          \
        gone(0x##address, ctx, told);                                                                                  \
    }

// The console's system for the chip and the display. Only the functions below called it.
#define BF_GONE_IMPORT(name)                                                                                           \
    BF_APP_IMPORT(name) { bf::app::not_answered(#name, ctx, 0, ctx.r3.u32); }

BF_GONE_IMPORT(VdCallGraphicsNotificationRoutines)
BF_GONE_IMPORT(VdEnableDisableClockGating)
BF_GONE_IMPORT(VdEnableRingBufferRPtrWriteBack)
BF_GONE_IMPORT(VdGetCurrentDisplayGamma)
BF_GONE_IMPORT(VdGetCurrentDisplayInformation)
BF_GONE_IMPORT(VdGetSystemCommandBuffer)
BF_GONE_IMPORT(VdInitializeEngines)
BF_GONE_IMPORT(VdInitializeRingBuffer)
BF_GONE_IMPORT(VdInitializeScalerCommandBuffer)
BF_GONE_IMPORT(VdIsHSIOTrainingSucceeded)
BF_GONE_IMPORT(VdPersistDisplay)
BF_GONE_IMPORT(VdQueryVideoFlags)
BF_GONE_IMPORT(VdQueryVideoMode)
BF_GONE_IMPORT(VdRetrainEDRAM)
BF_GONE_IMPORT(VdRetrainEDRAMWorker)
BF_GONE_IMPORT(VdSetDisplayMode)
BF_GONE_IMPORT(VdSetGraphicsInterruptCallback)
BF_GONE_IMPORT(VdSetSystemCommandBufferGpuIdentifierAddress)
BF_GONE_IMPORT(VdShutdownEngines)
BF_GONE_IMPORT(VdSwap)

// clang-format off
BF_GONE(82160048) BF_GONE(82160160) BF_GONE(821604D8) BF_GONE(82160580) BF_GONE(82160678) BF_GONE(82160FF8)
BF_GONE(82161120) BF_GONE(821611B0) BF_GONE(821614A0) BF_GONE(821642C0) BF_GONE(82164390) BF_GONE(82164580)
BF_GONE(821645F8) BF_GONE(82164640) BF_GONE(82164750) BF_GONE(821647F8) BF_GONE(82164870) BF_GONE(82164928)
BF_GONE(82164B58) BF_GONE(82164CF8) BF_GONE(82164EA0) BF_GONE(82164F68) BF_GONE(82165058) BF_GONE(82165240)
BF_GONE(82165438) BF_GONE(82165528) BF_GONE(821656B0) BF_GONE(82165788) BF_GONE(821658B0) BF_GONE(82165AA8)
BF_GONE(82165CC8) BF_GONE(82165E18) BF_GONE(82165F00) BF_GONE(82166370) BF_GONE(82166468) BF_GONE(82166650)
BF_GONE(82166A80) BF_GONE(82166C40) BF_GONE(82166D48) BF_GONE(82166E50) BF_GONE(82167350) BF_GONE(821675D8)
BF_GONE(82167AE8) BF_GONE(82167C10) BF_GONE(82167DC0) BF_GONE(82167FA0) BF_GONE(821680E8) BF_GONE(821684F8)
BF_GONE(821694C8) BF_GONE(821694E0) BF_GONE(821694F8) BF_GONE(82169530) BF_GONE(82169588) BF_GONE(821695D0)
BF_GONE(821695E8) BF_GONE(82169600) BF_GONE(821698B8) BF_GONE(821699C0) BF_GONE(8216A318) BF_GONE(8216A3D0)
BF_GONE(8216A740) BF_GONE(8216AB88) BF_GONE(8216B498) BF_GONE(8216B578) BF_GONE(8216B640) BF_GONE(8216B718)
BF_GONE(8216C008) BF_GONE(8216C2B8) BF_GONE(8216C368) BF_GONE(8216C3C0) BF_GONE(8216C3E0) BF_GONE(8216C440)
BF_GONE(8216C468) BF_GONE(8216C6D0) BF_GONE(8216C958) BF_GONE(8216C9F8) BF_GONE(8216CC58) BF_GONE(8216CCF0)
BF_GONE(8216CE30) BF_GONE(8216CF28) BF_GONE(8216D018) BF_GONE(8216D0F0) BF_GONE(8216D1B8) BF_GONE(8216D248)
BF_GONE(8216D2A8) BF_GONE(8216D2F0) BF_GONE(8216D448) BF_GONE(8216DCC0) BF_GONE(8216E208) BF_GONE(8216E608)
BF_GONE(8216E710) BF_GONE(8216E7B0) BF_GONE(8216EEA8) BF_GONE(8216EFD8) BF_GONE(8216EFE8) BF_GONE(8216F158)
BF_GONE(8216F1C8) BF_GONE(8216F230) BF_GONE(8216F680) BF_GONE(8216FB80) BF_GONE(8216FB88) BF_GONE(8216FCF0)
BF_GONE(8216FD90) BF_GONE(8216FF70) BF_GONE(82170060) BF_GONE(82170118) BF_GONE(821701F0) BF_GONE(821702F0)
BF_GONE(821705C8) BF_GONE(82170D68) BF_GONE(82172908) BF_GONE(821733C0) BF_GONE(82173F08) BF_GONE(82173F78)
BF_GONE(82174610) BF_GONE(82176308) BF_GONE(821765B8) BF_GONE(82176710) BF_GONE(82176A98) BF_GONE(82176BC0)
BF_GONE(82176DF0) BF_GONE(82176E98) BF_GONE(82176F58) BF_GONE(821783B8) BF_GONE(82178470) BF_GONE(82178668)
BF_GONE(82178A00) BF_GONE(82178AC0) BF_GONE(82178C40) BF_GONE(82178D98) BF_GONE(82179A08) BF_GONE(82179B68)
BF_GONE(82179CA8) BF_GONE(82179DE8) BF_GONE(8217A8E0) BF_GONE(8217AAB8) BF_GONE(8217ABD0) BF_GONE(8217B9D0)
BF_GONE(8217B9E0) BF_GONE(8217B9F8) BF_GONE(8217BA78) BF_GONE(8217BCE0) BF_GONE(8217BDB8) BF_GONE(8217C108)
BF_GONE(8217C3F0) BF_GONE(8217C468) BF_GONE(8217C6A8) BF_GONE(8217C788) BF_GONE(8217C868) BF_GONE(8217C9A8)
BF_GONE(8217CAA0) BF_GONE(8217CBA0) BF_GONE(8217CF20) BF_GONE(8217D100) BF_GONE(8217D418) BF_GONE(8217D5B0)
BF_GONE(8217D658) BF_GONE(8217D838) BF_GONE(8217DA40) BF_GONE(8217DBC0) BF_GONE(8217E0D0) BF_GONE(8217E3B8)
BF_GONE(8217E648) BF_GONE(8217EBB0) BF_GONE(821800A8)
// clang-format on
