// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

#include "../bf/runtime/hook.h"
#include "ppc/context.h"

namespace rex::ppc
{
template <auto Function>
inline constexpr auto HostToGuestFunction = &bf::runtime::host_to_guest<Function>;
} // namespace rex::ppc
