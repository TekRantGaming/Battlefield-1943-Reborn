// See xmsg_apps.h. Each case names the message as ReXGlue's log line names it.

#include "xmsg_apps.h"

#include "xnet_core.h"

namespace bf::net::xnet {

namespace {

// XLiveBaseApp::DispatchMessageSync. Reborn's three answers of XMsgInProcessCall come before this
// (common/online_answers.h); XMsgStartIORequest reaches this table as it is.
uint32_t xlive_base(uint8_t *base, uint32_t message, uint32_t buffer, AppMessage *kind)
{
    *kind = AppMessage::known;
    switch (message) {
    case 0x00058004:  // XLiveBaseGetLogonId: a 1 in the buffer
        guest_store32(base, buffer, 1);
        return result::success;
    case 0x00058006:  // XLiveBaseGetNatType: open NAT
        guest_store32(base, buffer, 1);
        return result::success;
    case 0x00058007:  // CXLiveLogon::GetServiceInfo
        return result::logon_not_logged_on;
    case 0x00058020:  // CXLiveFriends::Enumerate
    case 0x00058023:  // CXLiveMessaging::XMessageGameInviteGetAcceptedInfo
        return result::e_fail;
    case 0x00058046:  // XLiveBaseUnk58046
    case 0x00058037:  // XPresenceInitialize
        return result::success;
    }
    *kind = AppMessage::unknown;
    return result::e_fail;
}

// XgiApp::DispatchMessageSync, except XGIUserWriteAchievements.
uint32_t xgi(uint8_t *base, uint32_t message, uint32_t buffer, AppMessage *kind)
{
    *kind = AppMessage::known;
    switch (message) {
    case 0x000B0006:  // XGIUserSetContextEx
    case 0x000B0007:  // XGIUserSetPropertyEx
    case 0x000B0010:  // XGISessionCreateImpl
    case 0x000B0011:  // XGISessionDelete
    case 0x000B0012:  // XGISessionJoinLocal or XGISessionJoinRemote
    case 0x000B0014:  // XSessionStart (X_STATUS_SUCCESS, also 0)
    case 0x000B0015:  // XSessionEnd
    case 0x000B0016:  // XSessionSearch
    case 0x000B0018:  // XSessionModify
    case 0x000B0019:  // XSessionGetInvitationData
    case 0x000B001A:  // XSessionArbitrationRegister
    case 0x000B001B:  // XSessionSearchByID
    case 0x000B001C:  // XSessionSearchEx
    case 0x000B001D:  // XSessionGetDetails
    case 0x000B001E:  // XSessionMigrateHost
    case 0x000B001F:  // XSessionModifySkill
    case 0x000B0020:  // XUserResetStatsView
    case 0x000B0021:  // XUserReadStats
    case 0x000B0025:  // XSessionWriteStats
    case 0x000B0026:  // XSessionFlushStats
    case 0x000B003D:  // XUserGetANID
    case 0x000B0060:  // XSessionSearchByIds
    case 0x000B0065:  // XSessionSearchWeighted
    case 0x000B0071:  // XGI 0x000B0071
        return result::success;
    case 0x000B0036:  // XInvalidateGamerTileCache
        return result::e_fail;
    case 0x000B0041: {  // XGIUserGetContext: the value word of the context (+4) gets 0, and the call fails
        const uint32_t context = guest_load32(base, buffer + 16);
        if (context)
            guest_store32(base, context + 4, 0);
        return result::e_fail;
    }
    }
    *kind = AppMessage::unknown;
    return result::e_fail;
}

// XmpApp::DispatchMessageSync, message 0x0007001B (XMPGetPlaybackController). The buffer is {client,
// controller pointer, locked pointer}; both words get 0 (the title is the controller, nothing locked) and the call
// succeeds. ReXGlue then sleeps 10 ms when the caller is not the main thread (xmp_poll_pause_ms). ReXGlue writes
// through a null pointer too; ours skips it, as the group does wherever ReXGlue would crash (README.md).
uint32_t xmp_get_playback_controller_answer(uint8_t *base, uint32_t buffer)
{
    if (!buffer)
        return result::success;
    // In ReXGlue's order: the locked pointer is read after the first store.
    const uint32_t controller = guest_load32(base, buffer + 4);
    if (controller)
        guest_store32(base, controller, 0);
    const uint32_t locked = guest_load32(base, buffer + 8);
    if (locked)
        guest_store32(base, locked, 0);
    return result::success;
}

}  // namespace

bool app_answer(uint8_t *base, uint32_t app, uint32_t message, uint32_t buffer, uint32_t /*length*/,
                uint32_t *result, AppMessage *kind, uint32_t *pause_ms)
{
    if (pause_ms)
        *pause_ms = 0;
    if (app == app_xmp && message == xmp_get_playback_controller) {
        *kind = AppMessage::known;
        *result = xmp_get_playback_controller_answer(base, buffer);
        if (pause_ms)
            *pause_ms = xmp_poll_pause_ms;
        return true;
    }
    if (app == app_xlive_base) {
        *result = xlive_base(base, message, buffer, kind);
        return true;
    }
    if (app == app_xgi && message != xgi_write_achievements) {
        *result = xgi(base, message, buffer, kind);
        return true;
    }
    return false;
}

}  // namespace bf::net::xnet
