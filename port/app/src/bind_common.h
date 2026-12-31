// What the import bindings of task T-0166 share: the guest memory views of each group and the answer to a
// call no native group takes.
#pragma once

#include <cstdint>

#include <bf/runtime/context.h>
#include <bf/runtime/platform.h>

#include "bindings.h"

namespace bf::app
{

using u32 = std::uint32_t;

constexpr u32 kStatusInvalidHandle = 0xC0000008;
constexpr u32 kStatusInvalidParameter = 0xC000000D;
constexpr u32 kStatusAbandonedWait0 = 0x80;
constexpr u32 kStatusObjectTypeMismatch = 0xC0000024;
constexpr u32 kStatusNotImplemented = 0xC0000002;

// A group said "forward": the object or handle is not its own, and ReXGlue would have answered. Here no
// ReXGlue is left. Logs the first time for each import and gives r3 the status.
void not_answered(const char *import, PPCContext &ctx, u32 status, u32 detail);

} // namespace bf::app
