// The host test of task T-0166: create_host, setup, load_image and prepare_main_thread on the player's files,
// then the mounts and the bound imports. app_build.py test builds it with the game code on our runtime; every
// import that is not bound here stops with its name. No ReXGlue header or library. The main thread is made but
// never resumed, so no game code runs. Last, SDK 0.12's four delay calls through the router (task T-0261).
//
//   host_test <folder of default.xex>
//
// BF_TEST_MORE=<n>: n times as many random levels and pictures, other ones than without it.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS // std::getenv
#endif
#include <bf/app/app_host.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <bf/reborn/memory.h>
#include <bf/reborn/settings.h>
#include <bf/reborn/virtual_memory.h>
#include <bf/runtime/context.h>
#include <bf/runtime/devices.h>
#include <bf/runtime/function.h>
#include <bf/runtime/hook.h>
#include <rex/image_info.h>

#include "platform/audio/sounds/tests/made_sound.h"
#include "platform/core/files/files.h"
#include "platform/core/memory/native/mapped_space.h"
#include "platform/core/sync/sync_core.h"
#include "platform/core/sync/sync_entries.h"
#include "platform/core/threads/threads_entries.h"
#include "platform/core/thread_name.h"
#include "platform/net/sockets/host_net.h"
#include "platform/net/sockets/socket_table.h"
#include "platform/net/sockets/sockets.h"
#include "../src/bind_apart.h"
#include "../src/bind_library_list.h"
#include "../src/bind_net.h"
#include "../src/bind_render_load.h"
#include "../src/online_backend.h"
#include "../src/reborn_audio.h"
#include "../src/waited_number.h"
#include "renderer/device/src/layout.h"
#include "renderer/sync/src/stood.h"
#include "bf/runtime/dispatch.h"

#if defined(__linux__)
#include <sys/resource.h>
#endif

extern const rex::PPCImageInfo PPCImageConfig;

#define BF_TEST_IMPORT(name) extern "C" void __imp__##name(PPCContext &ctx, std::uint8_t *base)
BF_TEST_IMPORT(KeQueryPerformanceFrequency);
BF_TEST_IMPORT(NtAllocateVirtualMemory);
BF_TEST_IMPORT(NtQueryFullAttributesFile);
BF_TEST_IMPORT(NtOpenFile);
BF_TEST_IMPORT(NtCreateFile);
BF_TEST_IMPORT(NtReadFile);
BF_TEST_IMPORT(NtWriteFile);
BF_TEST_IMPORT(NtClose);
BF_TEST_IMPORT(ExCreateThread);
BF_TEST_IMPORT(NtResumeThread);
BF_TEST_IMPORT(ObReferenceObjectByHandle);
BF_TEST_IMPORT(ObDereferenceObject);
BF_TEST_IMPORT(NtCreateEvent);
BF_TEST_IMPORT(NtSetEvent);
BF_TEST_IMPORT(NtWaitForSingleObjectEx);
BF_TEST_IMPORT(KeTlsAlloc);
BF_TEST_IMPORT(RtlInitializeCriticalSection);
BF_TEST_IMPORT(RtlEnterCriticalSection);
BF_TEST_IMPORT(RtlLeaveCriticalSection);
BF_TEST_IMPORT(NetDll_WSAStartup);
BF_TEST_IMPORT(NetDll_socket);
BF_TEST_IMPORT(NetDll_bind);
BF_TEST_IMPORT(NetDll_getsockname);
BF_TEST_IMPORT(NetDll_sendto);
BF_TEST_IMPORT(NetDll_recvfrom);
BF_TEST_IMPORT(NetDll_closesocket);
BF_TEST_IMPORT(NetDll_WSAGetLastError);
BF_TEST_IMPORT(NetDll_WSACreateEvent);
BF_TEST_IMPORT(NetDll_WSASetEvent);
BF_TEST_IMPORT(NetDll_WSACloseEvent);
BF_TEST_IMPORT(NetDll_XNetStartup);
BF_TEST_IMPORT(NetDll_XNetRandom);
BF_TEST_IMPORT(XamSessionCreateHandle);
BF_TEST_IMPORT(XamUserGetSigninState);
BF_TEST_IMPORT(XamUserGetXUID);
BF_TEST_IMPORT(XamNotifyCreateListener);
BF_TEST_IMPORT(XNotifyGetNext);
BF_TEST_IMPORT(XamUserCreateAchievementEnumerator);
BF_TEST_IMPORT(XamEnumerate);
BF_TEST_IMPORT(XamGetExecutionId);
BF_TEST_IMPORT(XamAlloc);
BF_TEST_IMPORT(XamFree);
BF_TEST_IMPORT(XMsgInProcessCall);
BF_TEST_IMPORT(XAudioGetSpeakerConfig);
BF_TEST_IMPORT(XMACreateContext);

REX_EXTERN(__imp__sub_82609000); // the game's job poll
REX_EXTERN(bf_job_poll);         // ours, port/reborn/src/job_poll.cpp
REX_EXTERN(sub_826061E0);        // the loop of one of the scheduler's threads, ours
REX_EXTERN(sub_826070B8);        // the scheduler's wake, ours
REX_EXTERN(sub_827D8FB8);        // the game's SetEvent
REX_EXTERN(__imp__sub_825DAF10); // the wait for the game's spin lock, the game's own
REX_EXTERN(sub_825DAF10);        // ours, port/reborn/src/spin_lock.cpp
REX_EXTERN(sub_825DB308);        // it gives the lock back, the game's with our word to a sleeper
REX_EXTERN(__imp__sub_825C3A80); // what a view sees: the game's walk over the instances
REX_EXTERN(sub_825C3A80);        // ours, port/reborn/src/visibility.cpp
REX_EXTERN(__imp__sub_825CBAF8); // the game's check of what the walks found
REX_EXTERN(sub_825CBAF8);        // ours
REX_EXTERN(__imp__sub_825E41B0); // the picture of what stands before the rest: the game's drawing of its triangles
REX_EXTERN(sub_825E41B0);        // ours, port/reborn/src/occluders.cpp
REX_EXTERN(__imp__sub_82180C58); // a filter of the game's mixer: the game's own
REX_EXTERN(sub_82180C58);        // ours, port/reborn/src/sound_filter.cpp
REX_EXTERN(__imp__sub_825B8ED0); // the loop over a list of draws
REX_EXTERN(__imp__sub_82597A70); // which states each kind of constant follows
REX_EXTERN(__imp__sub_826AA248); // a new item of the interface's drawings: the game's
REX_EXTERN(sub_826AA248);        // ours, port/reborn/src/interface_items.cpp
// EA's mixer: what it calls for a decoder of the game's sounds (ours, port/app/src/bind_sound.cpp), then its own
// functions that queue a chunk in one and ask it for samples.
REX_EXTERN(sub_821AFA10);
REX_EXTERN(sub_821AFC70);
REX_EXTERN(sub_821AFE98);
REX_EXTERN(sub_82183A28);
REX_EXTERN(sub_82183B58);

// Whether a level loads is asked of Reborn's code (port/reborn/src/resource_release.cpp), which is not linked here.
bool level_loads_at(std::uint8_t *) { return false; }

namespace
{

using bf::app::AppHost;
using bf::app::u32;
using bf::app::u8;
namespace files = bf::platform::files;

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const std::string &what)
{
    ++g_checks;
    if (!ok)
    {
        ++g_failed;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

// How many times as many random cases are wanted (BF_TEST_MORE).
int more_cases()
{
    const char *const more = std::getenv("BF_TEST_MORE");
    return more ? std::clamp(std::atoi(more), 1, 1000) : 1;
}

std::string hex(u32 value)
{
    char text[16];
    std::snprintf(text, sizeof(text), "%08X", value);
    return text;
}

// Guest memory for the arguments of the calls.
struct Scratch
{
    AppHost &host;
    u32 base = 0;
    u32 used = 0;

    explicit Scratch(AppHost &h) : host(h) { base = h.space().system_heap_alloc(0x4000, 0x10); }
    u32 take(u32 size)
    {
        const u32 at = base + used;
        used += (size + 15) & ~15u;
        host.space().zero(at, size);
        return at;
    }
    u32 word(u32 value = 0)
    {
        const u32 at = take(4);
        host.space().write_u32(at, value);
        return at;
    }
    u32 read(u32 at) { return host.space().read_u32(at); }
    // OBJECT_ATTRIBUTES {root, name, attributes} with an ANSI_STRING {length, size, buffer} for path.
    u32 attributes(const std::string &path)
    {
        const u32 text = take(static_cast<u32>(path.size()) + 1);
        std::memcpy(host.space().translate_virtual(text), path.data(), path.size());
        const u32 name = take(8);
        host.space().write_u8(name, static_cast<u8>(path.size() >> 8));
        host.space().write_u8(name + 1, static_cast<u8>(path.size()));
        host.space().write_u8(name + 2, static_cast<u8>((path.size() + 1) >> 8));
        host.space().write_u8(name + 3, static_cast<u8>(path.size() + 1));
        host.space().write_u32(name + 4, text);
        const u32 at = take(12);
        host.space().write_u32(at + 4, name);
        return at;
    }
};

PPCContext call_context(u32 pcr)
{
    PPCContext ctx{};
    ctx.r13.u64 = pcr;
    return ctx;
}

u32 query_attributes(AppHost &host, Scratch &s, u32 pcr, const std::string &path, u32 *attributes)
{
    PPCContext ctx = call_context(pcr);
    const u32 info = s.take(0x38);
    ctx.r3.u64 = s.attributes(path);
    ctx.r4.u64 = info;
    __imp__NtQueryFullAttributesFile(ctx, host.virtual_base());
    if (attributes)
        *attributes = s.read(info + 0x30);
    return ctx.r3.u32;
}

void test_mounts(AppHost &host, Scratch &s, u32 pcr)
{
    u32 attributes = 0;
    check(query_attributes(host, s, pcr, "game:\\default.xex", &attributes) == 0, "game:\\default.xex is there");
    check((attributes & 0x10) == 0, "default.xex is no folder: " + hex(attributes));
    check(query_attributes(host, s, pcr, "d:\\default.xex", nullptr) == 0, "d: is the game folder");
    check(query_attributes(host, s, pcr, "GAME:\\default.xex", nullptr) == 0, "the link in upper case");
    check(query_attributes(host, s, pcr, "\\Device\\Harddisk0\\Partition1\\default.xex", nullptr) == 0,
          "the game partition's device path");
    check(query_attributes(host, s, pcr, "game:\\no_such_file.bin", nullptr) == files::status::object_name_not_found,
          "a missing file");
    // cache: is not mounted, as in ReXGlue; update: only when Reborn gives an update folder (none here).
    check(query_attributes(host, s, pcr, "cache:\\x", nullptr) == files::status::object_path_not_found,
          "cache: is not mounted");
    check(query_attributes(host, s, pcr, "update:\\default.xexp", nullptr) == files::status::object_path_not_found,
          "no update folder, no update:");
    // The null device of the raw partitions, as ReXGlue's Runtime::SetupVfs registers it (task T-0175). Its
    // entries have NullEntry's attributes (0x80, normal) and no bytes.
    {
        PPCContext ctx = call_context(pcr);
        const u32 info = s.take(0x38);
        host.space().write_u32(info + 0x20, 0xAAAAAAAA);
        host.space().write_u32(info + 0x28, 0xAAAAAAAA);
        host.space().write_u32(info + 0x2C, 0xAAAAAAAA);
        ctx.r3.u64 = s.attributes("\\Device\\Harddisk0\\Cache0");
        ctx.r4.u64 = info;
        __imp__NtQueryFullAttributesFile(ctx, host.virtual_base());
        check(ctx.r3.u32 == 0, "full attributes of \\Device\\Harddisk0\\Cache0: " + hex(ctx.r3.u32));
        check(s.read(info + 0x30) == 0x80, "a null entry is a normal file: " + hex(s.read(info + 0x30)));
        check(s.read(info + 0x28) == 0 && s.read(info + 0x2C) == 0, "a null entry has no bytes");
    }
    check(query_attributes(host, s, pcr, "\\Device\\Harddisk0\\Cache1", nullptr) == 0, "Cache1 is there");
    check(query_attributes(host, s, pcr, "\\Device\\Harddisk0\\Cache2", nullptr) == files::status::object_name_not_found,
          "only the three names of ReXGlue's null device");
    check(query_attributes(host, s, pcr, "\\Device\\Harddisk0\\Partition1\\default.xex", nullptr) == 0,
          "the game partition still comes first");
    {
        // The spelling the game uses (0x8207277C): an open for reading and writing, a read of no bytes, a write.
        std::fprintf(stderr, "step: the null device\n");
        PPCContext ctx = call_context(pcr);
        const u32 handle_out = s.word(), status_block = s.take(8);
        ctx.r3.u64 = handle_out;
        ctx.r4.u64 = 0xC0000000; // GENERIC_READ | GENERIC_WRITE
        ctx.r5.u64 = s.attributes("\\Device\\Harddisk0\\partition0");
        ctx.r6.u64 = status_block;
        ctx.r7.u64 = 0x20; // FILE_SYNCHRONOUS_IO_NONALERT
        __imp__NtOpenFile(ctx, host.virtual_base());
        const u32 handle = s.read(handle_out);
        check(ctx.r3.u32 == 0, "NtOpenFile of \\Device\\Harddisk0\\partition0: " + hex(ctx.r3.u32));
        check(files::is_our_handle(handle), "the null entry's handle is the files group's: " + hex(handle));
        if (ctx.r3.u32 == 0)
        {
            const u32 buffer = s.take(16);
            host.space().write_u32(buffer, 0xAAAAAAAA);
            host.space().write_u32(status_block + 4, 0xAAAAAAAA);
            ctx = call_context(pcr);
            ctx.r3.u64 = handle;
            ctx.r7.u64 = status_block;
            ctx.r8.u64 = buffer;
            ctx.r9.u64 = 16;
            __imp__NtReadFile(ctx, host.virtual_base());
            check(ctx.r3.u32 == 0, "NtReadFile of the null entry: " + hex(ctx.r3.u32));
            check(s.read(status_block) == 0 && s.read(status_block + 4) == 0, "the read gives no bytes");
            check(s.read(buffer) == 0xAAAAAAAA, "the read leaves the buffer alone");
            host.space().write_u32(status_block + 4, 0xAAAAAAAA);
            ctx = call_context(pcr);
            ctx.r3.u64 = handle;
            ctx.r7.u64 = status_block;
            ctx.r8.u64 = buffer;
            ctx.r9.u64 = 16;
            __imp__NtWriteFile(ctx, host.virtual_base());
            check(ctx.r3.u32 == 0, "NtWriteFile of the null entry: " + hex(ctx.r3.u32));
            check(s.read(status_block) == 0 && s.read(status_block + 4) == 0, "the write takes the bytes, a count of 0");
            ctx = call_context(pcr);
            ctx.r3.u64 = handle;
            __imp__NtClose(ctx, host.virtual_base());
            check(ctx.r3.u32 == 0, "NtClose of the null entry: " + hex(ctx.r3.u32));
        }
    }

    // Open, read the first four bytes, close.
    std::fprintf(stderr, "step: open and read\n");
    PPCContext ctx = call_context(pcr);
    const u32 handle_out = s.word(), status_block = s.take(8);
    ctx.r3.u64 = handle_out;
    ctx.r4.u64 = 0x80000000; // GENERIC_READ
    ctx.r5.u64 = s.attributes("game:\\default.xex");
    ctx.r6.u64 = status_block;
    ctx.r7.u64 = 0x60; // open options: FILE_NON_DIRECTORY_FILE, FILE_SYNCHRONOUS_IO_NONALERT
    __imp__NtOpenFile(ctx, host.virtual_base());
    const u32 handle = s.read(handle_out);
    check(ctx.r3.u32 == 0, "NtOpenFile of game:\\default.xex: " + hex(ctx.r3.u32));
    check(files::is_our_handle(handle), "the file handle is the files group's: " + hex(handle));
    if (ctx.r3.u32 != 0)
        return;
    const u32 buffer = s.take(16), offset = s.take(8);
    ctx = call_context(pcr);
    ctx.r3.u64 = handle;
    ctx.r7.u64 = status_block;
    ctx.r8.u64 = buffer;
    ctx.r9.u64 = 4;
    ctx.r10.u64 = offset;
    __imp__NtReadFile(ctx, host.virtual_base());
    check(ctx.r3.u32 == 0, "NtReadFile: " + hex(ctx.r3.u32));
    check(std::memcmp(host.space().translate_virtual(buffer), "XEX2", 4) == 0, "the file starts with XEX2");
    check(s.read(status_block + 4) == 4, "the status block has 4 bytes read");
    ctx = call_context(pcr);
    ctx.r3.u64 = handle;
    __imp__NtClose(ctx, host.virtual_base());
    check(ctx.r3.u32 == 0, "NtClose of the file: " + hex(ctx.r3.u32));
    ctx = call_context(pcr);
    ctx.r3.u64 = handle;
    __imp__NtClose(ctx, host.virtual_base());
    check(ctx.r3.u32 == files::status::invalid_handle, "a second NtClose: " + hex(ctx.r3.u32));

    std::fprintf(stderr, "step: create\n");
    // The game folder is read only (ReXGlue's allow_game_relative_writes is off): a create there fails.
    ctx = call_context(pcr);
    ctx.r3.u64 = s.word();
    ctx.r4.u64 = 0x40000000; // GENERIC_WRITE
    ctx.r5.u64 = s.attributes("game:\\host_test_new.bin");
    ctx.r6.u64 = status_block;
    ctx.r10.u64 = 2; // FILE_CREATE
    // The ninth argument, create_options, is on the guest stack at r1 + 0x54 (here 0: no options).
    ctx.r1.u64 = s.take(0x100);
    __imp__NtCreateFile(ctx, host.virtual_base());
    check(ctx.r3.u32 == files::status::access_denied, "a new file in the game folder: " + hex(ctx.r3.u32));
    std::error_code error;
    check(!std::filesystem::exists(host.config().game_root / "host_test_new.bin", error), "nothing was written");
}

// The sockets group on the host: a datagram socket on loopback that sends to itself, the last error in the
// guest thread block, a Winsock event of the sync group, and the table Reborn's layer reads.
void test_sockets(AppHost &host, Scratch &s, u32 pcr)
{
    std::fprintf(stderr, "step: sockets\n");
    u8 *base = host.virtual_base();
    const u32 stack = s.take(0x200) + 0x200;
    // The NetDll socket calls take the caller (XNCALLER_TITLE, 1) first; the event calls do not.
    auto call = [&](void (*fn)(PPCContext &, std::uint8_t *), std::initializer_list<u32> args) {
        PPCContext ctx = call_context(pcr);
        ctx.r1.u64 = stack;
        std::uint64_t *regs[] = {&ctx.r3.u64, &ctx.r4.u64, &ctx.r5.u64, &ctx.r6.u64,
                                 &ctx.r7.u64, &ctx.r8.u64, &ctx.r9.u64, &ctx.r10.u64};
        int at = 0;
        for (u32 value : args)
            *regs[at++] = value;
        fn(ctx, base);
        return ctx.r3.u32;
    };
    const u32 wsadata = s.take(0x190);
    check(call(__imp__NetDll_WSAStartup, {1, 0x0202, wsadata}) == 0, "WSAStartup");
    check(s.read(wsadata) >> 16 == 0x0202, "WSAStartup writes the version: " + hex(s.read(wsadata)));

    const u32 sock = call(__imp__NetDll_socket, {1, 2, 2, 17});
    check(bf::net::sockets::SocketTable::in_block(sock), "socket: " + hex(sock));
    bf::net::sockets::SocketTable &table = bf::app::sockets_group().table();
    check(table.find(sock) != nullptr, "the table has the socket");

    // sockaddr_in {family 2, port 0, 127.0.0.1}, big endian.
    const u32 address = s.take(16);
    host.space().write_u32(address, 0x00020000);
    host.space().write_u32(address + 4, 0x7F000001);
    check(call(__imp__NetDll_bind, {1, sock, address, 16}) == 0, "bind to 127.0.0.1");
    const u32 name = s.take(16), name_size = s.word(16);
    check(call(__imp__NetDll_getsockname, {1, sock, name, name_size}) == 0, "getsockname");
    const u32 port = s.read(name) & 0xFFFF;
    check(port != 0 && s.read(name + 4) == 0, "the socket's name: port " + std::to_string(port) + ", no address");
    host.space().write_u32(name + 4, 0x7F000001);

    const u32 data = s.take(16), got = s.take(64), from = s.take(16), from_size = s.word(16);
    std::memcpy(host.space().translate_virtual(data), "host test", 9);
    check(call(__imp__NetDll_sendto, {1, sock, data, 9, 0, name, 16}) == 9, "sendto itself");
    const u32 received = call(__imp__NetDll_recvfrom, {1, sock, got, 64, 0, from, from_size});
    check(received == 9 && std::memcmp(host.space().translate_virtual(got), "host test", 9) == 0,
          "recvfrom: " + hex(received));
    check(s.read(from + 4) == 0x7F000001 && (s.read(from) & 0xFFFF) == port, "the sender is the socket itself");

    check(call(__imp__NetDll_closesocket, {1, sock}) == 0, "closesocket");
    check(call(__imp__NetDll_closesocket, {1, sock}) == 0xFFFFFFFF, "a second closesocket fails");
    check(call(__imp__NetDll_WSAGetLastError, {}) == 10038, "WSAGetLastError is WSAENOTSOCK through the thread block");
    check(table.find(sock) == nullptr, "the table has it no more");

    const u32 event = call(__imp__NetDll_WSACreateEvent, {});
    check(bf::platform::sync::is_our_handle(event), "WSACreateEvent gives an event of the sync group: " + hex(event));
    check(call(__imp__NetDll_WSASetEvent, {event}) == 1, "WSASetEvent");
    check(call(__imp__NetDll_WSACloseEvent, {event}) == 1, "WSACloseEvent");

    // The XNet group: its startup, ReXGlue's fixed random fill, and the fixed session handle.
    std::fprintf(stderr, "step: xnet\n");
    check(call(__imp__NetDll_XNetStartup, {1, 0}) == 0, "XNetStartup");
    const u32 random = s.take(8);
    call(__imp__NetDll_XNetRandom, {1, random, 8});
    check(s.read(random) == 0xBBBBBBBB && s.read(random + 4) == 0xBBBBBBBB, "XNetRandom fills with BB");
    const u32 session = s.word();
    check(call(__imp__XamSessionCreateHandle, {session}) == 0 && s.read(session) == 0xCAFEDEAD,
          "XamSessionCreateHandle: " + hex(s.read(session)));

    // The XAM users group: the profile, a listener of the sync group with the hub's startup notices.
    std::fprintf(stderr, "step: xam\n");
    check(call(__imp__XamUserGetSigninState, {0}) == 2, "XamUserGetSigninState: signed in to LIVE (Reborn's step)");
    const u32 xuid = s.take(8);
    check(call(__imp__XamUserGetXUID, {0, 1, xuid}) == 0 && s.read(xuid) != 0, "XamUserGetXUID: " + hex(s.read(xuid)));
    const u32 listener = call(__imp__XamNotifyCreateListener, {1, 1}); // the system area
    check(bf::platform::sync::is_our_handle(listener), "XamNotifyCreateListener: an event of the sync group: " +
                                                           hex(listener));
    const u32 id = s.word(), param = s.word();
    check(call(__imp__XNotifyGetNext, {listener, 0, id, param}) == 1 && s.read(id) != 0,
          "XNotifyGetNext gives a startup notice: " + hex(s.read(id)));
    check(call(__imp__NtClose, {listener}) == 0, "NtClose of the listener");

    // The achievement enumerator, at 0xF2800000 up; with no Reborn code it has no items. NtClose takes it.
    const u32 ach_size = s.word(), ach_handle = s.word();
    check(call(__imp__XamUserCreateAchievementEnumerator, {0x5841097E, 0, 0, 0, 0, 1, ach_size, ach_handle}) == 0 &&
              s.read(ach_handle) >= 0xF2800000 && s.read(ach_handle) <= 0xF2FFFFFC,
          "XamUserCreateAchievementEnumerator: " + hex(s.read(ach_handle)));
    const u32 items = s.word(), page = s.take(0x200);
    check(call(__imp__XamEnumerate, {s.read(ach_handle), 0, page, 0x200, items, 0}) == 0x12,
          "XamEnumerate of no achievements: no more files");
    check(call(__imp__NtClose, {s.read(ach_handle)}) == 0, "NtClose of the enumerator");

    // The XAM system group: the execution info from the guest copy of the header, and an allocation.
    const u32 info = s.word();
    check(call(__imp__XamGetExecutionId, {info}) == 0 && s.read(info) != 0 &&
              s.read(s.read(info) + 0xC) == 0x5841097E,
          "XamGetExecutionId: the title id in the execution info at " + hex(s.read(info)));
    const u32 block = s.word();
    check(call(__imp__XamAlloc, {0, 0x40, block}) == 0 && s.read(block) != 0, "XamAlloc: " + hex(s.read(block)));
    check(call(__imp__XamFree, {s.read(block)}) == 0, "XamFree");

    // The audio output group: the speaker configuration, written as ReXGlue writes it.
    const u32 speakers = s.word(0xFFFFFFFF);
    check(call(__imp__XAudioGetSpeakerConfig, {speakers}) == 0 && s.read(speakers) == 1,
          "XAudioGetSpeakerConfig with no device is the stereo answer: " + hex(s.read(speakers)));

    // There is no sound chip: its registers are nobody's (the game reads one at its start and never uses it), and it has
    // no context to give.
    u32 array = 1;
    check(!bf::runtime::DeviceBus::global_handler()->CheckLoad(0x7FEA0000 + 0x600 * 4, &array) && array == 0,
          "a register of the sound chip: " + hex(array));
    const u32 context = s.word();
    check(std::int32_t(call(__imp__XMACreateContext, {context})) < 0 && s.read(context) == 0,
          "XMACreateContext: " + hex(s.read(context)));
}

// A folder of Reborn's own on the title's files, and the count of the changes to guest memory.
void test_reborn_mounts(AppHost &host, Scratch &s, u32 pcr)
{
    std::fprintf(stderr, "step: Reborn's mounts\n");
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "bf_host_test_mount";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    std::ofstream(folder / "one.txt") << "one";
    check(host.mount_folder("\\Device\\HostTest", folder, false), "mount_folder");
    check(host.link_device("hosttest:", "\\Device\\HostTest"), "link_device");
    check(query_attributes(host, s, pcr, "hosttest:\\one.txt", nullptr) == 0, "a file through the link");
    check(query_attributes(host, s, pcr, "\\Device\\HostTest\\one.txt", nullptr) == 0, "and by its device");
    check(!host.mount_folder(bf::app::kGamePartition, folder, false), "the game's own device cannot be taken");
    check(!host.link_device("D:", "\\Device\\HostTest"), "nor its link");
    check(query_attributes(host, s, pcr, "d:\\default.xex", nullptr) == 0, "the game's files are still there");
    std::filesystem::remove_all(folder, error);

    std::fprintf(stderr, "step: the count of page changes\n");
    bf::platform::memory::Heap *heap = host.guest_space().lookup_heap(0x40000000);
    u32 block = 0;
    const u32 take = rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit;
    const u32 access = rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite;
    check(heap && heap->alloc(0x10000, 0x10000, take, access, false, &block) && block != 0, "a block of guest memory");
    if (!block)
        return;
    std::uint64_t before = rex::memory::HostPageChanges();
    host.space().write_u32(block, 1943);
    check(rex::memory::HostPageChanges() == before, "a write is no change");
    check(heap->protect(block, 0x10000, rex::memory::kMemoryProtectRead), "the block made read only");
    check(rex::memory::HostPageChanges() > before, "a change of the access counts");
    before = rex::memory::HostPageChanges();
    check(heap->release(block, nullptr), "the block given back");
    check(rex::memory::HostPageChanges() > before, "a release counts");
    before = rex::memory::HostPageChanges();
    rex::memory::NoteHostPageChange();
    check(rex::memory::HostPageChanges() == before + 1, "a change noted by its maker counts");
}

// The change to another backend while the game runs (Reborn 0.4.8.12), on a connection that nobody answers.
void test_backend_switch(AppHost &host, Scratch &s, u32 pcr)
{
    std::fprintf(stderr, "step: the change of the backend\n");
    using namespace std::chrono_literals;
    using bf::app::OnlineBackend;
    {
        OnlineBackend backend;
        const OnlineBackend::Clock::time_point now = OnlineBackend::Clock::now();
        bool asked = true;
        check(backend.ready() && !backend.switched_lately() && backend.sign_in_wait(nullptr) < 0, "no switch yet");
        backend.note_connect(1, OnlineBackend::kSignInPort);
        backend.note_connect(2, OnlineBackend::kTheaterPort);
        backend.note_connect(3, 80);
        check(backend.take_connections(&asked).empty() && !asked, "nothing to end before a switch");
        backend.switch_to("10.1.2.3");
        check(backend.switched_host() == 0x0A010203 && backend.host() == 0x0A010203, "the new address");
        check(!backend.ready() && backend.switched_lately(), "a switch just now");
        std::int64_t mark = 0, again = 0;
        const double waited = backend.sign_in_wait(&mark);
        check(waited >= 0 && waited < 5 && mark != 0, "the sign in is waited for");
        check(backend.take_connections(&asked) == std::vector<u32>{1, 2} && asked, "the two connections to end");
        check(backend.take_connections(&asked).empty() && !asked, "once for each switch");
        backend.note_connect(4, OnlineBackend::kTheaterPort, now + 10s);
        check(!backend.ready(now + 11s) && backend.ready(now + 13s), "ready two seconds after Theater");
        check(backend.sign_in_wait(&again, now + 11s) < 0 && again == mark, "no wait any more, the same switch");
        check(backend.switched_lately(now + 29s) && !backend.switched_lately(now + 31s),
              "20 seconds after the sign in");
        // The next custom match has its own backend at the same address, so the game signs in anew.
        check(backend.connected(), "the connection to Theater stands");
        backend.note_close(1);
        check(backend.connected(), "another connection's end is not Theater's");
        backend.sign_in_again("a test");
        check(backend.take_connections(&asked).size() == 1 && asked, "its connection ends for it");
        check(!backend.ready(now + 13s), "a connection made before the cut is no sign in");
        backend.note_close(4);
        check(!backend.connected(), "Theater's connection has ended");
        backend.note_connect(5, OnlineBackend::kTheaterPort, now + 20s);
        check(backend.connected() && !backend.ready(now + 21s) && backend.ready(now + 23s), "signed in anew");
        backend.switch_to("10.1.2.3");
        check(backend.take_connections(&asked).empty() && !asked, "the same backend is no switch");
    }
    const u32 local = htonl(0x7F000001), other = htonl(0x0A000001);
    check(ntohs(bf::app::moved_backend_port(30000, local, htons(18241))) == 30000, "the sign in port moved");
    check(ntohs(bf::app::moved_backend_port(30000, local, htons(18246))) == 30005, "Theater's port moved");
    check(ntohs(bf::app::moved_backend_port(30000, local, htons(18250))) == 30009, "the registry's port moved");
    check(ntohs(bf::app::moved_backend_port(30000, local, htons(3659))) == 3659, "any other port stays");
    check(ntohs(bf::app::moved_backend_port(30000, other, htons(18241))) == 18241, "another PC's port stays");
    check(ntohs(bf::app::moved_backend_port(0, local, htons(18241))) == 18241, "no move asked");

    // The game asks for a service's address: XOnlineGetServiceInfo, message 0x58007 of XLiveBase.
    const u32 info = s.take(0x80), stack = s.take(0x200) + 0x200;
    auto ask = [&] {
        PPCContext ctx = call_context(pcr);
        ctx.r1.u64 = stack;
        ctx.r3.u64 = 0xFC;
        ctx.r4.u64 = 0x58007;
        ctx.r5.u64 = 0x45410004;
        ctx.r6.u64 = info;
        __imp__XMsgInProcessCall(ctx, host.virtual_base());
        return ctx.r3.u32;
    };
    check(ask() == 0, "the service's address before a switch");
    const u32 first = s.read(info + 4);
    check(first != 0 && first != 0x0A090807, "it is the backend of the settings: " + hex(first));
    bf::app::online_backend().switch_to("10.9.8.7");
    check(ask() == 0 && s.read(info + 4) == 0x0A090807, "after a switch it is the new one: " + hex(s.read(info + 4)));
}

void test_imports(AppHost &host, Scratch &s, u32 pcr)
{
    PPCContext ctx = call_context(pcr);
    __imp__KeQueryPerformanceFrequency(ctx, host.virtual_base());
    check(ctx.r3.u32 == 50000000, "KeQueryPerformanceFrequency: " + hex(ctx.r3.u32));

    ctx = call_context(pcr);
    const u32 base_ptr = s.word(), size_ptr = s.word(0x10000);
    ctx.r3.u64 = base_ptr;
    ctx.r4.u64 = size_ptr;
    ctx.r5.u64 = 0x3000; // MEM_RESERVE | MEM_COMMIT
    ctx.r6.u64 = 4;      // PAGE_READWRITE
    __imp__NtAllocateVirtualMemory(ctx, host.virtual_base());
    check(ctx.r3.u32 == 0 && s.read(base_ptr) != 0, "NtAllocateVirtualMemory: " + hex(ctx.r3.u32) + " at " +
                                                        hex(s.read(base_ptr)));

    std::fprintf(stderr, "step: events\n");
    // An event of the sync group by handle, seen through the router.
    ctx = call_context(pcr);
    const u32 event_out = s.word();
    ctx.r3.u64 = event_out;
    ctx.r5.u64 = 0; // a manual reset event
    __imp__NtCreateEvent(ctx, host.virtual_base());
    const u32 event = s.read(event_out);
    check(ctx.r3.u32 == 0 && bf::platform::sync::is_our_handle(event), "NtCreateEvent: " + hex(event));
    bf::platform::threads::Found found;
    check(host.objects().find(event, &found) && found.type == bf::platform::threads::ObjectType::kEvent &&
              found.raw_type == 2,
          "the router finds the event");
    if (found.token)
        check(host.objects().first_handle(found) == event, "the event's first handle");
    host.objects().drop(found);
    const u32 timeout = s.take(8); // zero: do not wait
    ctx = call_context(pcr);
    ctx.r3.u64 = event;
    ctx.r6.u64 = timeout;
    __imp__NtWaitForSingleObjectEx(ctx, host.virtual_base());
    check(ctx.r3.u32 == 0x102, "the event is not set yet: " + hex(ctx.r3.u32));
    host.set_event(event); // as the online services set one
    ctx = call_context(pcr);
    ctx.r3.u64 = event;
    ctx.r6.u64 = timeout;
    __imp__NtWaitForSingleObjectEx(ctx, host.virtual_base());
    check(ctx.r3.u32 == 0, "the host set it: " + hex(ctx.r3.u32));
    ctx = call_context(pcr);
    ctx.r3.u64 = event;
    __imp__NtClose(ctx, host.virtual_base());
    check(ctx.r3.u32 == 0, "NtClose of the event: " + hex(ctx.r3.u32));

    std::fprintf(stderr, "step: critical section\n");
    // A critical section and a TLS slot on the main thread's processor control region.
    const u32 cs = s.take(28);
    ctx = call_context(pcr);
    ctx.r3.u64 = cs;
    __imp__RtlInitializeCriticalSection(ctx, host.virtual_base());
    ctx.r3.u64 = cs;
    __imp__RtlEnterCriticalSection(ctx, host.virtual_base());
    check(s.read(cs + 0x18) != 0, "the critical section has an owner");
    ctx.r3.u64 = cs;
    __imp__RtlLeaveCriticalSection(ctx, host.virtual_base());
    check(s.read(cs + 0x18) == 0, "and none after the leave");
    ctx = call_context(pcr);
    __imp__KeTlsAlloc(ctx, host.virtual_base());
    check(ctx.r3.u32 != 0xFFFFFFFF, "KeTlsAlloc: " + hex(ctx.r3.u32));

    // Each bound import is registered by name, for Reborn's own definitions.
    for (const char *name : {"__imp__NtCreateFile", "__imp__NtClose", "__imp__ExCreateThread", "__imp__KeSetEvent",
                             "__imp__NtAllocateVirtualMemory", "__imp__KeQuerySystemTime", "__imp__NtCreateTimer"})
        check(bf::runtime::find_named_function(name) != nullptr, std::string("registered: ") + name);
    std::vector<std::string> missing;
    check(bf::app::check_named_imports(&missing), "every name Reborn looks up has an answer");
}

long long elapsed_us(std::chrono::steady_clock::time_point since)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - since).count();
}

// A thread the game referenced goes with its last reference: the game made a batch of them at every level load, and
// they all stayed (22 Dec 2026), because two lookups of one object did not say that it is the same one.
void test_thread_references(AppHost &host, Scratch &s, u32 pcr)
{
    std::fprintf(stderr, "step: thread references\n");
    bf::platform::threads::Runtime &objects = host.objects();
    PPCContext ctx = call_context(pcr);
    const u32 handle_out = s.word(), id_out = s.word(), object_out = s.word();
    ctx.r3.u64 = handle_out;
    ctx.r4.u64 = 0x10000; // the stack
    ctx.r5.u64 = id_out;
    ctx.r6.u64 = 0;
    ctx.r7.u64 = 0x1000; // no function is there, so the thread ends as soon as it runs
    ctx.r8.u64 = 0;
    ctx.r9.u64 = 1; // suspended
    __imp__ExCreateThread(ctx, host.virtual_base());
    const u32 handle = s.read(handle_out);
    check(ctx.r3.u32 == 0 && handle >= 0xF8000004, "ExCreateThread: " + hex(ctx.r3.u32) + ", handle " + hex(handle));

    ctx = call_context(pcr);
    ctx.r3.u64 = handle;
    ctx.r4.u64 = 0;
    ctx.r5.u64 = object_out;
    __imp__ObReferenceObjectByHandle(ctx, host.virtual_base());
    const u32 object = s.read(object_out);
    check(ctx.r3.u32 == 0 && object != 0, "ObReferenceObjectByHandle: " + hex(ctx.r3.u32));

    bf::platform::threads::Found by_handle, by_guest;
    check(objects.find(handle, &by_handle) && objects.find_by_guest(object, &by_guest), "both ways find the thread");
    check(by_handle.token == by_guest.token, "both ways give the same object");
    objects.drop(by_handle);
    objects.drop(by_guest);

    const auto call = [&](void (*import)(PPCContext &, std::uint8_t *), u32 argument) {
        PPCContext one = call_context(pcr);
        one.r3.u64 = argument;
        import(one, host.virtual_base());
        return one.r3.u32;
    };
    check(call(&__imp__NtClose, handle) == 0, "NtClose of the thread");
    const bool held = objects.find_by_guest(object, &by_guest);
    check(held, "the reference holds the thread");
    if (held)
        objects.drop(by_guest);
    call(&__imp__NtResumeThread, handle);
    call(&__imp__ObDereferenceObject, object);
    bool gone = false;
    for (int i = 0; i < 500 && !gone; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        gone = !objects.find_by_guest(object, &by_guest);
        if (!gone)
            objects.drop(by_guest);
    }
    check(gone, "the thread goes with its last reference");
}

// SDK 0.12's runtime.job_wait_floor_ms: a job thread's short waits are lengthened, no other thread's.
void test_job_wait_floor(AppHost &host)
{
    std::fprintf(stderr, "step: job wait floor\n");
    namespace start = bf::loader::start;
    constexpr bf::platform::sync::i64 kMillisecond = -10000; // relative
    const auto ask = bf::platform::sync::hooks().timeout_ms;
    const auto on_thread = [&](const char *name, bf::platform::sync::i64 ticks) {
        u32 last = 0;
        start::Thread::Params params;
        params.stack_size = 64 * 1024;
        params.guest = false;
        params.host_fn = [&] {
            for (int i = 0; i < 64; ++i)
                last = ask(ticks);
            return 0;
        };
        auto *thread = new start::Thread(host.kernel(), std::move(params));
        thread->set_name(name);
        const bool made = thread->create() == 0;
        if (made)
            thread->wait();
        thread->release_handle();
        thread->release();
        return made ? last : ~0u;
    };
    check(ask(kMillisecond) == 1, "job wait floor: a host thread's wait is as asked");
    check(on_thread("Render", kMillisecond) == 1, "job wait floor: another guest thread's wait is as asked");
    check(on_thread("JobManager1", kMillisecond) == 5, "job wait floor: a job thread's wait of 1 ms becomes 5 ms");
    check(on_thread("JobManager1", 40 * kMillisecond) == 40, "job wait floor: a longer wait is as asked");
    check(on_thread("JobManager1", 0) == 0, "job wait floor: a wait of 0 stays 0");
    rex::cvar::SetFlagByName("job_wait_floor_ms", "0");
    check(on_thread("JobManager1", kMillisecond) == 1, "job wait floor: 0 is as the game asks");
    rex::cvar::SetFlagByName("job_wait_floor_ms", "5");
}

// What the line of a long frame says of the game's threads and of the PC (bind_render_load.h, renderer/sync/src/stood.h).
void test_long_frame_line()
{
    std::fprintf(stderr, "step: what a long frame waited for\n");
    using namespace std::chrono_literals;
    namespace app = bf::app::render;
    namespace sync = bf::platform::sync;
    using bf::sync::StoodFor;
    constexpr u32 kEvents = u32(StoodFor::kObject), kSections = u32(StoodFor::kSection), kFiles = u32(StoodFor::kFile);
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto ms_since = [&](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(now() - from).count();
    };
    const auto spin = [&](std::chrono::milliseconds time) {
        for (const auto until = now() + time; now() < until;)
        {
        }
    };
    app::game_threads(); // its clock begins
    spin(60ms);

    sync::Dispatcher dispatcher;
    sync::Object *const event = dispatcher.lookup_handle(dispatcher.create_event(false, false, ""));
    sync::Object *const never = dispatcher.lookup_handle(dispatcher.create_event(false, false, ""));
    const auto wait = [&](sync::Object *what, u32 time) {
        thread_local sync::HostParker parker;
        return dispatcher.wait(1, &parker, &what, 1, false, time, false);
    };

    // One that swaps and one that works, on threads of their own, so that no other test's waits are timed.
    std::atomic<int> step{0};
    std::atomic<u32> other{app::kGameThreads}; // which of them the worker is
    const auto reach = [&](int number) {
        while (step.load() < number)
            std::this_thread::sleep_for(1ms);
    };
    std::thread worker([&] {
        bf::name_this_thread("LongFrameTest (F8000123)");
        check(wait(never, 3) == sync::kStatusTimeout && !bf::sync::t_standing, "long frame: a thread that was not added is not timed");
        app::add_game_thread("LongFrameTest (F8000123)");
        other = app::game_thread_number();
        reach(1);
        spin(40ms);
        dispatcher.event_set(event);
        {
            const bf::sync::StandsFor file{StoodFor::kFile};
            step = 2;
            reach(3); // it stands while it is asked for
        }
        reach(4);
    });
    std::thread swaps([&] {
        app::add_game_thread("LongFrameSwaps (F8000124)");
        const u32 mine = app::game_thread_number();
        while (other == app::kGameThreads)
            std::this_thread::sleep_for(1ms);
        app::game_threads();
        const auto from = now();
        step = 1;
        check(wait(event, sync::kForever) == sync::kStatusSuccess, "long frame: the event ends the wait");
        const double waited = ms_since(from);
        check(wait(event, 10) == sync::kStatusTimeout, "long frame: a wait whose time is up");
        {
            const bf::sync::StandsFor section{StoodFor::kSection};
            wait(never, 3); // one inside another is not counted twice
        }
        reach(2);
        std::this_thread::sleep_for(10ms);
        const app::GameThreads threads = app::game_threads();
        const double whole = ms_since(from);
        const app::GameThread &one = threads[mine], &work = threads[other];
        check(mine < app::kGameThreads && mine != other && one.known && work.known, "long frame: both threads are known");
        check(one.longest > 20.0 && one.longest <= waited + 1.0 && one.longest_for == kEvents, "long frame: the longest wait is the event's");
        check(one.stood[kEvents] + one.late > one.longest + 5.0 && one.stood[kSections] > 1.0 && one.stood[kEvents] + one.stood[kSections] <= whole + 1.0,
              "long frame: the waits add up, each under its own name, none twice");
        check(app::name_of_thread(one.by) == "LongFrameTest", "long frame: who ended it: " + app::name_of_thread(one.by));
        check(one.late >= 0.0 && one.late <= one.longest, "long frame: how long it took to run again");
        check(work.ran > 5.0 && work.ran <= whole + 1.0, "long frame: how long the other thread ran");
        check(work.stood[kFiles] >= 9.0 && work.longest == 0.0, "long frame: a wait that goes on counts up to now");
        const std::string text = app::game_threads_text(threads, whole, mine, whole);
        check(text.find("LongFrameSwaps, which swaps, ran ") == 0 && text.find("ended by LongFrameTest") != std::string::npos &&
                  text.find("; LongFrameTest ran ") != std::string::npos && text.find("JobManager") == std::string::npos && text.find(" for files") != std::string::npos,
              "long frame: its text: " + text);
        std::fprintf(stderr, "  %s\n", text.c_str());
        step = 3;
        std::this_thread::sleep_for(20ms);
        const app::GameThreads next = app::game_threads();
        check(next[other].longest >= 9.0 && next[other].stood[kFiles] < 20.0 + ms_since(from) - whole && next[mine].longest == 0.0,
              "long frame: the next frame has only what is new");
        dispatcher.event_set(event);
        wait(event, sync::kForever);
        check(app::game_threads()[mine].stood[kEvents] == 0.0, "long frame: an event that is set already is no wait");
        step = 4;
    });
    swaps.join();
    worker.join();

    app::note_load();
    spin(120ms);
    const app::Load load = app::load_since(100.0);
    check(load.ms >= 100.0 && load.processors >= 1, "long frame: how busy the PC was");
    check(load.ours > 0.0 && load.ours <= load.busy && load.busy <= 1.0, "long frame: " + app::load_text(load));
    check(app::load_since(3'600'000.0).ms == 0.0 && app::load_text({}).empty(), "long frame: without an older note nothing is said");
    const auto cost_of = [&](auto what) {
        const auto at = now();
        for (int i = 0; i < 2000; ++i)
            what();
        return ms_since(at) * 1e3 / 2000.0;
    };
    std::fprintf(stderr, "  %s; the game's threads take %.2f us, a look at the PC %.2f\n", app::load_text(load).c_str(),
                 cost_of([] { app::game_threads(); }), cost_of([] { app::load_since(1.0); }));
}

// Our job poll against the game's own, on pools of random slots: the same answer, the same slot taken, the same memory
// after it. A job here adds one to a word with a function of the game, and marks its end with the list that a job has.
void test_job_poll(AppHost &host, u32 pcr)
{
    std::fprintf(stderr, "step: job poll\n");
    constexpr u32 kSlots = 70, kJob = 656, kPool = 0xD000, kStack = 0x4000;
    constexpr u32 kAddOne = 0x82606B28; // adds one to the word at r3 unless it is 0
    auto &space = host.space();
    const u32 scheduler = space.system_heap_alloc(kPool + kStack, 0x10);
    const u32 table = scheduler + 0x700, keep_slots = scheduler + 0x780, ran = scheduler + 0x800,
              ended = scheduler + 0xA00, words = scheduler + 0xC00, jobs = scheduler + 0x1000;
    u8 *memory = space.translate_virtual(scheduler);
    std::mt19937_64 random(1943);

    // What a poll leaves: its answer, then the pool without the job's thread and times, which differ from run to run.
    const auto poll = [&](PPCFunc *function, const std::vector<u8> &before, u32 flags) {
        std::memcpy(memory, before.data(), before.size());
        PPCContext ctx = call_context(pcr);
        ctx.r1.u64 = scheduler + kPool + kStack - 0x100;
        ctx.lr = 0x82609300;
        ctx.r3.u64 = scheduler;
        ctx.r4.u64 = flags;
        function(ctx, host.virtual_base());
        std::vector<u8> after(memory, memory + kPool);
        for (u32 slot = 0; slot < kSlots; ++slot)
            std::memset(after.data() + (jobs - scheduler) + slot * kJob + 56, 0, 24);
        after.push_back(ctx.r3.u8);
        after.push_back(ctx.r1.u32 == scheduler + kPool + kStack - 0x100 && ctx.lr == 0x82609300);
        return after;
    };

    int taken = 0, not_taken = 0, different = 0, not_kept = 0;
    for (int round = 0; round < 4000; ++round)
    {
        const u32 count = u32(random() % (kSlots + 1));
        std::memset(memory, 0, kPool);
        space.write_u32(scheduler, table);
        space.write_u32(scheduler + 4, jobs);
        space.write_u32(scheduler + 8, words);
        space.write_u32(scheduler + 16, count);
        space.write_u32(scheduler + 1588, keep_slots);
        space.write_u32(table + 32, kAddOne); // the note to the scheduler: its first word grows by one
        space.write_u8(keep_slots, u8(random() & 1));
        const u32 ready = u32(random() % 11); // of ten slots so many are ready, from none to all
        for (u32 slot = 0; slot < kSlots; ++slot)
        {
            // Free, claimed, finished or ready. Its order is often another slot's too, then the first of them is taken.
            const std::uint64_t states[] = {7, 1, 3};
            const std::uint64_t state = random() % 10 < ready ? 0 : states[random() % 3];
            const std::uint64_t word =
                state == 7 ? ~std::uint64_t(0) : state << 61 | (random() | random()) % 256 << 53 | random() % 12;
            space.write_u32(words + slot * 8, u32(word >> 32));
            space.write_u32(words + slot * 8 + 4, u32(word));
            const u32 job = jobs + slot * kJob;
            space.write_u8(job + 41, u8(random() & 1)); // of a group
            space.write_u32(job + 44, random() % 4 ? kAddOne : 0);
            space.write_u32(job + 56, ran + slot * 4);
            space.write_u32(ran + slot * 4, 1);
            space.write_u32(job + 352, 1); // at its end: this value to that address
            space.write_u32(job + 356, slot + 1);
            space.write_u32(job + 360, ended + slot * 4);
            space.write_u32(job + 612, 1);
            space.write_u32(job + 624, 3); // the group's lock, and its semaphore without a waiting thread
            space.write_u8(job + 640, 1);
        }
        const std::vector<u8> before(memory, memory + kPool);
        // The flags are the low byte. What stands above it must not matter.
        const u32 flags = (round % 5 ? u32(random() & 0xFF) : 0xFF) | u32(random()) << 8;
        const std::vector<u8> theirs = poll(__imp__sub_82609000, before, flags);
        const std::vector<u8> ours = poll(bf_job_poll, before, flags);
        different += theirs != ours;
        not_kept += !theirs.back() || !ours.back();
        ++(theirs[kPool] ? taken : not_taken);
    }
    check(different == 0, "job poll: ours leaves what the game's leaves, " + std::to_string(different) + " of 4000 differ");
    check(not_kept == 0, "job poll: the stack pointer and the return address come back");
    check(taken > 1000 && not_taken > 200,
          "job poll: " + std::to_string(taken) + " pools gave a job, " + std::to_string(not_taken) + " none");
}

// The wait for the game's spin lock (port/reborn/src/spin_lock.cpp) beside the game's own: one thread holds it at a time, whichever
// way it came in, a long wait leaves the processor to others, and who sleeps is woken when the lock is free.
void test_spin_lock(AppHost &host, u32 pcr)
{
    std::fprintf(stderr, "step: spin lock\n");
    using Clock = std::chrono::steady_clock;
    auto &space = host.space();
    const u32 lock = space.system_heap_alloc(0x40, 0x10);
    space.zero(lock, 0x40);
    auto &word = *reinterpret_cast<std::atomic<u32> *>(space.translate_virtual(lock));
    const auto call = [&](PPCFunc *function) {
        PPCContext ctx = call_context(pcr);
        ctx.r3.u64 = lock;
        function(ctx, host.virtual_base());
    };
    std::atomic<int> wrong{0};
    std::vector<std::thread> threads;
    const auto run = [&](int count, const std::function<void(int)> &one) {
        for (int i = 0; i < count; ++i)
            threads.emplace_back(one, i);
        for (std::thread &thread : threads)
            thread.join();
        threads.clear();
    };
    constexpr int kThreads = 4, kTimes = 30000;
    int plain = 0;
    run(kThreads, [&](int i) {
        for (int n = 0; n < kTimes; ++n)
        {
            call((n + i) % 5 ? sub_825DAF10 : __imp__sub_825DAF10);
            wrong += word.load(std::memory_order_relaxed) != 0x01000000;
            ++plain;
            call(sub_825DB308);
        }
    });
    check(plain == kThreads * kTimes && wrong == 0, "spin lock: one thread holds it at a time");

    // Held for 60 ms, by turns until each of three others had it: how much of a processor do they need, and how long is it
    // free before the first of them has it?
    const auto ran_ms = [] {
#if defined(_WIN32)
        FILETIME a{}, b{}, kernel{}, user{};
        GetThreadTimes(GetCurrentThread(), &a, &b, &kernel, &user);
        const auto ticks = [](const FILETIME &of) { return double(std::uint64_t(of.dwHighDateTime) << 32 | of.dwLowDateTime); };
        return (ticks(kernel) + ticks(user)) / 1e4;
#else
        timespec now{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
        return double(now.tv_sec) * 1e3 + double(now.tv_nsec) / 1e6;
#endif
    };
    constexpr int kRounds = 9;
    std::atomic<int> through{0};
    std::atomic<double> cost{0.0};
    std::atomic<Clock::rep> freed{0};
    std::vector<double> late;
    for (int round = 0; round < kRounds; ++round)
    {
        call(sub_825DAF10);
        std::atomic<int> waiting{0}, first{0};
        double us = 0.0;
        std::thread holder([&] {
            while (waiting < 3)
                std::this_thread::yield();
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            freed = Clock::now().time_since_epoch().count();
            call(sub_825DB308);
        });
        run(3, [&](int) {
            const double before = ran_ms();
            ++waiting;
            call(sub_825DAF10);
            if (first++ == 0)
                us = std::chrono::duration<double, std::micro>(Clock::now().time_since_epoch() - Clock::duration(freed.load())).count();
            call(sub_825DB308);
            cost += ran_ms() - before;
            ++through;
        });
        holder.join();
        late.push_back(us);
    }
    std::sort(late.begin(), late.end());
    std::fprintf(stderr, "  three threads that wait %d ms for the game's lock run %.1f ms of it together; free for %.0f us before one has it (%.0f to %.0f)\n",
                 60 * kRounds, cost.load(), late[kRounds / 2], late.front(), late.back());
    check(through == 3 * kRounds && cost < 60.0 * kRounds / 2, "spin lock: who waits long leaves the processor to others");
}

// The scheduler's threads with our wake and sleep (port/reborn/src/job_poll.cpp). Two threads post jobs in random groups:
// for one of the job threads, for two of them or for all, one wake each or one for the group, some of them made ready by
// the end of another job. A job thread sleeps for a minute here when nobody wakes it, so a missed wake shows.
void test_job_threads(AppHost &host, u32 pcr)
{
    std::fprintf(stderr, "step: job threads\n");
    namespace start = bf::loader::start;
    constexpr u32 kPosters = 2, kSlots = 72, kJob = 656, kThreads = 6, kStack = 0x4000, kPool = 0xE000;
    constexpr u32 kAddOne = 0x82606B28;       // adds one to the word at r3 unless it is 0
    constexpr u32 kSchedulerTable = 0x82040698; // the game's functions of its scheduler
    constexpr u32 kHandlesLock = 0x82CCB0C0;  // of the list of thread handles, which a job's run asks for its own
    constexpr int kRounds = 15000;
    using Clock = std::chrono::steady_clock;
    auto &space = host.space();
    const u32 scheduler = space.system_heap_alloc(kPool + kPosters * kStack, 0x10);
    const u32 stacks = scheduler + kPool, keep_slots = scheduler + 0x780, ran = scheduler + 0x800,
              words = scheduler + 0xC00, jobs = scheduler + 0x1000;
    space.zero(scheduler, kPool);
    PPCContext start_of_game = call_context(pcr); // what the game's own start does
    start_of_game.r3.u64 = kHandlesLock;
    __imp__RtlInitializeCriticalSection(start_of_game, host.virtual_base());
    space.write_u32(scheduler, kSchedulerTable);
    space.write_u32(scheduler + 4, jobs);
    space.write_u32(scheduler + 8, words);
    space.write_u32(scheduler + 16, kSlots);
    space.write_u32(scheduler + 1588, keep_slots);
    space.write_u32(scheduler + 1592, 60000);
    const auto word = [&](u32 slot) {
        return std::atomic_ref(*reinterpret_cast<std::uint64_t *>(space.translate_virtual(words + slot * 8)));
    };
    for (u32 slot = 0; slot < kSlots; ++slot)
    {
        word(slot) = ~std::uint64_t(0);
        space.write_u32(ran + slot * 4, 1);
    }

    const auto make_event = [&](u32 to) {
        PPCContext ctx = call_context(pcr);
        ctx.r3.u64 = to;
        ctx.r5.u64 = 1; // one wait takes it back
        __imp__NtCreateEvent(ctx, host.virtual_base());
    };
    std::atomic<int> kept{0};
    std::vector<start::Thread *> threads;
    for (u32 i = 0; i < kThreads; ++i)
    {
        const u32 at = scheduler + 32 + 48 * i;
        make_event(at + 44);
        space.write_u32(at + 4, scheduler);
        space.write_u8(at + 8, 1);
        space.write_u32(at + 32, i == 5 ? 32 | 193 : 1u << i);
        start::Thread::Params params;
        params.stack_size = 256 * 1024;
        params.guest = false;
        params.host_fn = [&, at] {
            PPCContext own = *start::Thread::current()->context(); // its own stack and thread block
            const u32 stack = own.r1.u32;
            own.lr = 0x827BB030;
            own.r3.u64 = at;
            sub_826061E0(own, host.virtual_base());
            kept += own.r1.u32 == stack && own.lr == 0x827BB030 && own.r3.u32 == 0;
            return 0;
        };
        threads.push_back(new start::Thread(host.kernel(), std::move(params)));
        threads.back()->set_name("JobManager" + std::to_string(i + 1));
        check(threads.back()->create() == 0, "job threads: a thread starts");
    }

    std::array<u32, kSlots> expected;
    expected.fill(1);
    std::array<long long, kPosters> slowest{};
    std::atomic<int> late{0};
    const auto poster = [&](u32 who) {
        std::mt19937_64 random(24 + who);
        PPCContext ctx = call_context(pcr);
        const u32 stack = stacks + (who + 1) * kStack - 0x100;
        const auto wake = [&] {
            ctx.r1.u64 = stack;
            ctx.r3.u64 = scheduler;
            sub_826070B8(ctx, host.virtual_base());
        };
        std::array<u32, kSlots / kPosters> mine;
        for (u32 i = 0; i < mine.size(); ++i)
            mine[i] = who + i * kPosters;
        std::uint64_t order = who;
        for (int round = 0; round < kRounds && late.load() == 0; ++round)
        {
            const u32 count = 1 + u32(random() % 8);
            for (u32 i = 0; i < count; ++i)
                std::swap(mine[i], mine[i + random() % (mine.size() - i)]);
            std::uint64_t ready[8];
            bool by_the_one_before[8] = {};
            for (u32 i = 0; i < count; ++i)
            {
                const std::uint64_t kind = random() % 10;
                const u32 may = kind < 4 ? 0xFF : kind < 8 ? 1u << random() % 6 : 1u << random() % 6 | 1u << random() % 6;
                ready[i] = std::uint64_t(~may & 0xFF) << 53 | (order += kPosters);
                by_the_one_before[i] = i > 0 && random() % 3 == 0;
                word(mine[i]) = __builtin_bswap64(ready[i] | std::uint64_t(2) << 61); // being made
                ++expected[mine[i]];
            }
            for (u32 i = 0; i < count; ++i)
            {
                const u32 job = jobs + mine[i] * kJob;
                const bool frees_the_next = i + 1 < count && by_the_one_before[i + 1];
                space.write_u32(job + 44, kAddOne);
                space.write_u32(job + 56, ran + mine[i] * 4);
                space.write_u32(job + 352, 1); // at its end: the upper half of the next one's word
                space.write_u32(job + 356, frees_the_next ? u32(ready[i + 1] >> 32) : 0);
                space.write_u32(job + 360, frees_the_next ? words + mine[i + 1] * 8 : 0);
                space.write_u32(job + 612, frees_the_next ? 1 : 0);
            }
            // Between the rounds: nothing, a moment, or long enough for all of them to fall asleep.
            const std::uint64_t pause = random() % 16;
            if (pause == 0)
                std::this_thread::sleep_for(std::chrono::microseconds(300));
            else
                for (std::uint64_t i = random() % (pause * 200); i != 0; --i)
                    std::atomic_signal_fence(std::memory_order_seq_cst);
            const auto begun = Clock::now();
            const bool one_wake = random() & 1;
            for (u32 i = 0; i < count; ++i)
            {
                if (by_the_one_before[i])
                    continue;
                space.write_u32(words + mine[i] * 8, u32(ready[i] >> 32));
                if (!one_wake)
                    wake();
            }
            if (one_wake)
                wake();
            for (u32 i = 0; i < count; ++i)
            {
                while (word(mine[i]).load() != ~std::uint64_t(0) && late.load() == 0)
                {
                    std::this_thread::yield();
                    if (Clock::now() - begun > std::chrono::seconds(20))
                        ++late;
                }
            }
            slowest[who] = std::max(slowest[who], static_cast<long long>(elapsed_us(begun)));
        }
    };
    const auto begun = Clock::now();
    std::thread second([&] { poster(1); });
    poster(0);
    second.join();
    const long long took = elapsed_us(begun) / 1000;

    PPCContext ctx = call_context(pcr);
    const auto call = [&](PPCFunc *function, u32 r3, u32 r4) {
        ctx.r1.u64 = stacks + kStack - 0x100;
        ctx.r3.u64 = r3;
        ctx.r4.u64 = r4;
        function(ctx, host.virtual_base());
    };
    // A full PC can leave a woken thread without a processor. Here the wake of the first one goes to an event that nobody
    // waits for: another one must do the job, for a thread that looks again and again and may not run it itself.
    const u32 nobodys = scheduler + 0x790, first = scheduler + 32;
    make_event(nobodys);
    const u32 its_own = space.read_u32(first + 44);
    std::vector<long long> rescued;
    for (int round = 0; round < 100 && late.load() == 0; ++round)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(2)); // all of them sleep
        space.write_u32(first + 44, space.read_u32(nobodys));
        space.write_u32(jobs + 56, ran); // a run writes its thread and its times over what it was given
        space.write_u32(jobs + 612, 0);
        ++expected[0];
        const auto begin = Clock::now();
        space.write_u32(words, 0); // free until now. The lower half of the word is its order
        call(sub_826070B8, scheduler, 0);
        while (word(0).load() != ~std::uint64_t(0) && late.load() == 0)
        {
            call(bf_job_poll, scheduler, 0);
            late += Clock::now() - begin > std::chrono::seconds(20);
        }
        rescued.push_back(elapsed_us(begin));
        space.write_u32(first + 44, its_own);
        call(sub_827D8FB8, its_own, 0);
        call(sub_827D8FB8, space.read_u32(nobodys), 0); // if it was still on its way to its sleep
    }
    std::sort(rescued.begin(), rescued.end());

    for (u32 i = 0; i < kThreads; ++i)
    {
        const u32 at = scheduler + 32 + 48 * i;
        space.write_u8(at + 9, 1); // its end is wanted
        call(sub_827D8FB8, space.read_u32(at + 44), 0);
    }
    for (start::Thread *thread : threads)
    {
        thread->wait();
        thread->release_handle();
        thread->release();
    }
    int wrong = 0;
    u32 all = 0;
    for (u32 slot = 0; slot < kSlots; ++slot)
    {
        wrong += space.read_u32(ran + slot * 4) != expected[slot];
        all += expected[slot] - 1;
    }
    std::string left;
    for (u32 slot = 0; slot < kSlots; ++slot)
        if (word(slot).load() != ~std::uint64_t(0))
            left += " " + std::to_string(slot) + ":" + hex(space.read_u32(words + slot * 8));
    check(late.load() == 0 && left.empty(), "job threads: no job waits for a thread's time limit," + left);
    check(wrong == 0, "job threads: every job ran once, but for those of " + std::to_string(wrong) + " slots");
    check(kept.load() == int(kThreads), "job threads: each ends when it is asked to, its registers as they were");
    std::printf("job threads: %u jobs in %d rounds took %lld ms, the slowest round %lld us. A job whose thread does not come "
                "is done after %lld us, at most %lld\n",
                all, kRounds * int(kPosters), took, std::max(slowest[0], slowest[1]), rescued[rescued.size() / 2],
                rescued.back());
}

// The search for what the views of a frame see, ours (port/reborn/src/visibility.cpp) against the game's own: random
// levels of boxes with the tree over them, cameras among them, a depth picture and a height field, and every third level
// with random bits in its boxes and spheres. The same bits, the same list and the same counts have to come out.
namespace visibility
{

struct Vector
{
    float x, y, z;

    Vector operator+(Vector b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vector operator-(Vector b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vector operator*(float by) const { return {x * by, y * by, z * by}; }
    float dot(Vector b) const { return x * b.x + y * b.y + z * b.z; }
    float length() const { return std::sqrt(dot(*this)); }
    Vector unit() const { return *this * (1.0f / length()); }
};

struct Camera
{
    Vector eye, right, up, forward;
    float across, down, nearest, farthest; // the tangents of half its angles, and its distances
};

u32 half_of(float value)
{
    const u32 bits = std::bit_cast<u32>(value);
    const int exponent = int(bits >> 23 & 0xFF) - 112;
    return (bits >> 16 & 0x8000) | (exponent <= 0 ? 0 : std::min(u32(exponent) << 10 | (bits >> 13 & 0x3FF), 0x7FFFu));
}

class Test
{
public:
    Test(AppHost &host, u32 pcr) : m_host(host), m_space(host.space()), m_pcr(pcr)
    {
        m_all = m_space.system_heap_alloc(kEnd, 0x1000);
        m_space.zero(m_all, kEnd);
    }

    void run()
    {
        int wrong_walks = 0, wrong_lists = 0, wrong_counts = 0, wrong_registers = 0;
        u64 bits_set = 0, instances = 0, seen = 0, depth_tests = 0;
        const int rounds = 600 * more_cases();
        for (int round = 0; round < rounds; ++round)
        {
            make_level(1 + below(round % 50 == 0 ? kMost : 700), round % 3 == 2);
            const u32 views = 1 + below(kViews);
            for (u32 view = 0; view < views; ++view)
            {
                const u32 walk = m_all + kWalks + view * kWalk, bits = m_all + kBits + view * kBitsSize;
                make_walk(walk, bits, camera());
                const auto theirs = call(__imp__sub_825C3A80, walk, bits, kBitsSize);
                const auto ours = call(sub_825C3A80, walk, bits, kBitsSize);
                wrong_walks += theirs != ours;
                for (const u8 byte : theirs)
                    bits_set += u32(std::popcount(byte));
            }
            make_job(views);
            const std::vector<u8> before = copy(m_all + kJobs, kJobSize);
            const auto results = [&](PPCFunc *function)
            {
                std::memcpy(at(m_all + kJobs), before.data(), before.size());
                m_space.zero(m_all + kResults, kResultsSize);
                call(function, m_all + kJobs, m_all + kJobs, 0);
                return copy(m_all + kResults, kResultsSize);
            };
            const auto theirs = results(__imp__sub_825CBAF8), ours = results(sub_825CBAF8);
            wrong_counts += std::memcmp(theirs.data(), ours.data(), kList - kResults) != 0;
            wrong_lists += std::memcmp(theirs.data() + (kList - kResults), ours.data() + (kList - kResults), kMost * 16) != 0;
            seen += word(theirs, 12);
            instances += m_count;
            for (u32 i = 0; i < 7; ++i)
                depth_tests += word(theirs, 16 + 4 * i);
            wrong_registers += m_registers_wrong;
        }
        check(wrong_walks == 0, "visibility: our walk sets the game's bits, " + std::to_string(wrong_walks) + " differ");
        check(wrong_lists == 0, "visibility: our list is the game's, " + std::to_string(wrong_lists) + " differ");
        check(wrong_counts == 0, "visibility: our counts are the game's, " + std::to_string(wrong_counts) + " differ");
        check(wrong_registers == 0, "visibility: the stack pointer and the return address come back");
        check(bits_set > 100000 && seen > 20000 && depth_tests > 5000,
              "visibility: " + std::to_string(bits_set) + " bits set, " + std::to_string(seen) + " of " +
                  std::to_string(instances) + " instances seen, " + std::to_string(depth_tests) + " depth tests");
        measure();
    }

private:
    static constexpr u32 kMost = 4096, kViews = 16, kBitsSize = 8192, kWalk = 912, kJobSize = 63552, kStackSize = 0x20000,
                         kWidth = 320, kHeight = 180, kField = 64;
    // Places in the memory of the test.
    static constexpr u32 kNodes = 0, kBoxes = kNodes + 2 * kMost * 16, kItems = kBoxes + kMost * 40,
                         kWalks = kItems + kMost * 12, kBits = (kWalks + kViews * kWalk + 0xFFF) & ~0xFFFu,
                         kJobs = kBits + kViews * kBitsSize, kDepth = (kJobs + kJobSize + 0xFFF) & ~0xFFFu,
                         kHeights = kDepth + (kHeight + 1) * kWidth * 4 + 256, kResults = kHeights + (kField + 2) * (kField + 2) * 2,
                         kList = kResults + 256, kResultsSize = 256 + kMost * 16, kStack = (kResults + kResultsSize + 0xFFF) & ~0xFFFu,
                         kEnd = kStack + kStackSize;

    u8 *at(u32 address) const { return m_space.translate_virtual(address); }
    std::vector<u8> copy(u32 address, u32 size) const { return {at(address), at(address) + size}; }
    static u32 word(const std::vector<u8> &bytes, u32 where)
    {
        return u32(bytes[where]) << 24 | u32(bytes[where + 1]) << 16 | u32(bytes[where + 2]) << 8 | bytes[where + 3];
    }
    u32 below(u32 most) { return u32(m_random() % most); }
    float from_to(float low, float high) { return low + (high - low) * float(below(1 << 20)) / float(1 << 20); }

    void put(u32 address, u32 value) { m_space.write_u32(address, value); }
    void put(u32 address, float value) { put(address, std::bit_cast<u32>(value)); }
    void put(u32 address, Vector v, float w) { put(address, v.x), put(address + 4, v.y), put(address + 8, v.z), put(address + 12, w); }
    void put_half(u32 address, u32 value) { at(address)[0] = u8(value >> 8), at(address)[1] = u8(value); }

    std::vector<u8> call(PPCFunc *function, u32 argument, u32 result, u32 size)
    {
        PPCContext ctx = call_context(m_pcr);
        const u32 stack = m_all + kStack + kStackSize - 0x100;
        ctx.r1.u64 = stack;
        ctx.r3.u64 = argument;
        ctx.lr = 0x82609300;
        PPCVRegister *const left_behind[8] = {&ctx.v114, &ctx.v115, &ctx.v116, &ctx.v117,
                                              &ctx.v118, &ctx.v119, &ctx.v120, &ctx.v121};
        for (u32 i = 0; i < 8; ++i)
            for (u32 j = 0; j < 4; ++j)
                left_behind[i]->f32[j] = m_left_behind[4 * i + j];
        function(ctx, m_host.virtual_base());
        m_registers_wrong = ctx.r1.u32 != stack || ctx.lr != 0x82609300;
        return copy(result, size);
    }

    // Boxes that stand on a hilly ground, their items, and the tree over their spheres.
    void make_level(u32 count, bool noise)
    {
        m_count = count;
        m_next_node = 0;
        std::vector<Leaf> leaves(count);
        for (u32 i = 0; i < count; ++i)
        {
            const float turn = from_to(0, 6.283f), scale = below(8) ? 1.0f : from_to(0.3f, 3);
            const Vector x{std::cos(turn) * scale, 0, std::sin(turn) * scale}, z{-std::sin(turn) * scale, 0, std::cos(turn) * scale};
            const Vector y = Vector{from_to(-0.2f, 0.2f), 1, from_to(-0.2f, 0.2f)}.unit() * scale;
            const Vector place{from_to(-600, 600), from_to(-5, 60), from_to(-600, 600)};
            const Vector low{from_to(-12, -0.2f), from_to(-3, 0.5f), from_to(-12, -0.2f)};
            const Vector high{from_to(0.2f, 12), from_to(1, 25), from_to(0.2f, 12)};
            const float halves[] = {x.x, x.y, x.z, y.x, y.y, y.z, z.x, z.y, z.z, 0, low.x, low.y, low.z, high.x, high.y, high.z};
            const u32 box = m_all + kBoxes + i * 40;
            for (u32 j = 0; j < 16; ++j)
                put_half(box + 2 * j, noise && below(40) == 0 ? below(0x10000) : half_of(halves[j]));
            put_half(box + 18, u32(int(place.y * 32)));
            put(box + 32, place.x);
            put(box + 36, place.z);
            const Vector middle = (low + high) * 0.5f;
            leaves[i] = {place + x * middle.x + y * middle.y + z * middle.z, (high - low).length() * 0.5f * scale, i};
            const u32 item = m_all + kItems + i * 12;
            put(item, u32(m_random()));
            put(item + 4, below(3) ? -1.0f : from_to(0, 0.1f));
            put(item + 8, u32(m_random()) | (below(4) ? 0xFFFF : 0));
        }
        make_node(leaves.data(), count);
        if (noise)
            for (u32 i = 0; i < m_next_node / 8; ++i)
                put_half(m_all + kNodes + below(m_next_node) * 16 + 8 + 2 * below(4), below(0x10000));
    }

    struct Leaf
    {
        Vector center;
        float radius;
        u32 instance;
    };

    float make_node(Leaf *leaves, u32 count)
    {
        const u32 index = m_next_node++, node = m_all + kNodes + index * 16;
        Vector low = leaves[0].center, high = low;
        for (u32 i = 0; i < count; ++i)
        {
            low = {std::min(low.x, leaves[i].center.x), std::min(low.y, leaves[i].center.y), std::min(low.z, leaves[i].center.z)};
            high = {std::max(high.x, leaves[i].center.x), std::max(high.y, leaves[i].center.y), std::max(high.z, leaves[i].center.z)};
        }
        const Vector center = (low + high) * 0.5f;
        float radius = 0, farthest;
        for (u32 i = 0; i < count; ++i)
            radius = std::max(radius, (leaves[i].center - center).length() + leaves[i].radius);
        if (count == 1)
        {
            put(node, 0x80000000u | leaves[0].instance);
            farthest = from_to(-10, 12);
        }
        else
        {
            const bool by_x = high.x - low.x > high.z - low.z;
            std::nth_element(leaves, leaves + count / 2, leaves + count, [&](const Leaf &a, const Leaf &b)
                             { return by_x ? a.center.x < b.center.x : a.center.z < b.center.z; });
            const float first = make_node(leaves, count / 2);
            put(node, m_next_node - index);
            farthest = std::max(first, make_node(leaves + count / 2, count - count / 2));
        }
        put(node + 4, farthest);
        const float numbers[] = {center.x * 16, center.y * 16, center.z * 16, radius * 4 + 1};
        for (u32 i = 0; i < 4; ++i)
            put_half(node + 8 + 2 * i, u32(int(std::clamp(numbers[i], -32768.0f, 32767.0f))));
        return farthest;
    }

    Camera camera()
    {
        const float turn = from_to(0, 6.283f), pitch = from_to(-0.6f, 0.4f);
        Camera c;
        c.eye = {from_to(-500, 500), from_to(0, 90), from_to(-500, 500)};
        c.forward = Vector{std::cos(turn) * std::cos(pitch), std::sin(pitch), std::sin(turn) * std::cos(pitch)};
        c.right = Vector{-std::sin(turn), 0, std::cos(turn)};
        c.up = Vector{-std::cos(turn) * std::sin(pitch), std::cos(pitch), -std::sin(turn) * std::sin(pitch)};
        c.across = from_to(0.1f, 1.3f);
        c.down = c.across * 0.5625f;
        c.nearest = 0.1f;
        c.farthest = from_to(100, 1500);
        return c;
    }

    // `backward`: its third axis points against its look, as the game's own cameras have it.
    void put_frustum(u32 address, const Camera &c, bool backward)
    {
        put(address, c.right, 0.0f);
        put(address + 16, c.up, 0.0f);
        put(address + 32, c.forward * (backward ? -1.0f : 1.0f), 0.0f);
        Vector low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
        for (u32 corner = 0; corner < 8; ++corner)
        {
            const float away = corner & 4 ? c.farthest : c.nearest;
            const Vector p = c.eye + c.forward * away + c.right * (corner & 1 ? away * c.across : -away * c.across) +
                             c.up * (corner & 2 ? away * c.down : -away * c.down);
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        put(address + 64, low, 1.0f);
        put(address + 80, high, 1.0f);
        put(address + 224, c.eye, 1.0f);
        const Vector back = c.forward * -1.0f;
        const Vector normals[6] = {c.forward, back, (c.right + back * c.across).unit(), (back * c.across - c.right).unit(),
                                   (c.up + back * c.down).unit(), (back * c.down - c.up).unit()};
        for (u32 i = 0; i < 6; ++i)
        {
            const Vector n = normals[i];
            put(address + 240 + 16 * i, n, -n.dot(c.eye) - (i == 0 ? c.farthest : i == 1 ? -c.nearest : 0.0f));
            put(address + 336 + 4 * i, below(20) ? u32(n.x < 0) | u32(n.y < 0) << 1 | u32(n.z < 0) << 2 : below(8));
        }
        put(address + 368, u32(backward) << 24);
    }

    void make_walk(u32 walk, u32 bits, const Camera &c)
    {
        put_frustum(walk, c, below(2) != 0);
        put(walk + 768, below(4) ? c.eye : camera().eye, 1.0f);
        put(walk + 804, m_all + kNodes);
        put(walk + 808, m_all + kBoxes);
        put(walk + 812, bits);
        put(walk + 864, below(2) ? 0xFFFFFFFFu : below(kViews));
    }

    void make_job(u32 views)
    {
        const u32 job = m_all + kJobs;
        const Camera c = camera();
        const float wide = 1.0f / c.across, high = 1.0f / c.down;
        const float right[] = {c.right.x, c.right.y, c.right.z, -c.right.dot(c.eye)}, up[] = {c.up.x, c.up.y, c.up.z, -c.up.dot(c.eye)};
        const float ahead[] = {c.forward.x, c.forward.y, c.forward.z, -c.forward.dot(c.eye)};
        for (u32 row = 0; row < 4; ++row)
        {
            put(job + 16 * row, {right[row] * wide, up[row] * high, ahead[row] - (row == 3 ? c.nearest : 0)}, ahead[row]);
            put(job + 80 + 16 * row, {right[row], up[row], -ahead[row]}, row == 3 ? 1.0f : 0.0f);
        }
        put(job + 64, c.eye, 1.0f);
        put_frustum(job + 144, c, true);
        for (u32 view = 0; view < views; ++view)
            put(job + 528 + 4 * view, m_all + kBits + view * kBitsSize);
        const u32 all = (1u << views) - 1, cursor = m_all + kResults;
        put(job + 592, m_all + kItems);
        put(job + 596, below(4) ? all : u32(m_random()) & all);
        put(job + 600, m_all + kList);
        put(job + 604, below(3) ? u32(m_random()) & all : 0);
        put(job + 612, views);
        put(job + 616, m_count);
        put(job + 63356, m_all + kBoxes);
        put(job + 63364, from_to(0, 0.06f));
        put(job + 63376, cursor + 8);
        const u32 width = 4 * (4 + below(kWidth / 4 - 3)), height = 8 + below(kHeight - 7);
        put(job + 63380, below(6) ? m_all + kDepth : 0);
        put_half(job + 63384, width);
        put_half(job + 63386, height);
        const float usual = from_to(10, 500);
        for (u32 i = 0; i < width * height;)
            for (u32 end = std::min(i + 1 + below(60), width * height), farther = std::bit_cast<u32>(from_to(0, usual)); i < end; ++i)
                put(m_all + kDepth + 4 * i, farther);
        put(job + 63388, below(5) ? m_all + kHeights : 0);
        for (u32 i = 0; i < (kField + 2) * (kField + 2); ++i)
            put_half(m_all + kHeights + 2 * i, below(4000));
        for (u32 i = 0; i < 7; ++i)
            put(job + 63396 + 4 * i, cursor + 16 + 4 * i);
        put(job + 63424, Vector{from_to(-1, 1), -1, from_to(-1, 1)}.unit(), 0.0f); // the way of the light
        put(job + 63440, from_to(5, 60));
        put(job + 63444, 1280.0f / kField);
        put(job + 63448, 0.01f);
        put(job + 63452, -640.0f);
        put(job + 63456, -640.0f);
        put(job + 63460, kField);
        put(job + 63464, cursor);
        put(job + 63520, Vector{from_to(-0.2f, 0.2f), 1, from_to(-0.2f, 0.2f)}.unit(), from_to(-30, 5));
        put(job + 63536, below(2) << 24);
        for (float &number : m_left_behind)
            number = from_to(-20, 20);
    }

    // The time of both for the same large level, without the depth of a real one.
    void measure()
    {
        make_level(kMost, false);
        for (u32 view = 0; view < 4; ++view)
            make_walk(m_all + kWalks + view * kWalk, m_all + kBits + view * kBitsSize, camera());
        make_job(4);
        const std::vector<u8> before = copy(m_all + kJobs, kJobSize);
        using Clock = std::chrono::steady_clock;
        constexpr int kTimes = 100;
        const auto time = [&](PPCFunc *walk, PPCFunc *job)
        {
            double walks = 0, jobs = 0;
            for (int i = 0; i < kTimes; ++i)
            {
                const auto begun = Clock::now();
                for (u32 view = 0; view < 4; ++view)
                    call(walk, m_all + kWalks + view * kWalk, m_all, 0);
                const auto walked = Clock::now();
                std::memcpy(at(m_all + kJobs), before.data(), before.size());
                m_space.zero(m_all + kResults, kResultsSize);
                call(job, m_all + kJobs, m_all, 0);
                walks += std::chrono::duration<double, std::micro>(walked - begun).count();
                jobs += std::chrono::duration<double, std::micro>(Clock::now() - walked).count();
            }
            return std::pair(walks / kTimes, jobs / kTimes);
        };
        const auto theirs = time(__imp__sub_825C3A80, __imp__sub_825CBAF8), ours = time(sub_825C3A80, sub_825CBAF8);
        u32 found = 0;
        for (u32 i = 0; i < kMost; ++i)
        {
            u32 any = 0;
            for (u32 view = 0; view < 4; ++view)
                any |= at(m_all + kBits + view * kBitsSize)[i / 8] >> (i & 7) & 1;
            found += any;
        }
        std::printf("visibility: 4 walks over %u instances take the game's code %.0f us and ours %.0f, the check of the %u found "
                    "%.0f and %.0f\n",
                    kMost, theirs.first, ours.first, found, theirs.second, ours.second);
    }

    AppHost &m_host;
    std::remove_reference_t<decltype(std::declval<AppHost &>().space())> &m_space;
    const u32 m_pcr;
    u32 m_all = 0, m_count = 0, m_next_node = 0;
    std::array<float, 32> m_left_behind{};
    bool m_registers_wrong = false;
    std::mt19937_64 m_random{u64(1942 + more_cases())};
};

} // namespace visibility

// The picture of distances of what stands before the rest, ours (port/reborn/src/occluders.cpp) against the game's own:
// random triangles before random cameras, from specks to walls, some of them flat or without a size, some behind the
// screen's edge, and every third time with random bits in their corners. The same distances have to come out.
namespace occluders
{

using visibility::Camera;
using visibility::Vector;

class Test
{
public:
    Test(AppHost &host, u32 pcr) : m_host(host), m_space(host.space()), m_pcr(pcr)
    {
        m_all = m_space.system_heap_alloc(kEnd, 0x1000);
        m_space.zero(m_all, kEnd);
        PPCContext ctx = call_context(pcr);
        ctx.r3.u64 = m_all + kLock;
        __imp__RtlInitializeCriticalSection(ctx, host.virtual_base());
    }

    void run()
    {
        u64 wrong = 0, drawn = 0, triangles = 0;
        int wrong_registers = 0, wrong_ends = 0;
        const int rounds = 1500 * more_cases();
        for (int round = 0; round < rounds; ++round)
        {
            triangles += make(round % 40 == 0 ? kMost : 1 + below(300), round % 3 == 2);
            const std::vector<u8> theirs = draw(__imp__sub_825E41B0, 1);
            const u32 jobs = 1 + below(3);
            const std::vector<u8> ours = draw(sub_825E41B0, jobs);
            wrong_registers += m_stack_wrong;
            wrong_ends += m_space.read_u32(m_all + kNumbers + 8) != jobs;
            for (u32 i = 0; i < kPlaces; ++i)
            {
                const float a = place(theirs, i), b = place(ours, i);
                if (std::bit_cast<u32>(a) != std::bit_cast<u32>(b) && !(a != a && b != b) && wrong++ < 5)
                    std::printf("occluders: picture %d, %u triangles, place %u, %u: %g, ours %g\n", round,
                                m_space.read_u32(m_all + kNumbers), i % 256, i / 256, a, b);
                drawn += a != 1000000.0f;
            }
        }
        check(wrong == 0, "occluders: our picture is the game's, " + std::to_string(wrong) + " places differ");
        check(wrong_registers == 0 && wrong_ends == 0, "occluders: the stack pointer and the count of the jobs that ended");
        check(drawn > 5000000, "occluders: " + std::to_string(triangles) + " triangles reached " + std::to_string(drawn) + " places");
        measure();
    }

private:
    static constexpr u32 kMost = 4000, kPlaces = 256 * 114, kPictureSize = kPlaces * 4, kStackSize = 0x10000;
    static constexpr u32 kJob = 0, kNumbers = 128, kOwn = 160, kLock = 192, kTriangles = 0x1000,
                         kPicture = (kTriangles + kMost * 48 + 0xFFF) & ~0xFFFu, kOwnPicture = kPicture + kPictureSize + 0x800,
                         kStack = (kOwnPicture + kPictureSize + 0x1FFF) & ~0xFFFu, kEnd = kStack + kStackSize;

    static float place(const std::vector<u8> &picture, u32 i)
    {
        u32 bits;
        std::memcpy(&bits, picture.data() + 4 * i, 4);
        return std::bit_cast<float>(__builtin_bswap32(bits));
    }
    u32 below(u32 most) { return u32(m_random() % most); }
    float from_to(float low, float high) { return low + (high - low) * float(below(1 << 20)) / float(1 << 20); }
    void put(u32 address, u32 value) { m_space.write_u32(address, value); }
    void put(u32 address, float value) { put(address, std::bit_cast<u32>(value)); }
    void put(u32 address, Vector v, float w) { put(address, v.x), put(address + 4, v.y), put(address + 8, v.z), put(address + 12, w); }

    std::vector<u8> draw(PPCFunc *function, u32 jobs)
    {
        put(m_all + kNumbers + 4, 0u);
        put(m_all + kNumbers + 8, 0u);
        std::memset(m_space.translate_virtual(m_all + kPicture), 0x55, kPictureSize);
        for (u32 i = 0; i < jobs; ++i)
        {
            PPCContext ctx = call_context(m_pcr);
            const u32 stack = m_all + kStack + kStackSize - 0x100;
            ctx.r1.u64 = stack;
            ctx.r3.u64 = m_all + kOwn;
            ctx.r4.u64 = m_all + kJob;
            ctx.lr = 0x825E4FD0;
            function(ctx, m_host.virtual_base());
            m_stack_wrong = ctx.r1.u32 != stack;
        }
        const u8 *const picture = m_space.translate_virtual(m_all + kPicture);
        return {picture, picture + kPictureSize};
    }

    // Random triangles before a random camera. Returns how many.
    u32 make(u32 count, bool noise, bool specks = false)
    {
        const float turn = from_to(0, 6.283f), pitch = from_to(-0.6f, 0.4f);
        Camera c;
        c.eye = {from_to(-500, 500), from_to(0, 90), from_to(-500, 500)};
        c.forward = Vector{std::cos(turn) * std::cos(pitch), std::sin(pitch), std::sin(turn) * std::cos(pitch)};
        c.right = Vector{-std::sin(turn), 0, std::cos(turn)};
        c.up = Vector{-std::cos(turn) * std::sin(pitch), std::cos(pitch), -std::sin(turn) * std::sin(pitch)};
        c.across = from_to(0.1f, 1.3f);
        c.down = c.across * 0.5625f;
        const Vector right = c.right * (1.0f / c.across), down = c.up * (-1.0f / c.down);
        const Vector to_screen[3] = {right, down, c.forward};
        const float ends[3] = {-right.dot(c.eye), -down.dot(c.eye), -c.forward.dot(c.eye)};
        const auto row = [&](float x, float y, float forward) { return Vector{x, y, forward}; };
        put(m_all + kJob, row(to_screen[0].x, to_screen[1].x, to_screen[2].x), to_screen[2].x);
        put(m_all + kJob + 16, row(to_screen[0].y, to_screen[1].y, to_screen[2].y), to_screen[2].y);
        put(m_all + kJob + 32, row(to_screen[0].z, to_screen[1].z, to_screen[2].z), to_screen[2].z);
        put(m_all + kJob + 48, row(ends[0], ends[1], ends[2]), ends[2]);
        put(m_all + kJob + 64, c.eye, 1.0f);
        put(m_all + kJob + 80, 256u);
        put(m_all + kJob + 84, 114u);
        put(m_all + kJob + 88, m_all + kPicture);
        put(m_all + kJob + 92, m_all + kTriangles);
        for (u32 i = 0; i < 3; ++i)
            put(m_all + kJob + 96 + 4 * i, m_all + kNumbers + 4 * i);
        put(m_all + kJob + 108, below(20) ? 10000u : 1 + below(100));
        put(m_all + kJob + 112, m_all + kLock);
        put(m_all + kJob + 116, m_all + kOwnPicture);
        put(m_all + kOwn, m_all + kOwnPicture);

        // Where a corner comes to stand. The game would count millions of rows for one far above the picture.
        const auto fits = [&](Vector p)
        {
            const float away = c.forward.dot(p - c.eye), height = down.dot(p - c.eye) / away * 57 + 57;
            return !(std::fabs(height) > 20000) && !std::isinf(height);
        };
        u32 made = 0;
        while (made < count)
        {
            const float away = below(4) ? from_to(2, 60) : from_to(60, 600);
            const float size = away * (specks ? from_to(0.001f, 0.03f) * c.down : below(8) ? from_to(0.002f, 0.05f) : from_to(0.05f, 2));
            const Vector middle = c.eye + c.forward * away + c.right * (from_to(-1.3f, 1.3f) * away * c.across) +
                                  c.up * (from_to(-1.3f, 1.3f) * away * c.down);
            Vector corners[3];
            for (Vector &corner : corners)
            {
                corner = middle + Vector{from_to(-size, size), from_to(-size, size), from_to(-size, size)};
                if (const float before = c.forward.dot(corner - c.eye); before < 0.2f)
                    corner = corner + c.forward * (0.2f - before);
            }
            if (below(30) == 0)
                corners[1] = corners[below(2) * 2];
            if (below(30) == 0) // a flat upper or lower side
                corners[1] = corners[0] + c.right * from_to(-size, size);
            if (noise && below(20) == 0)
            {
                float *const number = &corners[below(3)].x + below(3);
                *number = below(3) ? std::bit_cast<float>(u32(m_random())) : std::bit_cast<float>(0x7F800000u | below(2) << 31 | below(3));
            }
            if (!fits(corners[0]) || !fits(corners[1]) || !fits(corners[2]))
                continue;
            for (u32 i = 0; i < 3; ++i)
                put(m_all + kTriangles + made * 48 + 16 * i, corners[i], 1.0f);
            ++made;
        }
        put(m_all + kNumbers, count);
        return count;
    }

    // The time of both for as many specks as a frame has: the game's four jobs one after the other, and our one.
    void measure()
    {
        make(2570, false, true);
        using Clock = std::chrono::steady_clock;
        constexpr int kTimes = 200;
        const auto time = [&](PPCFunc *function, u32 jobs)
        {
            double best = 1e9;
            for (int i = 0; i < kTimes; ++i)
            {
                const auto begun = Clock::now();
                draw(function, jobs);
                best = std::min(best, std::chrono::duration<double, std::micro>(Clock::now() - begun).count());
            }
            return best;
        };
        const double nothing = time([](PPCContext &, u8 *) {}, 1), one = time(__imp__sub_825E41B0, 1) - nothing;
        const double four = time(__imp__sub_825E41B0, 4) - nothing, ours = time(sub_825E41B0, 1) - nothing;
        std::printf("occluders: a picture of 2570 triangles takes the game's code %.0f us in one job and %.0f in four, and ours %.0f\n",
                    one, four, ours);
    }

    AppHost &m_host;
    std::remove_reference_t<decltype(std::declval<AppHost &>().space())> &m_space;
    const u32 m_pcr;
    u32 m_all = 0;
    bool m_stack_wrong = false;
    std::mt19937_64 m_random{u64(1942 + more_cases())};
};

} // namespace occluders

// A filter of the game's mixer, ours (port/reborn/src/sound_filter.cpp) against the game's own: random sound of one to eight
// channels through random filters, block after block, so that what one block leaves behind goes into the next. Every tenth time
// with random bits. The same samples have to come out, and the filter and the mixer's block have to be left the same.
namespace sound_filter
{

class Test
{
public:
    Test(AppHost &host, u32 pcr) : m_host(host), m_space(host.space()), m_pcr(pcr)
    {
        m_all = m_space.system_heap_alloc(kEnd, 0x1000);
        m_space.zero(m_all, kEnd);
    }

    void run()
    {
        u64 wrong = 0, loud = 0;
        const int rounds = 1000 * more_cases();
        for (int round = 0; round < rounds; ++round)
        {
            const bool noise = round % 10 == 9;
            make(1 + below(8), noise, round % 7 == 0 ? 1e-38f : 1.0f);
            for (int block = 0; block < 4; ++block)
            {
                sound(noise);
                const std::vector<u8> before = state();
                call(__imp__sub_82180C58);
                const std::vector<u8> theirs = state();
                std::memcpy(m_space.translate_virtual(m_all), before.data(), kStack);
                call(sub_82180C58);
                const std::vector<u8> ours = state();
                for (u32 at = 0; at < kStack; at += 4)
                {
                    const float a = number(theirs, at), b = number(ours, at);
                    if (std::bit_cast<u32>(a) != std::bit_cast<u32>(b) && !(a != a && b != b) && wrong++ < 5)
                        std::printf("sound filter: round %d, block %d, %u channels, at %u: %08X, ours %08X, before %08X\n", round, block, m_channels, at,
                                    std::bit_cast<u32>(a), std::bit_cast<u32>(b), std::bit_cast<u32>(number(before, at)));
                    loud += at >= kBuffers && std::fabs(a) > 0.01f && std::fabs(a) < 1000;
                }
            }
        }
        check(wrong == 0, "sound filter: ours leaves what the game's leaves, " + std::to_string(wrong) + " numbers differ");
        check(!m_stack_wrong, "sound filter: the stack pointer");
        check(loud > 1000000, "sound filter: " + std::to_string(loud) + " samples could be heard");
        measure();
    }

private:
    static constexpr u32 kFilter = 0, kCameIn = 64, kWentOut = 256, kObjects = 512, kBlock = 0x1000, kBuffers = kBlock + 0x31000,
                         kBufferSize = 8 * 4 * 320, kStack = kBuffers + 2 * kBufferSize, kEnd = kStack + 0x10000;

    static float number(const std::vector<u8> &all, u32 at)
    {
        u32 bits;
        std::memcpy(&bits, all.data() + at, 4);
        return std::bit_cast<float>(__builtin_bswap32(bits));
    }
    u32 below(u32 most) { return u32(m_random() % most); }
    float from_to(float low, float high) { return low + (high - low) * float(below(1 << 20)) / float(1 << 20); }
    void put(u32 at, u32 value) { m_space.write_u32(m_all + at, value); }
    void put(u32 at, float value) { put(at, std::bit_cast<u32>(value)); }
    float any(bool noise) { return noise && below(50) == 0 ? std::bit_cast<float>(u32(m_random())) : from_to(-1, 1) * m_loud; }
    std::vector<u8> state()
    {
        const u8 *const at = m_space.translate_virtual(m_all);
        return {at, at + kStack};
    }

    // Two steps of a filter that does not swing itself up: each pair of its answers lies within the circle of one.
    void make(u32 channels, bool noise, float loud)
    {
        m_channels = channels;
        m_loud = loud;
        const float a = from_to(0, 0.98f), b = from_to(0, 0.98f), u = from_to(0, 3.14f), v = from_to(0, 3.14f);
        const float a1 = -2 * a * std::cos(u), a2 = a * a, b1 = -2 * b * std::cos(v), b2 = b * b;
        const float factors[10] = {from_to(-1, 1), from_to(-1, 1), from_to(-1, 1), from_to(-1, 1), from_to(-1, 1), 1,
                                   a1 + b1, a2 + b2 + a1 * b1, a1 * b2 + a2 * b1, a2 * b2};
        for (u32 i = 0; i < 10; ++i)
            put(kFilter + 4 * i, noise && below(20) == 0 ? any(true) : factors[i]);
        put(kFilter + 40, channels);
        put(kFilter + 44, kCameIn << 16 | kWentOut);
        for (u32 at = kCameIn; at < kWentOut + 8 * 20; at += 4)
            put(at, any(noise));
        const u32 apart = 256 + 32 * below(3);
        for (u32 i = 0; i < 2; ++i)
        {
            put(kObjects + 32 * i + 4, m_all + kBuffers + kBufferSize * i);
            put(kObjects + 32 * i + 12, apart);
            put(kBlock + 0x3000C + 4 * i, m_all + kObjects + 32 * i);
        }
    }

    void sound(bool noise)
    {
        const u32 buffer = m_space.read_u32(m_all + kBlock + 0x3000C) == m_all + kObjects ? kBuffers : kBuffers + kBufferSize;
        for (u32 at = 0; at < kBufferSize; at += 4)
            put(buffer + at, any(noise));
    }

    void call(PPCFunc *function)
    {
        PPCContext ctx = call_context(m_pcr);
        const u32 stack = m_all + kEnd - 0x100;
        ctx.r1.u64 = stack;
        ctx.r3.u64 = m_all + kFilter;
        ctx.r4.u64 = m_all + kBlock;
        ctx.lr = 0x821953B4;
        ctx.fpscr.DisableFlushModeUnconditional(); // the test before may have left the smallest numbers switched off
        function(ctx, m_host.virtual_base());
        m_stack_wrong |= ctx.r1.u32 != stack;
    }

    void measure()
    {
        using Clock = std::chrono::steady_clock;
        for (const u32 channels : {1u, 2u, 6u})
        {
            make(channels, false, 1.0f);
            sound(false);
            const auto time = [&](PPCFunc *function)
            {
                double best = 1e9;
                for (int i = 0; i < 2000; ++i)
                {
                    const auto begun = Clock::now();
                    call(function);
                    best = std::min(best, std::chrono::duration<double, std::micro>(Clock::now() - begun).count());
                }
                return best;
            };
            const double theirs = time(__imp__sub_82180C58), ours = time(sub_82180C58);
            std::printf("sound filter: a block of %u channels takes the game's code %.1f us, and ours %.1f\n", channels, theirs, ours);
        }
    }

    AppHost &m_host;
    std::remove_reference_t<decltype(std::declval<AppHost &>().space())> &m_space;
    const u32 m_pcr;
    u32 m_all = 0, m_channels = 0;
    float m_loud = 1;
    bool m_stack_wrong = false;
    std::mt19937_64 m_random{u64(1943 + more_cases())};
};

} // namespace sound_filter

// The loop over a list of draws: the game's 0x825B8ED0 with all that it calls, and ours (port/app/src/bind_library_list.cpp).
// Each does the same call apart from the other (port/app/src/bind_apart.h), and every byte and every command is compared.
namespace draw_lists
{

namespace render = bf::app::render;

// Random lists, with every kind of state, constant and texture that the code knows.
class Test
{
public:
    Test(AppHost &host, u32 pcr) : m_host(host), m_space(host.space()), m_pcr(pcr), m_game(host.virtual_base()), m_ours(host.virtual_base())
    {
        m_all = m_space.system_heap_alloc(kEnd, 0x1000);
    }

    void run()
    {
        check(m_game.ready() && m_ours.ready(), "lists of draws: room to run them in");
        u32 kept[kGlobals];
        for (u32 i = 0; i < kGlobals; ++i)
            kept[i] = m_space.read_u32(kGlobal[i]);
        make_objects();
        const int rounds = 1200 * more_cases();
        int known = 0;
        for (int round = 0; round < rounds; ++round)
        {
            make();
            known += render::knows_list(m_registers, m_host.virtual_base());
            compare(m_registers, nullptr);
        }
        for (u32 i = 0; i < kGlobals; ++i)
            put(kGlobal[i], kept[i]);
        check(m_wrong == 0, "lists of draws: ours writes what the game's writes, " + std::to_string(m_wrong) + " of " +
                                std::to_string(rounds) + " differ");
        check(known == rounds, "lists of draws: ours knows " + std::to_string(known) + " of " + std::to_string(rounds));
        check(m_draws > u32(rounds) * 10 && m_bytes > u64(rounds) * 10000,
              "lists of draws: " + std::to_string(m_draws) + " draws, " + std::to_string(m_bytes) + " bytes of commands");
    }

    // Lists that a match kept: BF_DEV_DRAW_LIST=keep:<from>,<lists> writes the file, BF_DRAW_LISTS names it here. It holds memory
    // of the game, so it is not in git, and without it there is nothing to do.
    void run_kept()
    {
        const char *const path = std::getenv("BF_DRAW_LISTS");
        if (!path)
            return;
        render::KeptCalls kept;
        check(kept.read(path) && kept.calls().size() > 10, "lists of draws: " + std::to_string(kept.calls().size()) + " are kept");
        m_wrong = m_draws = 0;
        m_bytes = 0;
        for (const auto &call : kept.calls())
            compare(call->registers, call.get());
        check(m_wrong == 0, "lists of draws: ours writes what the game's writes in a match, " + std::to_string(m_wrong) + " differ");
        const int rounds = 2 * more_cases();
        double theirs = 0, own = 0;
        for (int round = 0; round < rounds; ++round)
        {
            for (const auto &call : kept.calls())
            {
                theirs += m_game.run(__imp__sub_825B8ED0, call->registers, call.get(), true);
                own += m_ours.run(render::draw_list, call->registers, call.get(), true);
            }
        }
        const double each = 1e9 / (double(rounds) * m_draws);
        std::printf("lists of draws: %u draws of a match, %.0f bytes of commands and %.0f ns each by the game's code, %.0f by ours\n",
                    m_draws, double(m_bytes) / m_draws, theirs * each, own * each);
    }

private:
    static constexpr u32 kEnd = 0x200000, kStackSize = 0x10000;
    static constexpr u32 kGlobal[] = {0x82AF7CFC, 0x82AF7D00, 0x82AF7D08, 0x82ABC870, 0x82ABC83E, 0x82ABC850}, kGlobals = 6;

    void compare(const PPCContext &registers, const render::Pages *from)
    {
        m_game.run(__imp__sub_825B8ED0, registers, from);
        m_ours.run(render::draw_list, registers, from ? from : &m_game);
        m_draws += registers.r4.u32;
        m_bytes += m_game.drawn().size();
        const std::string differs = render::differences(m_game, m_ours, registers.r1.u32);
        if (!differs.empty() && m_wrong++ < 10)
            std::printf("list of %u draws of kind %u: %s\n", registers.r4.u32, registers.r6.u32, differs.c_str());
    }

    u32 below(u32 most) { return u32(m_random() % most); }
    bool one_of(u32 many) { return below(many) == 0; }
    template <class T> T any(const std::vector<T> &from) { return from[below(u32(from.size()))]; }
    void put(u32 address, u32 value) { m_space.write_u32(address, value); }
    void put(u32 address, bool value) { m_space.write_u32(address, value); }
    void put(u32 address, float value) { put(address, std::bit_cast<u32>(value)); }
    void put8(u32 address, u32 value) { m_space.write_u8(address, u8(value)); }
    void put16(u32 address, u32 value) { put8(address, value >> 8), put8(address + 1, value); }
    u32 take(u32 bytes)
    {
        const u32 at = m_all + m_used;
        m_used += (bytes + 15) & ~15u;
        m_space.zero(at, bytes);
        return at;
    }
    // A number as a shader's constant has it, now and then one that is close to nothing, or without end.
    float number()
    {
        if (one_of(60))
            return std::bit_cast<float>(below(2) << 31 | below(0x800000));
        if (one_of(200))
            return std::bit_cast<float>(0x7F800000u | below(2) << 31);
        return (float(below(1 << 20)) / float(1 << 19) - 1.0f) * std::pow(10.0f, float(below(6)) - 2.0f);
    }
    u32 numbers(u32 count)
    {
        const u32 at = take(4 * count);
        for (u32 i = 0; i < count; ++i)
            put(at + 4 * i, number());
        return at;
    }
    u32 noise(u32 bytes)
    {
        const u32 at = take(bytes);
        for (u32 i = 0; i < bytes; i += 4)
            put(at + i, u32(m_random()));
        return at;
    }

    // An object of the engine whose functions are ours: slot 8, 9, 13 and 17 give its second word, 12 its third.
    u32 object(u32 bytes, u32 second, u32 third)
    {
        const u32 at = take(bytes);
        put(at, m_table), put(at + 4, second), put(at + 8, third);
        return at;
    }

    // What lives as long as the test: the device, buffers, textures and shaders.
    void make_objects()
    {
        const auto thunk = [](PPCFunc *function) { return bf::runtime::FunctionTable::current()->allocate_thunk(function); };
        static const auto word = [](PPCContext &ctx, u8 *base, u32 offset)
        {
            u32 value;
            std::memcpy(&value, base + ctx.r3.u32 + offset, 4);
            ctx.r3.u64 = __builtin_bswap32(value);
        };
        const u32 second = thunk([](PPCContext &ctx, u8 *base) { word(ctx, base, 4); });
        const u32 third = thunk([](PPCContext &ctx, u8 *base) { word(ctx, base, 8); });
        const u32 nothing = thunk([](PPCContext &ctx, u8 *) { ctx.r3.u64 = 0; });
        m_table = take(4 * 32);
        for (u32 slot = 0; slot < 32; ++slot)
            put(m_table + 4 * slot, slot == 24 ? nothing : slot == 12 ? third : second);
        m_device = take(bf::device::at::kDeviceBytes);
        put(m_device + bf::device::at::kPendingMask, 0x400000u);
        for (u32 i = 0; i < 12; ++i)
        {
            const u32 buffer = take(32);
            put(buffer, 0x400000u * below(2)), put(buffer + 24, 0x40000000u + 0x1000 * i + 3), put(buffer + 28, 0x10002u + 64 * i);
            m_buffers.push_back(object(16, buffer, 0));
        }
        for (u32 i = 0; i < 24; ++i)
        {
            // The two headers of a texture begin at 52 and 104.
            const u32 texture = object(160, 0, below(2));
            for (const u32 header : {52u, 104u})
            {
                put(texture + header, 0x400000u * below(2));
                for (u32 word = 0; word < 6; ++word)
                    put(texture + header + 28 + 4 * word, u32(m_random()));
            }
            m_textures.push_back(texture);
        }
        const u32 stand_in = object(16, take(64), 0);
        put(0x82AF7CFC, object(16, stand_in, 0));
        put(0x82AF7D00, m_device);
        put(0x82AF7D08, object(16, 0, 0));
        put(0x82ABC850, 0xFFFFFFFFu);
        for (u32 i = 0; i < 6; ++i)
            m_programs.push_back(take(1024));
        PPCContext ctx = call_context(m_pcr);
        ctx.r1.u64 = take(0x1000) + 0xF00;
        ctx.r3.u64 = 0x82AF7ED0; // which states each kind of constant follows
        __imp__sub_82597A70(ctx, m_host.virtual_base());
        put(0x82AF8080, 1u);
        m_stack = take(kStackSize) + kStackSize - 0x200;
        m_kept = m_used;
    }

    u32 texture_or_none() { return one_of(12) ? 0 : any(m_textures); }

    // The values of a block of states, at their places from +60 to +175.
    void values(u32 at)
    {
        for (u32 word = 60; word < 176; word += 4)
            put(at + word, u32(m_random()));
        put(at + 68, numbers(16 * 6)); // matrices of the instances
        put16(at + 116, one_of(3) ? below(6) : 1);
        put(at + 72, numbers(16)), put(at + 76, numbers(16)), put(at + 80, numbers(4));
        put(at + 92, below(4));
        put(at + 96, below(10));
        const u32 viewport = noise(32);
        for (u32 i = 0; i < 4; ++i)
            put(viewport + 4 * i, below(2000));
        put(viewport + 16, 0.0f), put(viewport + 20, 1.0f);
        put(at + 100, viewport);
        put(at + 104, one_of(3) ? noise(16) : 0);
        put16(at + 118, below(60));
        put(at + 120, numbers(4 * 64));
        put(at + 124, numbers(16 * 8));
        const u32 lights = numbers(100);
        put(lights + 384, texture_or_none()); // a word that nobody reads
        put(lights + 388, texture_or_none()), put(lights + 392, texture_or_none());
        put(at + 128, lights);
        put(at + 132, numbers(20)), put(at + 136, numbers(28));
        put(at + 144, numbers(4 * 6));
        const u32 depth = take(32);
        put8(depth, below(2));
        for (u32 i = 1; i < 5; ++i)
            put(depth + 4 * i, below(9));
        put(depth + 20, u32(m_random()));
        put(at + 156, depth);
        put(at + 168, (u32(m_random()) & ~0x00380000u) | (one_of(4) ? below(7) : 0) << 19);
    }

    u32 block()
    {
        const u32 at = take(192);
        values(at);
        u64 sets = 0;
        u32 count = 0;
        for (u32 id = 1; id < 42; ++id)
        {
            if (!one_of(4))
                continue;
            put8(at + 16 + count++, id);
            sets |= u64(1) << id;
        }
        put8(at + 7, count);
        put(at + 8, u32(sets >> 32)), put(at + 12, u32(sets));
        const u32 overrides = take(4 * 8), textures = take(4 * 8);
        put8(at + 5, below(5)), put8(at + 6, below(5));
        for (u32 i = 0; i < 4; ++i)
        {
            put(overrides + 8 * i, 100 + below(6)), put(overrides + 8 * i + 4, numbers(4));
            put(textures + 8 * i, 200 + below(6)), put(textures + 8 * i + 4, texture_or_none());
        }
        put(at + 180, overrides), put(at + 176, textures);
        return at;
    }

    // What a material gives to a shader: constants, textures and how the samplers read.
    u32 bindings()
    {
        const u32 at = take(48);
        put(at + 4, numbers(4 * 6));
        const u32 list = take(140 * 3), constants = take(56 * 6), textures = take(40 * 3), samplers = take(8 * 4);
        put(at + 8, list), put(at + 12, constants), put(at + 16, textures), put(at + 20, samplers);
        put8(at + 25, 160 + below(60)), put8(at + 26, below(7)), put8(at + 27, below(4)), put8(at + 28, below(7));
        put8(at + 29, below(4)), put8(at + 30, below(5));
        for (u32 i = 0; i < 3; ++i)
        {
            put8(list + 140 * i, below(26)), put(list + 140 * i + 132, texture_or_none());
            put(textures + 40 * i + 32, 200 + below(6)), put16(textures + 40 * i + 36, below(26));
        }
        for (u32 i = 0; i < 6; ++i)
        {
            put(constants + 56 * i + 32, 100 + below(6));
            for (u32 word = 0; word < 4; ++word)
                put(constants + 56 * i + 40 + 4 * word, number());
        }
        for (u32 i = 0; i < 4; ++i)
        {
            put8(samplers + 8 * i, below(26));
            for (u32 byte = 1; byte < 4; ++byte)
                put8(samplers + 8 * i + byte, below(3));
            for (u32 byte = 4; byte < 8; ++byte)
                put8(samplers + 8 * i + byte, below(8));
        }
        return at;
    }

    u32 shader(bool pixel)
    {
        const u32 at = take(32);
        const bool bones = !pixel && one_of(3);
        const u32 count = 1 + below(12), list = take(4 + 4 * (count + 1));
        u32 reg = 0, matrices = 0;
        for (u32 i = 0; i < count; ++i)
        {
            u32 kind = below(4) ? below(54) : 4 + below(4);
            if (kind == 21 || (kind >= 4 && kind < 8 && matrices++ >= 4))
                kind = 22;
            put8(list + 4 + 4 * i, kind), put8(list + 5 + 4 * i, reg), put8(list + 6 + 4 * i, below(6));
            reg += kind < 8 || kind == 33 ? 4 : 1 + below(2);
        }
        if (bones)
            put8(list + 4 + 4 * count, 21), put8(list + 5 + 4 * count, reg), reg += 180;
        put16(list, count + bones), put16(list + 2, reg);
        put(at + 16, pixel && one_of(20) ? 0 : list);
        const u32 uses = take(4 + 4 * 3);
        put(uses, below(4));
        for (u32 i = 0; i < 3; ++i)
            put8(uses + 4 + 4 * i, any<u32>({36, 49, 12})), put8(uses + 6 + 4 * i, below(26));
        put(at + 20, below(2) ? uses : 0);
        put(at + 24, bindings());
        put(at + 28, any(m_programs));
        return at;
    }

    u32 pass()
    {
        const u32 at = take(48);
        const u32 bits = u32(m_random());
        put(at + 16, bits & (below(2) ? 0x3FFu : 0xFFFFFFu) & (below(2) ? ~0u : 0x1FC3FFu << below(4)));
        put(at + 20, below(256));
        put(at + 32, shader(false)), put(at + 36, shader(true));
        put(at + 40, bindings()), put(at + 44, bindings());
        return at;
    }

    u32 item(const std::vector<u32> &blocks, const std::vector<u32> &passes, u32 before)
    {
        const u32 at = take(64);
        put(at, any(passes));
        const u32 geometry = take(48), streams = 1 + below(3), kinds = take(96);
        put8(geometry, streams);
        put(geometry + 4, any(m_buffers));
        for (u32 i = 0; i < 4; ++i)
            put(geometry + 8 + 4 * i, any(m_buffers)), put(geometry + 24 + 4 * i, 4 * below(40)), put8(kinds + 89 + i, below(3));
        put(at + 4, before && below(2) ? m_space.read_u32(before + 4) : geometry), put(at + 8, kinds);
        const u32 count = 1 + below(6);
        put8(at + 50, count);
        for (u32 i = 0; i < count; ++i)
            put(at + 12 + 4 * i, any(blocks));
        if (before && below(2))
        {
            put8(at + 50, m_space.read_u8(before + 50));
            for (u32 i = 0; i < 6; ++i)
                put(at + 12 + 4 * i, m_space.read_u32(before + 12 + 4 * i));
        }
        put(at + 36, 1 + below(3)), put(at + 40, below(1000)), put16(at + 44, 1 + below(20));
        put8(at + 48, one_of(8) ? 2 : below(2)), put8(at + 49, below(9)), put8(at + 51, 4 * (1 + below(8)));
        put(at + 52, numbers(256));
        return at;
    }

    void make()
    {
        m_used = m_kept;
        const u32 settings = noise(224), setup = noise(80), cache = take(12160), self = take(6048);
        put(settings + 32, below(5)), put(settings + 36, below(5));
        for (const u32 flag : {184u, 200u, 215u})
            put8(settings + flag, 0);
        for (const u32 flag : {182u, 205u})
            put8(settings + flag, 1);
        put8(settings + 187, one_of(4)), put8(settings + 206, one_of(4)), put8(settings + 201, !one_of(4)), put8(settings + 204, !one_of(4));
        put8(settings + 207, !one_of(4)), put8(settings + 212, !one_of(4));
        put(setup, m_device), put(setup + 8, one_of(4)), put(setup + 12, below(3)), put(setup + 16, 1 + 2 * below(2));
        put(setup + 28, below(2000)), put(setup + 32, below(2000)), put(setup + 36, cache), put(setup + 44, settings);
        put(setup + 48, any(m_textures));
        put8(0x82ABC870, below(2)), put8(0x82ABC83E, below(2));

        // What the device is believed to have: small numbers, as the states are.
        for (u32 at = 0; at < 12160; at += 4)
            put(cache + at, below(8));
        put(cache, m_device);
        for (u32 i = 0; i < 26; ++i)
            put(cache + 11872 + 4 * i, texture_or_none()), put8(cache + 12000 + i, below(2));

        for (u32 at = 0; at < 6048; at += 4)
            put(self + at, u32(m_random()));
        for (u32 i = 0; i < 26; ++i)
            put8(self + 8 * i, i);
        std::vector<u32> blocks, passes;
        for (u32 i = 0, n = 2 + below(8); i < n; ++i)
            blocks.push_back(block());
        for (u32 i = 0, n = 1 + below(5); i < n; ++i)
            passes.push_back(pass());
        put(self + 672, setup);
        const u32 count = below(6);
        put(self + 680, count);
        for (u32 i = 0; i < 6; ++i)
            put(self + 684 + 4 * i, any(blocks));
        values(self + 712), values(self + 896);
        put8(self + 717, 0), put8(self + 718, 0);
        put(self + 888, take(8 * 32)), put(self + 892, take(8 * 32));
        put8(self + 896 + 7, 41);
        for (u32 i = 0; i < 41; ++i)
            put8(self + 896 + 16 + i, i + 1);
        put(self + 896 + 8, 0xFFFFFFFFu), put(self + 896 + 12, 0xFFFFFFFFu);
        put(self + 1840, numbers(16));
        for (u32 i = 0; i < 7; ++i)
            put(self + 1844 + 4 * i, m_space.read_u32(setup + 8 + 4 * i));
        put(self + 1872, self + 712);
        put8(self + 6020, below(4)), put8(self + 6021, below(2));
        put(self + 6024, 1280u), put(self + 6028, 720u);

        const u32 draws = 1 + below(40), items = take(4 * draws);
        u32 before = 0;
        for (u32 i = 0; i < draws; ++i)
        {
            before = item(blocks, passes, before);
            put(items + 4 * i, before);
        }
        check(m_used < kEnd, "lists of draws: room for one");
        m_registers = call_context(m_pcr);
        m_registers.r1.u64 = m_stack;
        m_registers.r3.u64 = self;
        m_registers.r4.u64 = draws;
        m_registers.r5.u64 = items;
        m_registers.r6.u64 = below(3);
        m_registers.lr = 0x825B9480;
    }

    AppHost &m_host;
    std::remove_reference_t<decltype(std::declval<AppHost &>().space())> &m_space;
    const u32 m_pcr;
    render::Apart m_game, m_ours;
    u32 m_all = 0, m_used = 0, m_kept = 0, m_table = 0, m_device = 0, m_stack = 0;
    std::vector<u32> m_buffers, m_textures, m_programs;
    PPCContext m_registers{};
    int m_wrong = 0;
    u32 m_draws = 0;
    u64 m_bytes = 0;
    std::mt19937_64 m_random{u64(825 + more_cases())};
};

} // namespace draw_lists
// A new item of the interface's drawings on a stack that is full of old values: the game takes two bytes of it along,
// ours does not, and everything else is the same.
void test_interface_items(AppHost &host, u32 pcr)
{
    std::fprintf(stderr, "step: the interface's items\n");
    auto &space = host.space();
    constexpr u32 kRoom = 0x10000, kItemSize = 200, kLeast = 192, kNoFade = 193;
    const u32 room = space.system_heap_alloc(kRoom, 0x1000);
    const u32 list = room, ring = list + 28, blocks = room + 0x100, memory = room + 0x200, stack = room + kRoom - 0x100;
    // The thread's free blocks of memory, one of 224 bytes among them: the item takes that one. There is no heap here, so
    // the first bit at kHeapBegun says that it runs already.
    constexpr u32 kHeapBegun = 0x82CABEE4;
    const u32 threads_own = space.read_u32(pcr) + 28, threads_blocks = space.read_u32(threads_own);
    const u32 begun = space.read_u32(kHeapBegun);
    space.write_u32(kHeapBegun, begun | 1);
    auto make = [&](void (*fn)(PPCContext &, std::uint8_t *), u8 old) {
        std::memset(space.translate_virtual(room), old, kRoom);
        space.write_u32(threads_own, blocks);
        space.write_u32(blocks + 72, memory);
        space.write_u32(blocks + 148, 1);
        space.write_u32(memory, 0);
        space.write_u32(ring, ring); // no item yet: next and last are the list itself
        space.write_u32(ring + 4, ring);
        PPCContext ctx = call_context(pcr);
        ctx.r1.u64 = stack;
        ctx.r3.u64 = list;
        ctx.r4.u64 = 2;
        fn(ctx, host.virtual_base());
        space.write_u32(threads_own, threads_blocks);
        check(ctx.r1.u32 == stack && ctx.r3.u32 == memory + 16 && space.read_u32(ring + 4) == memory,
              "the new item is the list's last");
        const u8 *const at = space.translate_virtual(ctx.r3.u32);
        return std::vector<u8>(at, at + kItemSize);
    };
    for (const u8 old : {u8(0), u8(0x5A), u8(0xFF)})
    {
        std::vector<u8> theirs = make(__imp__sub_826AA248, old);
        const std::vector<u8> ours = make(sub_826AA248, old);
        check(theirs[kNoFade] == old, "the game's own item takes the stack's byte: " + hex(theirs[kNoFade]));
        check(ours[kLeast] == 0 && ours[kNoFade] == 0, "ours fades with the interface: " + hex(ours[kNoFade]));
        theirs[kLeast] = theirs[kNoFade] = 0;
        check(theirs == ours, "all the rest of the item is the game's");
    }
    space.write_u32(kHeapBegun, begun);
}

// The decoder of the game's sounds behind the mixer's own functions: a sound in three chunks, the last of them late, with
// a stand in for FFmpeg (port/platform/audio/sounds/tests/made_sound.h).
void test_sounds(AppHost &host, u32 pcr)
{
    std::fprintf(stderr, "step: the game's sounds\n");
    namespace made = bf::audio::sounds::made;
    static made::MadeFrames frames;
    static std::atomic<int> asked{0};
    static std::atomic<std::int64_t> gap_ms{0};
    bf::app::RebornAudio &audio = bf::app::reborn_audio();
    audio.sound_frames = []() -> bf::audio::sounds::FrameDecoders & { return frames; };
    audio.sound_work = [](std::int64_t) { ++asked; };
    audio.sound_gap = [](std::int64_t ms) { gap_ms = ms; };

    auto &space = host.space();
    constexpr u32 kChannels = 3, kFrames = 4, kRoom = 0x20000;
    const u32 room = space.system_heap_alloc(kRoom, 0x1000);
    space.zero(room, kRoom);
    const u32 stack = room + 0xFF00;
    auto call = [&](void (*fn)(PPCContext &, std::uint8_t *), std::initializer_list<u32> args) {
        PPCContext ctx = call_context(pcr);
        ctx.r1.u64 = stack;
        std::uint64_t *regs[] = {&ctx.r3.u64, &ctx.r4.u64, &ctx.r5.u64, &ctx.r6.u64,
                                 &ctx.r7.u64, &ctx.r8.u64, &ctx.r9.u64, &ctx.r10.u64};
        int at = 0;
        for (u32 value : args)
            *regs[at++] = value;
        fn(ctx, host.virtual_base());
        return ctx.r3.u32;
    };
    const u32 description = call(sub_821AFA10, {});
    check(space.read_u32(description + 20) == 0x45586D30, "the description of the sounds EXm0: " + hex(description));

    // A decoder object as 82183DF0 makes one.
    const u32 object = room;
    space.write_u32(object + 20, space.read_u32(description + 12));
    space.write_u32(object + 36, 256);
    space.write_u8(object + 46, kChannels);
    space.write_u8(object + 50, 20);
    check((call(sub_821AFC70, {object}) & 0xFF) == 1, "a decoder is made");
    const u32 second = room + 0x400;
    space.write_u8(second + 46, 1);
    check((call(sub_821AFC70, {second}) & 0xFF) == 1, "and another one");

    const u32 buffer = room + 0x800, floats = room + 0x1000, stride = 256;
    space.write_u32(buffer + 4, floats);
    space.write_u32(buffer + 12, stride);
    std::mt19937 random(1943);
    u32 to = room + 0x10000;
    const auto queue = [&](u32 first, u32 end, bool goes_on) {
        const made::MadeChunk chunk = made::make_chunk(random, (kChannels + 1) / 2, first, kFrames, 900);
        std::memcpy(space.translate_virtual(to), chunk.bytes.data(), chunk.bytes.size());
        const u32 at = to, table = to + ((u32(chunk.bytes.size()) + 15) & ~15u);
        std::memcpy(space.translate_virtual(table), chunk.seek_table.data(), chunk.seek_table.size());
        to = table + ((u32(chunk.seek_table.size()) + 15) & ~15u);
        return call(sub_82183A28, {object, at, end, goes_on, 0, table, 0, u32(chunk.bytes.size())});
    };
    // Asks for `count` samples in the mixer's way and says how many are not those of the frames from `first` on.
    const auto wrong = [&](u32 first, u32 from, u32 count, u32 silent_from) {
        u32 faults = 0;
        for (u32 done = 0; done < count;) {
            const u32 some = std::min<u32>(1 + u32(random()) % stride, count - done);
            faults += call(sub_82183B58, {object, buffer, some}) != some;
            for (u32 c = 0; c < kChannels; ++c)
                for (u32 i = 0; i < some; ++i) {
                    const u32 at = from + done + i, bits = space.read_u32(floats + (stride * c + i) * 4);
                    float value;
                    std::memcpy(&value, &bits, sizeof value);
                    const int step = at < silent_from ? made::made_step((c / 2) << 24 | (first + at / 512), c % 2, at % 512) : 0;
                    faults += value * 32768.0f != float(step);
                }
            done += some;
        }
        return std::to_string(faults) + " samples wrong";
    };
    constexpr u32 kBegins = kFrames * 512 - 384, kGoesOn = kFrames * 512;
    check(queue(0, kBegins, false) == 0 && queue(kFrames, kGoesOn, true) == 1, "two chunks are queued");
    std::string result = wrong(0, 192 + 384, kBegins, ~0u);
    check(result == "0 samples wrong", "the first chunk of a sound: " + result);
    result = wrong(kFrames, 192, kGoesOn, kGoesOn);
    check(result == "0 samples wrong", "the chunk behind it, which ends without its last 192: " + result);
    check(call(sub_82183B58, {object, buffer, 10}) == 0, "an empty queue gives no samples");
    check(gap_ms == 0, "no gap yet: " + std::to_string(gap_ms));
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    check(queue(2 * kFrames, kGoesOn - 200, true) == 2, "a late chunk is queued");
    result = wrong(2 * kFrames, 192, kGoesOn - 200, ~0u);
    check(result == "0 samples wrong", "the late chunk: " + result);
    check(gap_ms >= 80, "the gap is noted: " + std::to_string(gap_ms) + " ms");
    check(asked > 20, "the work is noted");
    check(frames.out == int(kChannels + 1) / 2, "one decoder for two channels: " + std::to_string(frames.out));
    call(sub_821AFE98, {object});
    call(sub_821AFE98, {second});
    check(frames.out == 0, "all are given back: " + std::to_string(frames.out));
}

// SDK 0.12's four delay calls through the router Reborn's layer is given (tasks T-0254, T-0261). A call the router
// does not forward takes the base class's default, made of sleep_us; on Windows that sleep of the loader takes a
// whole system tick (15.6 ms) for 1 ms, which the last check shows: then only the first of the sleeps can be short.
// Each sleep must last at least its time. The only upper limit is that one, on the third shortest of the sleeps,
// since a loaded PC wakes most of them late.
void test_delay(bf::platform::threads::Runtime &rt)
{
    std::fprintf(stderr, "step: delay\n");
    check(!rt.has_pending_user_apcs(), "delay: no user APC is pending");
    check(rt.scale_relative_ticks(-50000) == -50000, "delay: a relative time is not scaled");
    check(rt.scale_relative_ticks(0) == 0, "delay: a time of 0 stays 0");

#if defined(_WIN32)
    // On a PC with every processor busy a thread of normal priority wakes 10 ms late and more, and then the two kinds of
    // sleep look alike. So this thread is raised for the measurement.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
    long long all[21];
    bool each_long_enough = true;
    for (long long &took : all)
    {
        const auto start = std::chrono::steady_clock::now();
        rt.sleep_for_us(1000);
        took = elapsed_us(start);
        each_long_enough = each_long_enough && took >= 1000;
    }
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
#endif
    std::sort(std::begin(all), std::end(all));
    [[maybe_unused]] const long long third = all[2];
    check(each_long_enough, "delay: each of 21 sleep_for_us(1000) took at least 1000 us");

    const auto start = std::chrono::steady_clock::now();
    const bool alerted = rt.alertable_sleep_for_us(2000);
    const long long took = elapsed_us(start);
    check(!alerted, "delay: alertable_sleep_for_us(2000) was not alerted");
    check(took >= 2000, "delay: alertable_sleep_for_us(2000) took " + std::to_string(took) + " us");

    // A time of 0 is a yield on Windows and an empty sleep on Linux. The check is that it comes back.
    rt.sleep_for_us(0);
    check(true, "delay: sleep_for_us(0) returns");

#if defined(_WIN32)
    // Half a system tick: the router's high resolution sleep stays far under it, the default's whole tick over it.
    check(third < 8000, "delay: the third shortest of 21 sleep_for_us(1000) is under 8000 us, not a system tick: " +
                            std::to_string(third) + " us");
#endif
}

// The game ends itself: the app hears why, and the thread that asked never goes on.
std::atomic<int> g_end_reason{-1};

// Two threads that raise a number for each other. Then two threads that sleep on a number each, while a third number is raised:
// it wakes neither. All three lie at the start of a line of the cache, where GNU's library has one place for them all.
void test_waited_number()
{
    using bf::app::WaitedNumber;
    constexpr u64 kRounds = 100000, kRaised = 10000;
    {
        WaitedNumber there, back;
        std::thread other([&] {
            for (u64 at = 0; at < kRounds; ++at)
            {
                while (there.load() == at)
                    there.wait(at);
                back.store(at + 1);
            }
        });
        for (u64 at = 0; at < kRounds; ++at)
        {
            there.store(at + 1);
            while (back.load() == at)
                back.wait(at);
        }
        other.join();
        check(there.load() == kRounds && back.load() == kRounds, "a number that is waited for: no raise is missed");
    }
    {
        // The number stays, and what the sleeper waits by ends: the end of a match. The wake comes at any moment of its way
        // to bed.
        WaitedNumber still;
        std::atomic<u64> round{0}, seen{0};
        std::thread other([&] {
            for (u64 at = 0; at < kRounds; ++at)
            {
                while (round.load() == at)
                    still.wait(0, [&] { return round.load() == at; });
                seen.store(at + 1);
            }
        });
        u64 missed = 0;
        for (u64 at = 0; at < kRounds; ++at)
        {
            for (u64 i = 0; i < at % 64; ++i) // now sooner, now later
                (void)round.load();
            round.store(at + 1);
            still.wake();
            const auto since = std::chrono::steady_clock::now();
            for (u32 looks = 0; seen.load() == at; ++looks)
            {
                if (looks > 1000)
                    std::this_thread::yield();
                if (std::chrono::steady_clock::now() - since < std::chrono::seconds(5))
                    continue;
                ++missed;
                still.add_one(); // out of its bed, so that the test ends
                break;
            }
            if (missed)
                break;
        }
        if (missed) // the rounds that are left
        {
            round.store(~u64(0));
            still.add_one();
        }
        other.join();
        check(!missed, "a number that is waited for: no end is missed");
    }
    struct alignas(64) Line
    {
        WaitedNumber number;
    };
    Line lines[3];
    std::atomic<bool> stop{false};
    std::atomic<int> asleep{0};
    long woken[2] = {};
    std::thread sleepers[2];
    for (int i = 0; i < 2; ++i)
        sleepers[i] = std::thread([&, i] {
            const auto slept = [] {
#if defined(__linux__)
                rusage used{};
                getrusage(RUSAGE_THREAD, &used);
                return used.ru_nvcsw;
#else
                return 0L; // each number has a place of its own in Windows
#endif
            };
            const long before = slept();
            ++asleep;
            while (!stop.load())
                lines[1 + i].number.wait(0, [&] { return !stop.load(); });
            woken[i] = slept() - before;
        });
    while (asleep.load() < 2)
        std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    for (u64 at = 1; at <= kRaised; ++at)
    {
        lines[0].number.store(at);
        if (at % 16 == 0)
            std::this_thread::sleep_for(std::chrono::microseconds(50)); // time to wake up and to fall asleep again
    }
    stop.store(true);
    for (int i = 0; i < 2; ++i)
    {
        lines[1 + i].number.wake(); // the number stays 0
        sleepers[i].join();
        check(woken[i] < 20, "a number that is waited for: " + std::to_string(kRaised) + " raises of another one woke its sleeper " +
                                 std::to_string(woken[i]) + " times");
    }
}

void test_title_end(AppHost &host)
{
    std::printf("step: the title's end\n");
    host.terminate_title(); // the app's own end, from its own thread: nothing to tell
    check(g_end_reason.load() == -1, "the app's own end is not told to it");
    static std::atomic<bool> came_back{false};
    std::thread([&host] {
        host.end_title(rex::kernel::TitleExitReason::kBugCheck);
        came_back = true;
    }).detach();
    for (int i = 0; i < 200 && g_end_reason.load() < 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    check(g_end_reason.load() == static_cast<int>(rex::kernel::TitleExitReason::kBugCheck),
          "the app hears the reason of the game's end: " + std::to_string(g_end_reason.load()));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(!came_back.load(), "the thread that ended the game stays");
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2)
    {
        std::printf("usage: host_test <folder of default.xex>\n");
        return 2;
    }
    std::unique_ptr<bf::reborn::Host> made = bf::reborn::create_host();
    check(made != nullptr, "create_host");
    if (!made)
        return 1;
    AppHost &host = static_cast<AppHost &>(*made);
    check(AppHost::current() == &host, "the host of the process");

    bf::reborn::StartConfig config;
    config.game_root = argv[1];
    config.image = &PPCImageConfig;
    config.command_line = "-dedicated -level Levels/Test";
    config.title_ended = [](rex::kernel::TitleExitReason reason) { g_end_reason = static_cast<int>(reason); };
    check(host.setup(config) == 0, "setup");
    check(host.setup(config) != 0, "a second setup is refused");
    const u32 command = host.kernel()->variable(bf::loader::start::ordinal::kExLoadedCommandLine);
    check(command && std::string(reinterpret_cast<const char *>(host.space().translate_virtual(command))) ==
                         "\"default.xex\" -dedicated -level Levels/Test",
          "the game's command line has the words of the setting cl");
    check(files::file_system().mounted(), "the files group has the game's devices");

    check(host.load_image("game:\\no_such.xex") != 0, "a missing image");
    check(host.load_image("game:\\default.xex") == 0, "load_image");
    const bf::loader::LoadedModule *loaded = host.loaded();
    check(loaded && loaded->entry_point == 0x827D78B0, "the entry point");
    check(host.title_id() == 0x5841097E, "title_id: " + hex(host.title_id()));
    const bf::reborn::TitleData data = host.title_data();
    check(data.data && data.size > 4 && std::memcmp(data.data, "XDBF", 4) == 0,
          "title_data is the XDBF resource, " + std::to_string(data.size) + " bytes");
    check(host.kernel()->executable_module() != nullptr, "the executable module");

    bf::reborn::GuestThreadInfo main_info;
    check(host.prepare_main_thread(&main_info), "prepare_main_thread");
    check(!host.prepare_main_thread(nullptr), "only one main thread");
    check(main_info.context && main_info.handle >= 0xF8000004 && main_info.main, "the main thread's info");
    check(main_info.start_address == 0x827D78B0, "it starts at the entry: " + hex(main_info.start_address));
    check(main_info.name.rfind("Main XThread", 0) == 0, "its name: " + main_info.name);
    bool listed = false;
    for (const bf::reborn::GuestThreadInfo &info : host.guest_threads())
        listed = listed || (info.main && info.handle == main_info.handle);
    check(listed, "guest_threads lists the main thread");
    bf::platform::threads::Found thread;
    check(host.objects().find(main_info.handle, &thread) &&
              thread.type == bf::platform::threads::ObjectType::kThread && thread.raw_type == 12,
          "the layer finds the main thread");
    if (thread.token)
        host.objects().drop(thread);
    check(host.current_thread_id() == 0, "this host thread is no guest thread");

    const u32 pcr = main_info.context ? main_info.context->r13.u32 : 0;
    Scratch scratch(host);
    test_mounts(host, scratch, pcr);
    test_imports(host, scratch, pcr);
    test_sockets(host, scratch, pcr);
    Scratch more(host);
    test_reborn_mounts(host, more, pcr);
    test_backend_switch(host, more, pcr);
    test_thread_references(host, more, pcr);
    test_waited_number();
    test_job_wait_floor(host);
    test_long_frame_line();
    test_job_poll(host, pcr);
    test_job_threads(host, pcr);
    test_spin_lock(host, pcr);
    std::fprintf(stderr, "step: visibility\n");
    visibility::Test(host, pcr).run();
    std::fprintf(stderr, "step: occluders\n");
    occluders::Test(host, pcr).run();
    sound_filter::Test(host, pcr).run();
    {
        std::fprintf(stderr, "step: lists of draws\n");
        draw_lists::Test lists(host, pcr);
#if defined(_WIN32)
        lists.run();
        lists.run_kept();
#else
        std::printf("lists of draws: not compared, a call runs apart on Windows alone (port/app/src/bind_apart.h)\n");
#endif
    }
    test_interface_items(host, pcr);
    test_sounds(host, pcr);
    test_delay(host.objects());
    test_title_end(host);

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    std::fflush(stdout);
    // The main thread stays suspended; the process ends with it.
    std::_Exit(g_failed ? 1 : 0);
}
