// See online_answers.h.

#include "online_answers.h"

#include "guest.h"
#include "layout.h"

namespace bf::net {

bool xlive_base_in_process(uint8_t *base, uint32_t app, uint32_t message, uint32_t param1, uint32_t param2,
                           ServiceLookup lookup, uint32_t *r3)
{
    if (app != online::app_xlive_base)
        return false;
    if (message == online::msg_get_service_info && param2) {
        const ServiceAddress where = lookup ? lookup(param1) : ServiceAddress{};
        store_be32(base, param2 + layout::service_info::id, param1);
        store_be32(base, param2 + layout::service_info::address, where.host);
        store_be16(base, param2 + layout::service_info::port, where.port);
        store_be16(base, param2 + layout::service_info::reserved, 0);
        *r3 = 0;
        return true;
    }
    if (message == online::msg_logon_get_hr) {
        *r3 = online::logon_connection_established;
        return true;
    }
    if (message == online::msg_get_nat_type && param1) {
        store_be32(base, param1, online::nat_open);
        *r3 = 0;
        return true;
    }
    return false;
}

}  // namespace bf::net
