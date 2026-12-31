// See xnet_core.h.

#include "xnet_core.h"

#include <cstdio>
#include <cstring>

#include "../common/guest.h"
#include "../common/online_answers.h"
#include "xmsg_apps.h"

namespace bf::net::xnet {

namespace {

// The lookup common/online_answers.h calls, on the group's config (one group in a process).
OnlineConfig *g_online = nullptr;

ServiceAddress service_lookup(uint32_t service_id)
{
    return g_online ? g_online->service(service_id) : ServiceAddress{};
}

}  // namespace

uint32_t guest_load32(uint8_t *base, uint32_t address)
{
    const uint8_t *p = guest_ptr(base, address);
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

void guest_store32(uint8_t *base, uint32_t address, uint32_t value)
{
    uint8_t *p = guest_ptr(base, address);
    p[0] = uint8_t(value >> 24);
    p[1] = uint8_t(value >> 16);
    p[2] = uint8_t(value >> 8);
    p[3] = uint8_t(value);
}

XnetGroup::XnetGroup(Runtime &runtime, OnlineConfig &online) : rt_(runtime), online_(online)
{
    g_online = &online_;
}

void XnetGroup::log_first(uint32_t key, LogLevel level, const char *text)
{
    {
        std::lock_guard lock(mutex_);
        if (!logged_.insert(key).second)
            return;
    }
    rt_.log(level, text);
}

// ---------------------------------------------------------------------------------------------------------------
// XNet (ReXGlue's xam_net.cpp unless it says Reborn)

uint32_t XnetGroup::xnet_startup(uint8_t *base, uint32_t params)
{
    // ReXGlue keeps the 13 bytes (and asserts the first, the size, in debug builds only).
    if (params) {
        std::lock_guard lock(mutex_);
        std::memcpy(startup_params_, guest_ptr(base, params), sizeof(startup_params_));
    }
    return result::success;
}

uint32_t XnetGroup::xnet_cleanup()
{
    return result::success;
}

void XnetGroup::startup_params(uint8_t out[13])
{
    std::lock_guard lock(mutex_);
    std::memcpy(out, startup_params_, sizeof(startup_params_));
}

uint32_t XnetGroup::xnet_random(uint8_t *base, uint32_t buffer, uint32_t length)
{
    // ReXGlue fills with a constant so runs repeat. A null buffer with a length would crash there; the game never
    // passes one (its wrapper at 0x82483528 hands its own buffer on).
    if (length)
        std::memset(guest_ptr(base, buffer), random_fill, length);
    return result::success;
}

uint32_t XnetGroup::xnet_connect(uint32_t address)
{
    // Reborn: plain IP needs no key exchange, so the secure connection is made at once.
    char text[96];
    std::snprintf(text, sizeof(text), "BF online: secure connection to %u.%u.%u.%u answered as made", address >> 24,
                  (address >> 16) & 0xFF, (address >> 8) & 0xFF, address & 0xFF);
    log_first(0x10000000u ^ address, LogLevel::info, text);
    return result::success;
}

uint32_t XnetGroup::xnet_get_connect_status(uint32_t /*address*/)
{
    return online::connect_status_connected;
}

uint32_t XnetGroup::xnet_xnaddr_to_inaddr(uint8_t *base, uint32_t xnaddr, uint32_t xnkid, uint32_t out)
{
    const uint32_t r3 = secure_.xnaddr_to_inaddr(base, xnaddr, xnkid, out);
    if (r3 == 0) {
        const uint32_t address = load_be32(base, out);
        char text[96];
        std::snprintf(text, sizeof(text), "BF online: secure address %u.%u.%u.%u used as is", address >> 24,
                      (address >> 16) & 0xFF, (address >> 8) & 0xFF, address & 0xFF);
        log_first(0x20000000u ^ address, LogLevel::info, text);
    }
    return r3;
}

uint32_t XnetGroup::xnet_inaddr_to_xnaddr(uint8_t *base, uint32_t address, uint32_t xnaddr, uint32_t xnkid)
{
    return secure_.inaddr_to_xnaddr(base, address, xnaddr, xnkid);
}

uint32_t XnetGroup::xnet_dns_lookup(uint8_t *base, uint32_t /*name*/, uint32_t event, uint32_t xndns_ptr)
{
    // ReXGlue looks nothing up: a block of the system heap with status 1 (an error), and the event set.
    if (xndns_ptr) {
        const uint32_t dns = rt_.system_heap_alloc(xndns_size);
        guest_store32(base, dns, 1);
        guest_store32(base, xndns_ptr, dns);
    }
    if (event)
        rt_.set_event(event);
    return result::success;
}

uint32_t XnetGroup::xnet_dns_release(uint32_t xndns)
{
    if (!xndns)
        return result::status_invalid_parameter;
    rt_.system_heap_free(xndns);
    return result::success;
}

uint32_t XnetGroup::xnet_qos_service_lookup(uint8_t *base, uint32_t /*flags*/, uint32_t event, uint32_t xnqos_ptr)
{
    // An empty XNQOS (count and count pending 0; the block is zeroed), and the event set.
    if (xnqos_ptr) {
        const uint32_t qos = rt_.system_heap_alloc(xnqos_size);
        guest_store32(base, qos, 0);
        guest_store32(base, qos + 4, 0);
        guest_store32(base, xnqos_ptr, qos);
    }
    if (event)
        rt_.set_event(event);
    return result::success;
}

uint32_t XnetGroup::xnet_qos_release(uint32_t xnqos)
{
    if (!xnqos)
        return result::status_invalid_parameter;
    rt_.system_heap_free(xnqos);
    return result::success;
}

uint32_t XnetGroup::xnet_qos_listen()
{
    return result::error_function_failed;
}

// ---------------------------------------------------------------------------------------------------------------
// Sessions (ReXGlue's xam_user.cpp)

uint32_t XnetGroup::session_create_handle(uint8_t *base, uint32_t handle_ptr)
{
    // ReXGlue writes through the pointer without a test; a null one would crash there. Not passed by the game.
    if (handle_ptr)
        guest_store32(base, handle_ptr, session_handle);
    return result::success;
}

uint32_t XnetGroup::session_ref_obj_by_handle(uint8_t *base, uint32_t /*handle*/, uint32_t object_ptr)
{
    // Any handle gives the same object (ReXGlue asserts 0xCAFEDEAD in debug builds only).
    if (object_ptr)
        guest_store32(base, object_ptr, session_object);
    return result::success;
}

// ---------------------------------------------------------------------------------------------------------------
// XMsg (Reborn's online_services.cpp for XMsgInProcessCall, then ReXGlue's xam_msg.cpp)

uint32_t XnetGroup::app_message(uint8_t *base, uint32_t app, uint32_t message, uint32_t buffer, uint32_t length,
                                Answered *who)
{
    uint32_t r3 = 0;
    AppMessage kind = AppMessage::known;
    uint32_t pause_ms = 0;
    if (app_answer(base, app, message, buffer, length, &r3, &kind, &pause_ms)) {
        *who = Answered::ours;
        if (pause_ms)
            rt_.sleep_unless_main_thread(pause_ms);  // after the writes, as ReXGlue's app sleeps
        if (kind == AppMessage::unknown) {
            // ReXGlue logs this as an error at every call; once per message is enough here.
            char text[128];
            std::snprintf(text, sizeof(text), "BF xnet: app %08X has no message %08X (X_E_FAIL)",
                          app, message);
            log_first(0x40000000u ^ (app << 24) ^ message, LogLevel::warning, text);
        }
        return r3;
    }
    *who = Answered::runtime;
    return rt_.app_dispatch(app, message, buffer, length);
}

uint32_t XnetGroup::xmsg_in_process_call(uint8_t *base, uint32_t app, uint32_t message, uint32_t param1,
                                         uint32_t param2, Answered *who)
{
    // Reborn's three answers of the XLive base app, on base + address as Reborn writes them.
    uint32_t r3 = 0;
    if (xlive_base_in_process(base, app, message, param1, param2, &service_lookup, &r3)) {
        *who = Answered::ours;
        char text[128];
        if (message == online::msg_get_service_info) {
            const uint32_t host = load_be32(base, param2 + 4);
            const uint16_t port = load_be16(base, param2 + 8);
            std::snprintf(text, sizeof(text), "BF online: service %08X is at %u.%u.%u.%u port %u", param1, host >> 24,
                          (host >> 16) & 0xFF, (host >> 8) & 0xFF, host & 0xFF, port);
            log_first(param1, LogLevel::info, text);
        } else if (message == online::msg_logon_get_hr) {
            log_first(message, LogLevel::info, "BF online: Xbox LIVE logon answered as connected");
        } else {
            log_first(message, LogLevel::info, "BF online: NAT type answered as open");
        }
        return r3;
    }
    // ReXGlue's XMsgInProcessCall_entry. It tests for X_ERROR_NOT_FOUND (0x490), not the X_E_NOTFOUND its app
    // manager gives for an unknown app, so an unknown app is not logged there. Kept: the log comes only when an app
    // itself answers 0x490.
    r3 = app_message(base, app, message, param1, param2, who);
    if (r3 == result::error_not_found) {
        char text[64];
        std::snprintf(text, sizeof(text), "XMsgInProcessCall: app %08X undefined", app);
        rt_.log(LogLevel::error, text);
    }
    return r3;
}

void XnetGroup::complete_overlapped_immediate(uint8_t *base, uint32_t overlapped, uint32_t code)
{
    // CompleteOverlappedImmediate: a length of 0 for success and 0xFFFFFFFF otherwise ("there are games that check
    // length"); then CompleteOverlappedImmediateEx: the context is the calling thread; then CompleteOverlappedEx.
    const uint32_t length = code ? 0xFFFFFFFFu : 0u;
    // The result last, as SDK 0.12 has it: a thread that polls it never reads an old length.
    guest_store32(base, overlapped + xoverlapped::context, rt_.current_thread_handle());
    guest_store32(base, overlapped + xoverlapped::extended_error, code);
    guest_store32(base, overlapped + xoverlapped::length, length);
    publish_be32(guest_ptr(base, overlapped + xoverlapped::result), 0, code);
    if (const uint32_t event = guest_load32(base, overlapped + xoverlapped::event))
        rt_.set_event(event);
    if (const uint32_t routine = guest_load32(base, overlapped + xoverlapped::completion_routine)) {
        const uint32_t thread = guest_load32(base, overlapped + xoverlapped::context);
        rt_.queue_apc(thread, routine, code, length, overlapped);
    }
}

uint32_t XnetGroup::xmsg_start_io_request(uint8_t *base, uint32_t app, uint32_t message, uint32_t overlapped,
                                          uint32_t buffer, uint32_t length, Answered *who)
{
    // xeXMsgStartIORequestEx.
    uint32_t r3 = app_message(base, app, message, buffer, length, who);
    if (r3 == result::e_notfound) {
        char text[64];
        std::snprintf(text, sizeof(text), "XMsgStartIORequestEx: app %08X undefined", app);
        rt_.log(LogLevel::error, text);
        r3 = result::e_invalidarg;
        rt_.set_last_error(result::error_not_found);
    }
    if (overlapped) {
        complete_overlapped_immediate(base, overlapped, r3);
        r3 = result::error_io_pending;
    }
    if (r3 == result::success || r3 == result::error_io_pending)
        rt_.set_last_error(0);
    return r3;
}

uint32_t XnetGroup::xmsg_cancel_io_request(uint8_t *base, uint32_t overlapped, uint32_t wait)
{
    // The request was completed when it started, so there is nothing to cancel; with `wait` the caller waits for
    // the event of the overlapped. ReXGlue reads the event without a test of the pointer; the game passes one.
    const uint32_t event = overlapped ? guest_load32(base, overlapped + xoverlapped::event) : 0;
    if (event && wait)
        rt_.wait_event(event);
    return result::success;
}

}  // namespace bf::net::xnet
