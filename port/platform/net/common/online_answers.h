// The Xbox LIVE answers Reborn 0.4.8 gives (`online_services.cpp`, `live_layers.cpp`), as values and guest
// memory writes. The imports that use them belong to the XNet and XAM tasks; the config (where the backend
// is) comes from Reborn's settings there.
//
// Battlefield 1943 reached EA's servers through Xbox LIVE Server Platform: at start it asks for two EA
// services, 0x45410004 and 0x45410805, with XMsgInProcessCall(0xFC, 0x58007, service id, &info). ReXGlue
// answers "not logged on" (0x80151802), the game then knows no EA server and Multiplayer fails with reason 14
// about 6 seconds after it is chosen. Reborn answers three messages of the XLive base app (0xFC):
//   0x00058007 XOnlineGetServiceInfo(id, &info)  the service at the configured backend address and port
//   0x00058003 XLiveBaseLogonGetHR               XONLINE_S_LOGON_CONNECTION_ESTABLISHED
//   0x00058006 XLiveBaseGetNatType(&type)        open NAT (1)
// and hands every other message to the runtime.
#pragma once

#include <cstdint>

namespace bf::net {

namespace online {
constexpr uint32_t app_xlive_base = 0xFC;
constexpr uint32_t msg_get_service_info = 0x00058007;
constexpr uint32_t msg_logon_get_hr = 0x00058003;
constexpr uint32_t msg_get_nat_type = 0x00058006;
constexpr uint32_t logon_connection_established = 0x001510F0;  // XONLINE_S_LOGON_CONNECTION_ESTABLISHED
constexpr uint32_t nat_open = 1;                               // XONLINE_NAT_OPEN
constexpr uint32_t connect_status_connected = 2;               // XNET_CONNECT_STATUS_CONNECTED

// XNetGetEthernetLinkStatus as Reborn raises it when ReXGlue reports no link (0): active, 100 Mbps, full duplex.
constexpr uint32_t ethernet_link_up = 0x01 | 0x02 | 0x08;

// XNetGetTitleXnAddr flags Reborn adds when ReXGlue reports an address (more than 1): Ethernet, DHCP, gateway,
// DNS, online.
constexpr uint32_t xnaddr_online_flags = 0x02 | 0x08 | 0x20 | 0x40 | 0x80;
}  // namespace online

// Where a service is: an IPv4 address (host order) and a port.
struct ServiceAddress {
    uint32_t host = 0x7F000001u;
    uint16_t port = 0;
};

using ServiceLookup = ServiceAddress (*)(uint32_t service_id);

// XMsgInProcessCall(app r3, message r4, param1 r5, param2 r6). Returns true when answered here, with `r3`
// set; false when the call goes on to the runtime's own answer, with guest memory untouched.
bool xlive_base_in_process(uint8_t *base, uint32_t app, uint32_t message, uint32_t param1, uint32_t param2,
                           ServiceLookup lookup, uint32_t *r3);

// XNetGetTitleXnAddr after the runtime's own answer `status`: Reborn's flags added unless the address is
// pending (0) or none (1).
inline uint32_t title_xnaddr_status(uint32_t status)
{
    return status > 1 ? status | online::xnaddr_online_flags : status;
}

// XNetGetEthernetLinkStatus after the runtime's own answer.
inline uint32_t ethernet_link_status(uint32_t status)
{
    return status == 0 ? online::ethernet_link_up : status;
}

}  // namespace bf::net
