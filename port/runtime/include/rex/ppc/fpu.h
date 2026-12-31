// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

// The generated code names std::fma, std::isnan and std::sqrt, and takes them from here.
#include <climits>
#include <cmath>
#include <cstring>

#include "../../bf/runtime/vmx.h"
#include "context.h"

namespace rex::ppc::simd
{
// vlogefp. The second argument is VSCR[NJ], which is always set (bf/runtime/context.h).
inline simde__m128 Log2Estimate(simde__m128 value, bool)
{
    return bf::runtime::vector::log2_estimate(value);
}
} // namespace rex::ppc::simd
