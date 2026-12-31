// See wsa_wait.h.

#include "wsa_wait.h"

namespace bf::net {

WsaWaitPlan plan_wsa_wait(uint32_t count, uint32_t events, uint32_t wait_all, uint32_t timeout_ms)
{
    WsaWaitPlan plan;
    if (count == 0 || count > wsa_maximum_wait_events || !events) {
        plan.invalid = true;
        return plan;
    }
    plan.wait_type = wait_all ? 0 : 1;
    plan.has_timeout = timeout_ms != wsa_infinite;
    plan.ticks = static_cast<uint64_t>(-static_cast<int64_t>(timeout_ms) * 10000);
    return plan;
}

WsaWaitResult wsa_wait_result(uint32_t status, uint32_t count)
{
    WsaWaitResult result;
    if (status < count || status == wait_status::timeout || status == wait_status::user_apc) {
        result.r3 = status;
        return result;
    }
    result.r3 = 0xFFFFFFFFu;
    result.set_error = true;
    return result;
}

}  // namespace bf::net
