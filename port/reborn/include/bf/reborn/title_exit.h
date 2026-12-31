// Why a title ended by itself. The host tells the app with it (StartConfig::title_ended).
#pragma once

#include <cstdint>

namespace rex::kernel
{

enum class TitleExitReason : std::uint8_t
{
    kNormalExit,     // its main thread returned
    kHardExit,       // HalReturnToFirmware
    kTitleDataError, // its data could not be read
    kBugCheck,       // KeBugCheck or KeBugCheckEx
};

} // namespace rex::kernel
