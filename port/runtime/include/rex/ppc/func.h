// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

#include "../../bf/runtime/function.h"

namespace rex::runtime
{
// A using declaration makes no link name, so ours cannot collide with the SDK's where both are linked.
using bf::runtime::ResolveIndirectFunction;
} // namespace rex::runtime
