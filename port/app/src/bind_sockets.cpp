// The sockets group's 31 imports (task T-0049) on the host (task T-0166).
//
// The answers are the group's (sockets.cpp). This file gives them the kernel as the group's ReXGlue binding does
// with the threads and sync groups on: the last error in the guest thread block (r13, the PCR's current thread,
// +0x160), the Winsock events as the sync group's events through its imports, and the waits through
// NtWaitForMultipleObjectsEx. Reborn's settings and private_match.cpp come through reborn_net() (reborn_net.h).
//
// The group's table is the one Reborn's layer reads (AppHost::sockets), so XSocket finds the game's sockets.
//
// Two entries do more than the group, as 0.4.8.12's Reborn does: connect moves the ports of a backend on this PC and
// notes the connections to the backend (online_backend.h), and sendto tells Reborn's diagnostics what was sent.
#include <bf/app/app_host.h>

#include <cstring>
#include <string>
#include <vector>

#include <bf/runtime/log.h>

#include "bind_common.h"
#include "bind_net.h"
#include "online_backend.h"
#include "platform/core/memory/guest_space.h"
#include "platform/net/common/guest.h"
#include "platform/net/sockets/host_net.h"
#include "platform/net/sockets/sockets.h"
#include "reborn_net.h"

extern "C" void bf_app_imp_NtCreateEvent(PPCContext &, std::uint8_t *);
extern "C" void bf_app_imp_NtSetEvent(PPCContext &, std::uint8_t *);
extern "C" void bf_app_imp_NtClearEvent(PPCContext &, std::uint8_t *);
extern "C" void bf_app_imp_NtClose(PPCContext &, std::uint8_t *);
extern "C" void bf_app_imp_NtWaitForMultipleObjectsEx(PPCContext &, std::uint8_t *);

namespace bf::app
{

RebornNet &reborn_net()
{
    static RebornNet net;
    return net;
}

} // namespace bf::app

namespace
{

namespace bs = bf::net::sockets;
namespace mem = bf::platform::memory;
using bf::app::AppHost;
using bf::runtime::LogLevel;
using std::uint32_t;
using std::uint8_t;

// The guest context of the import being answered on this thread, for calls into other imports.
thread_local PPCContext *t_ctx = nullptr;

uint8_t *guest_base()
{
    return AppHost::current()->virtual_base();
}

class HostPlatform final : public bs::Platform
{
public:
    uint32_t last_error(const bs::Regs &regs) override
    {
        uint8_t *base = guest_base();
        const uint32_t thread = bf::net::load_be32(base, regs.r13 + kPrcbCurrentThread);
        return bf::net::load_be32(base, thread + kLastError);
    }

    void set_last_error(const bs::Regs &regs, uint32_t code) override
    {
        uint8_t *base = guest_base();
        const uint32_t thread = bf::net::load_be32(base, regs.r13 + kPrcbCurrentThread);
        bf::net::store_be32(base, thread + kLastError, code);
    }

    uint32_t create_event(bs::Regs &regs) override
    {
        // NtCreateEvent(&handle, no attributes, notification (manual reset), not signaled), the handle in a word
        // below the guest's stack pointer, where a callee's frame would be.
        uint8_t *base = guest_base();
        const uint32_t slot = regs.r1 - 16;
        bf::net::store_be32(base, slot, 0);
        PPCContext frame = *t_ctx;
        frame.r3.u64 = slot;
        frame.r4.u64 = 0;
        frame.r5.u64 = 0;
        frame.r6.u64 = 0;
        bf_app_imp_NtCreateEvent(frame, base);
        return bf::net::load_be32(base, slot);
    }

    uint32_t close_event(bs::Regs &, uint32_t handle) override
    {
        return call_import(bf_app_imp_NtClose, handle, 0);
    }

    uint32_t set_event(bs::Regs &, uint32_t handle) override
    {
        return call_import(bf_app_imp_NtSetEvent, handle, 0);
    }

    uint32_t reset_event(bs::Regs &, uint32_t handle) override
    {
        return call_import(bf_app_imp_NtClearEvent, handle, 0);
    }

    void signal_event_from_host(uint32_t handle) override
    {
        if (!handle)
            return;
        // From the host worker there is no guest context: a bare one with the two arguments.
        PPCContext ctx{};
        ctx.r3.u64 = handle;
        ctx.r4.u64 = 0;
        bf_app_imp_NtSetEvent(ctx, guest_base());
    }

    uint32_t wait_events(bs::Regs &regs, uint32_t count, uint32_t events, uint32_t wait_type, uint32_t wait_mode,
                         uint32_t alertable, const std::uint64_t *ticks) override
    {
        uint8_t *base = guest_base();
        // The timeout as a big endian word pair below the guest's stack pointer.
        const uint32_t slot = regs.r1 - 16;
        if (ticks)
        {
            bf::net::store_be32(base, slot, static_cast<uint32_t>(*ticks >> 32));
            bf::net::store_be32(base, slot + 4, static_cast<uint32_t>(*ticks));
        }
        PPCContext frame = *t_ctx;
        frame.r3.u64 = count;
        frame.r4.u64 = events;
        frame.r5.u64 = wait_type;
        frame.r6.u64 = wait_mode;
        frame.r7.u64 = alertable;
        frame.r8.u64 = ticks ? slot : 0;
        bf_app_imp_NtWaitForMultipleObjectsEx(frame, base);
        return frame.r3.u32;
    }

    uint32_t dos_error(uint32_t status) override
    {
        return AppHost::current()->dos_error(status);
    }

    // ReXGlue scales guest durations by its time scalar, 1 unless set; this layer has no scale (bind_time.cpp).
    void scale_timeval(std::int32_t &, std::int32_t &) override {}

    bool accept_all_senders() override
    {
        auto *fn = bf::app::reborn_net().accept_all_senders;
        return fn && fn();
    }

    bool self_hosted_send(uint32_t &ip, std::uint16_t port) override
    {
        auto *fn = bf::app::reborn_net().self_hosted_send;
        return fn && fn(ip, port);
    }

    bool self_hosted_receive(uint32_t &ip, std::uint16_t port) override
    {
        auto *fn = bf::app::reborn_net().self_hosted_receive;
        return fn && fn(ip, port);
    }

    void log(const std::string &line) override
    {
        bf::runtime::write_log(LogLevel::info, "{}", std::string_view(line));
    }

    void warn(const std::string &line) override
    {
        bf::runtime::write_log(LogLevel::warn, "{}", std::string_view(line));
    }

    // Reborn's GuestReadable asks the host's memory. Here the guest space's page table answers: every page of
    // the range must be readable. Only the trace of the group calls it.
    bool guest_readable(const uint8_t *, uint32_t address, uint32_t size) override
    {
        mem::GuestSpace &space = AppHost::current()->guest_space();
        const std::uint64_t last = std::uint64_t(address) + (size ? size - 1 : 0);
        if (last > 0xFFFFFFFFull)
            return false;
        for (std::uint64_t page = address & ~0xFFFull; page <= last; page += 0x1000)
        {
            mem::Heap *heap = space.lookup_heap(static_cast<uint32_t>(page));
            uint32_t protect = 0;
            if (!heap || !heap->query_protect(static_cast<uint32_t>(page), &protect) ||
                !(protect & mem::kProtectRead))
                return false;
        }
        return true;
    }

private:
    static constexpr uint32_t kPrcbCurrentThread = 0x100; // X_KPCR prcb_data.current_thread
    static constexpr uint32_t kLastError = 0x160;         // X_KTHREAD last_error

    static uint32_t call_import(void (*fn)(PPCContext &, uint8_t *), uint32_t a, uint32_t b)
    {
        PPCContext frame = *t_ctx;
        frame.r3.u64 = a;
        frame.r4.u64 = b;
        fn(frame, guest_base());
        return frame.r3.u32;
    }
};

// A guest sockaddr_in: its port at 2 and its address at 4, both in network order.
constexpr uint32_t kPort = 2;
constexpr uint32_t kAddress = 4;

std::uint16_t guest_port(const uint8_t *base, uint32_t name)
{
    std::uint16_t port = 0;
    std::memcpy(&port, base + name + kPort, sizeof(port));
    return port;
}

uint32_t guest_address(const uint8_t *base, uint32_t name)
{
    uint32_t ip = 0;
    std::memcpy(&ip, base + name + kAddress, sizeof(ip));
    return ip;
}

void answer(bs::Entry e, PPCContext &ctx, uint8_t *base)
{
    PPCContext *outer = t_ctx;
    t_ctx = &ctx;
    bs::Regs r;
    r.r3 = ctx.r3.u64;
    r.r4 = ctx.r4.u32;
    r.r5 = ctx.r5.u32;
    r.r6 = ctx.r6.u32;
    r.r7 = ctx.r7.u32;
    r.r8 = ctx.r8.u32;
    r.r9 = ctx.r9.u32;
    r.r10 = ctx.r10.u32;
    r.r1 = ctx.r1.u32;
    r.r13 = ctx.r13.u32;
    r.lr = static_cast<uint32_t>(ctx.lr);
    bf::app::sockets_group().call(e, r, base);
    ctx.r3.u64 = r.r3;
    t_ctx = outer;
}

} // namespace

namespace bf::app
{

bs::Sockets &sockets_group()
{
    // Made once and never destroyed, as Reborn's worker thread is never stopped.
    static bs::Sockets *s = [] {
        static HostPlatform platform;
        bs::Config config = bs::config_from_environment(reborn_net().developer);
        bf::runtime::write_log(LogLevel::info,
                               "host: the sockets group answers the 31 socket imports (T-0049); call trace {}, "
                               "socket handles {:08X} to {:08X}",
                               config.trace_calls ? "on" : "off", bs::SocketTable::first_handle,
                               bs::SocketTable::last_handle);
        return new bs::Sockets(platform, config);
    }();
    return *s;
}

void end_backend_connections(PPCContext &ctx, std::uint8_t *base)
{
    bool asked = false;
    const std::vector<uint32_t> sockets = online_backend().take_connections(&asked);
    if (!asked)
        return;
    for (const uint32_t socket : sockets)
    {
        PPCContext frame = ctx;
        frame.r3.u64 = 0; // the caller
        frame.r4.u64 = socket;
        frame.r5.u64 = 2; // SD_BOTH
        answer(bs::Entry::shutdown, frame, base);
    }
    bf::runtime::write_log(LogLevel::info,
                           "BF online: {} connection(s) to sign in and Theater ended for the switch", sockets.size());
}

} // namespace bf::app

#define BF_APP_SOCKET(import, entry)                                                                              \
    BF_APP_IMPORT(NetDll_##import)                                                                               \
    {                                                                                                             \
        answer(bs::Entry::entry, ctx, base);                                                                      \
    }

BF_APP_SOCKET(WSAStartup, WSAStartup)
BF_APP_SOCKET(WSACleanup, WSACleanup)
BF_APP_SOCKET(socket, socket)

BF_APP_IMPORT(NetDll_closesocket)
{
    const uint32_t socket = ctx.r4.u32;
    answer(bs::Entry::closesocket, ctx, base);
    bf::app::online_backend().note_close(socket);
}

BF_APP_SOCKET(shutdown, shutdown)
BF_APP_SOCKET(ioctlsocket, ioctlsocket)
BF_APP_SOCKET(setsockopt, setsockopt)
BF_APP_SOCKET(getsockopt, getsockopt)
BF_APP_SOCKET(getsockname, getsockname)
BF_APP_SOCKET(getpeername, getpeername)
BF_APP_SOCKET(bind, bind)

BF_APP_IMPORT(NetDll_connect)
{
    const uint32_t socket = ctx.r4.u32, name = ctx.r5.u32;
    if (!name)
    {
        answer(bs::Entry::connect, ctx, base);
        return;
    }
    const std::uint16_t asked = guest_port(base, name);
    const std::uint16_t moved = bf::app::moved_backend_port(guest_address(base, name), asked);
    if (moved != asked)
        std::memcpy(base + name + kPort, &moved, sizeof(moved));
    answer(bs::Entry::connect, ctx, base);
    if (moved != asked)
        std::memcpy(base + name + kPort, &asked, sizeof(asked));
    bf::app::online_backend().note_connect(socket, ntohs(asked));
}

BF_APP_SOCKET(listen, listen)
BF_APP_SOCKET(accept, accept)
BF_APP_SOCKET(select, select)
BF_APP_SOCKET(WSAGetOverlappedResult, WSAGetOverlappedResult)
BF_APP_SOCKET(recv, recv)
BF_APP_SOCKET(WSARecv, WSARecv)
BF_APP_SOCKET(recvfrom, recvfrom)
BF_APP_SOCKET(WSARecvFrom, WSARecvFrom)
BF_APP_SOCKET(send, send)

BF_APP_IMPORT(NetDll_sendto)
{
    const uint32_t to = ctx.r8.u32;
    const uint32_t ip = to ? guest_address(base, to) : 0;
    const std::uint16_t port = to ? guest_port(base, to) : 0;
    answer(bs::Entry::sendto, ctx, base);
    const auto bytes = static_cast<std::int32_t>(ctx.r3.u32);
    if (auto *sent = bf::app::reborn_net().sent; sent && to && bytes >= 0)
        sent(ip, port, bytes);
}

BF_APP_SOCKET(inet_addr, inet_addr)
BF_APP_SOCKET(WSAGetLastError, WSAGetLastError)
BF_APP_SOCKET(WSASetLastError, WSASetLastError)
BF_APP_SOCKET(WSACreateEvent, WSACreateEvent)
BF_APP_SOCKET(WSACloseEvent, WSACloseEvent)
BF_APP_SOCKET(WSASetEvent, WSASetEvent)
BF_APP_SOCKET(WSAResetEvent, WSAResetEvent)
BF_APP_SOCKET(WSAWaitForMultipleEvents, WSAWaitForMultipleEvents)
BF_APP_SOCKET(__WSAFDIsSet, WSAFDIsSet)
