// The typed hook wrappers of one side (helpers_ours.cpp, helpers_sdk.cpp).
#pragma once

namespace BF_SIDE
{
namespace
{

void hook(int signature, PPCContext &ctx, std::uint8_t *base)
{
    switch (signature)
    {
    case 0: BF_WRAP(hook_many); break;
    case 1: BF_WRAP(hook_floats); break;
    case 2: BF_WRAP(hook_float_tail); break;
    case 3: BF_WRAP(hook_pointer); break;
    case 4: BF_WRAP(hook_negative); break;
    case 5: BF_WRAP(hook_nothing); break;
    case 6: BF_WRAP(hook_bool); break;
    case 7: BF_WRAP(hook_wide); break;
    }
}

} // namespace
} // namespace BF_SIDE
