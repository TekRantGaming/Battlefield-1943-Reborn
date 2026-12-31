// The XNet, XNet logon, XMsg and XAM session imports of the game (task T-0050), without ReXGlue.
//
// Each entry gives Reborn 0.4.8's answer where Reborn defines the import (`bf/src/online_services.cpp`) and
// ReXGlue's otherwise (`src/kernel/xam/xam_net.cpp`, `xam_msg.cpp`, `xam_user.cpp`, `xam_misc.cpp` and the apps
// of `src/kernel/xam/apps/` in the SDK copy of local/reborn, read at 96ff0b1f). What ReXGlue keeps in its own
// objects (events, threads, the system heap, the apps this group does not answer) is reached through the
// Runtime below: our own groups in the program (port/app/src/bind_xnet.cpp), a fake in the host tests.
//
// Registers: every NetDll_ import takes the caller kind in r3 and its own arguments from r4. The XNetLogon,
// XMsg and XamSession imports take theirs from r3. A stub of ReXGlue leaves r3 as the caller put it; ours do
// the same (the entries of that kind return nothing).
#pragma once

#include <cstdint>
#include <mutex>
#include <set>

#include "../common/secure_address.h"
#include "online_config.h"

namespace bf::net::xnet {

// Results as ReXGlue defines them (`include/rex/system/xtypes.h`).
namespace result {
constexpr uint32_t success = 0;
constexpr uint32_t e_fail = 0x80004005u;              // X_E_FAIL
constexpr uint32_t e_invalidarg = 0x80070057u;        // X_E_INVALIDARG
constexpr uint32_t e_notfound = 0x80070490u;          // X_E_NOTFOUND, an app the app manager does not have
constexpr uint32_t error_not_found = 0x490u;          // X_ERROR_NOT_FOUND, the last error then
constexpr uint32_t error_io_pending = 0x3E5u;         // X_ERROR_IO_PENDING
constexpr uint32_t error_function_failed = 0x65Bu;    // X_ERROR_FUNCTION_FAILED
constexpr uint32_t status_invalid_parameter = 0xC000000Du;  // X_STATUS_INVALID_PARAMETER
constexpr uint32_t logon_not_logged_on = 0x80151802u;  // what ReXGlue's XLive base app gives for a service
}  // namespace result

// ReXGlue's fixed answers of the session imports (`xam_user.cpp`).
constexpr uint32_t session_handle = 0xCAFEDEADu;
constexpr uint32_t session_object = 0xDEADF00Du;

// XNetRandom of ReXGlue fills with this byte, so runs repeat.
constexpr uint8_t random_fill = 0xBB;

// Sizes of the guest blocks ReXGlue takes from its system heap: XNDNS (status, count, 8 addresses) and XNQOS with
// one XNQOSINFO.
constexpr uint32_t xndns_size = 40;
constexpr uint32_t xnqos_size = 32;

// XAM_OVERLAPPED (XOVERLAPPED of the Xbox SDK), as `include/rex/system/xio.h` reads it.
namespace xoverlapped {
constexpr uint32_t result = 0x00;
constexpr uint32_t length = 0x04;
constexpr uint32_t context = 0x08;
constexpr uint32_t event = 0x0C;
constexpr uint32_t completion_routine = 0x10;
constexpr uint32_t completion_context = 0x14;
constexpr uint32_t extended_error = 0x18;
constexpr uint32_t size = 0x1C;
}  // namespace xoverlapped

enum class LogLevel { info, warning, error };

// What the runtime does for this group. Every call is made on the guest thread that called the import.
class Runtime {
public:
    // The answer of an XAM app this group does not answer itself (ReXGlue's AppManager::DispatchMessageSync):
    // result::e_notfound when no app has that id.
    virtual uint32_t app_dispatch(uint32_t app, uint32_t message, uint32_t buffer, uint32_t length) = 0;
    // The handle of the calling guest thread (XThread::GetCurrentThreadHandle).
    virtual uint32_t current_thread_handle() = 0;
    // Sets the event of that handle, when it is one (XEvent::Set(0, false)).
    virtual void set_event(uint32_t handle) = 0;
    // Waits for the event of that handle, alertable and without a time limit, when it is one
    // (XEvent::Wait(0, 0, true, nullptr)).
    virtual void wait_event(uint32_t handle) = 0;
    // Queues the completion routine of an overlapped on the thread of that handle, when it is one
    // (XThread::EnqueueApc(routine, result, length, overlapped)).
    virtual void queue_apc(uint32_t thread_handle, uint32_t routine, uint32_t arg1, uint32_t arg2,
                           uint32_t arg3) = 0;
    // The last error of the calling guest thread (XThread::SetLastError).
    virtual void set_last_error(uint32_t code) = 0;
    // A zeroed block of the system heap, aligned to 0x20 (Memory::SystemHeapAlloc), or 0; and its free.
    virtual uint32_t system_heap_alloc(uint32_t size) = 0;
    virtual void system_heap_free(uint32_t address) = 0;
    virtual void log(LogLevel level, const char *text) = 0;
    // Sleeps `ms` milliseconds unless the calling guest thread is the title's main thread (XThread::main_thread),
    // as ReXGlue's XMP app does in XMPGetPlaybackController (task T-0174).
    virtual void sleep_unless_main_thread(uint32_t ms) = 0;

protected:
    ~Runtime() = default;
};

// Where a guest address is in host memory. Our guest space has every address at base + address (host_pages.cpp), as
// SDK 0.12 of Reborn 0.4.8.12 has.
inline uint8_t *guest_ptr(uint8_t *base, uint32_t address)
{
    return base + address;
}

uint32_t guest_load32(uint8_t *base, uint32_t address);
void guest_store32(uint8_t *base, uint32_t address, uint32_t value);

// Who answered an XMsg call: our code, or the runtime's app (a message or an app this group leaves to it).
enum class Answered { ours, runtime };

// The whole group: its state (the XNetStartup parameters, the secure address table) and the entries.
class XnetGroup {
public:
    XnetGroup(Runtime &runtime, OnlineConfig &online);

    // NetDll_XNetStartup(caller r3, params r4) and NetDll_XNetCleanup(caller r3, params r4).
    uint32_t xnet_startup(uint8_t *base, uint32_t params);
    uint32_t xnet_cleanup();
    // NetDll_XNetRandom(caller r3, buffer r4, length r5).
    uint32_t xnet_random(uint8_t *base, uint32_t buffer, uint32_t length);
    // NetDll_XNetConnect(caller r3, address r4) and NetDll_XNetGetConnectStatus(caller r3, address r4): Reborn.
    uint32_t xnet_connect(uint32_t address);
    uint32_t xnet_get_connect_status(uint32_t address);
    // NetDll_XNetXnAddrToInAddr(caller r3, &xnaddr r4, &xnkid r5, &address r6) and
    // NetDll_XNetInAddrToXnAddr(caller r3, address r4, &xnaddr r5, &xnkid r6): Reborn.
    uint32_t xnet_xnaddr_to_inaddr(uint8_t *base, uint32_t xnaddr, uint32_t xnkid, uint32_t out);
    uint32_t xnet_inaddr_to_xnaddr(uint8_t *base, uint32_t address, uint32_t xnaddr, uint32_t xnkid);
    // NetDll_XNetDnsLookup(caller r3, name r4, event r5, &xndns r6) and NetDll_XNetDnsRelease(caller r3, xndns r4).
    uint32_t xnet_dns_lookup(uint8_t *base, uint32_t name, uint32_t event, uint32_t xndns_ptr);
    uint32_t xnet_dns_release(uint32_t xndns);
    // NetDll_XNetQosServiceLookup(caller r3, flags r4, event r5, &xnqos r6), NetDll_XNetQosRelease(caller r3,
    // xnqos r4), NetDll_XNetQosListen(caller r3, id r4, data r5, size r6, r7, flags r8).
    uint32_t xnet_qos_service_lookup(uint8_t *base, uint32_t flags, uint32_t event, uint32_t xnqos_ptr);
    uint32_t xnet_qos_release(uint32_t xnqos);
    uint32_t xnet_qos_listen();

    // XamSessionCreateHandle(&handle r3) and XamSessionRefObjByHandle(handle r3, &object r4).
    uint32_t session_create_handle(uint8_t *base, uint32_t handle_ptr);
    uint32_t session_ref_obj_by_handle(uint8_t *base, uint32_t handle, uint32_t object_ptr);

    // XMsgInProcessCall(app r3, message r4, param1 r5, param2 r6).
    uint32_t xmsg_in_process_call(uint8_t *base, uint32_t app, uint32_t message, uint32_t param1, uint32_t param2,
                                  Answered *who);
    // XMsgStartIORequest(app r3, message r4, &overlapped r5, buffer r6, length r7); the Ex form has a pointer in r8
    // that ReXGlue never reads.
    uint32_t xmsg_start_io_request(uint8_t *base, uint32_t app, uint32_t message, uint32_t overlapped,
                                   uint32_t buffer, uint32_t length, Answered *who);
    // XMsgCancelIORequest(&overlapped r3, wait r4).
    uint32_t xmsg_cancel_io_request(uint8_t *base, uint32_t overlapped, uint32_t wait);

    // An app message as ReXGlue's app manager answers it, our apps first (xmsg_apps.h).
    uint32_t app_message(uint8_t *base, uint32_t app, uint32_t message, uint32_t buffer, uint32_t length,
                         Answered *who);

    // KernelState::CompleteOverlappedImmediate: the overlapped done at once with `code`.
    void complete_overlapped_immediate(uint8_t *base, uint32_t overlapped, uint32_t code);

    // The XNetStartup parameters kept (ReXGlue's xnet_startup_params; only XNetGetOpt reads them there, which the
    // game does not import).
    void startup_params(uint8_t out[13]);

private:
    void log_first(uint32_t key, LogLevel level, const char *text);

    Runtime &rt_;
    OnlineConfig &online_;
    SecureAddressTable secure_;
    std::mutex mutex_;
    std::set<uint32_t> logged_;  // the keys of the lines logged once (Reborn's FirstTime)
    uint8_t startup_params_[13] = {};
};

}  // namespace bf::net::xnet
