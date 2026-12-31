// The files group's imports (task T-0038) on the host's guest space (task T-0166). The game's devices are
// mounted by AppHost::setup. NtClose and NtDuplicateObject are in bind_threads.cpp, the waits in bind_sync.cpp.
//
// What the files group forwards had ReXGlue's answer: cache: (which ReXGlue does not mount either) and a handle
// of another group. Such an open is answered "no such file" here and logged. The null device of the raw
// partitions (\Device\Harddisk0\Partition0, Cache0 and Cache1) is the files group's own since task T-0175:
// AppHost::setup adds it after the game's partitions.
#include <bf/app/app_host.h>
#include <bf/reborn/game_files.h>

#include <atomic>
#include <cstring>
#include <string>

#include <bf/runtime/log.h>

#include "bind_common.h"
#include "platform/core/files/files.h"
#include "platform/core/memory/native/mapped_space.h"
#include "platform/core/sync/sync_entries.h"
#include "renderer/sync/src/stood.h"

namespace
{

namespace files = bf::platform::files;
namespace mem = bf::platform::memory;
namespace sync = bf::platform::sync;
using bf::app::AppHost;
using bf::runtime::LogLevel;
using files::u32;
using files::u8;

// The ninth argument of a call: on the stack at r1 + 0x54 (the generated code's calling rule).
u32 stack_argument(PPCContext &ctx, u8 *base, int index)
{
    const u8 *p = base + ctx.r1.u32 + 0x54 + (index - 8) * 8;
    return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3];
}

class HostFiles final : public files::Runtime
{
public:
    explicit HostFiles(mem::MappedGuestSpace &space) : space_(space) {}

    u8 *translate(u32 address) override { return space_.translate_virtual(address); }

    // The checks of XFile::ReadInternal: no wrap, one kind of heap at both ends, one physical heap, and for a
    // physical heap both ends readable and writable. The physical heap is then written through its physical
    // address. ReXGlue asks the whole range's access (QueryRangeAccess); this asks each end's protection.
    u32 read_buffer(u32 address, u32 length, u8 **host) override
    {
        if (UINT32_MAX - address < length)
            return files::status::access_violation;
        const u32 high = address + length - 1;
        mem::Heap *start = space_.lookup_heap(address);
        mem::Heap *end = space_.lookup_heap(high);
        if (!start || !end)
            return files::status::access_violation;
        const bool physical = start->kind() == mem::HeapKind::Physical;
        if (physical != (end->kind() == mem::HeapKind::Physical) || (physical && start != end))
            return files::status::access_violation;
        if (!physical)
        {
            *host = space_.translate_virtual(address);
            return files::status::success;
        }
        constexpr u32 kReadWrite = mem::kProtectRead | mem::kProtectWrite;
        u32 first = 0, last = 0;
        if (!start->query_protect(address, &first) || !start->query_protect(high, &last) ||
            (first & kReadWrite) != kReadWrite || (last & kReadWrite) != kReadWrite)
            return files::status::access_violation;
        *host = space_.translate_physical(start->physical_address_of(address));
        return files::status::success;
    }

    // ReXGlue triggers the physical heap's watches here. This program watches no page (the render layer reads
    // what it needs), so nothing is left to do.
    void read_done(u32, u32) override {}

    bool is_event(u32 handle) override
    {
        if (!sync::is_our_handle(handle))
            return false;
        sync::Object *object = sync::dispatcher().lookup_handle(handle);
        return object && object->kind == sync::Kind::kEvent;
    }

    void set_event(u32 handle) override
    {
        if (sync::Object *object = sync::dispatcher().lookup_handle(handle))
            sync::dispatcher().event_set(object);
    }

    // The kernel state has no APCs yet (docs/loader-start.md, "What is left").
    void queue_apc(u32 routine, u32, u32, u32) override
    {
        static std::atomic<bool> told{false};
        if (!told.exchange(true))
            bf::runtime::log_message(LogLevel::warn, "files: an I/O APC to {:08X} is not delivered (no APCs yet)",
                                     {routine});
    }

private:
    mem::MappedGuestSpace &space_;
};

HostFiles &host_files()
{
    static HostFiles rt(AppHost::current()->space());
    return rt;
}

void answer(const char *import, const files::Answer &a, PPCContext &ctx, u32 detail)
{
    // A handle of no group: ReXGlue's table would not have it either.
    if (a.forward)
        bf::app::not_answered(import, ctx, files::status::invalid_handle, detail);
    else
        ctx.r3.u64 = a.status;
}

// The name of an open's object attributes {root, name, attributes}; the name is {u16 length, u16 size, u32 buffer}.
std::string open_path(u32 object_attributes)
{
    if (!object_attributes)
        return {};
    HostFiles &rt = host_files();
    const u8 *a = rt.translate(object_attributes);
    const u32 name = u32(a[4]) << 24 | u32(a[5]) << 16 | u32(a[6]) << 8 | a[7];
    if (!name)
        return {};
    const u8 *n = rt.translate(name);
    const u32 length = u32(n[0]) << 8 | n[1];
    const u32 buffer = u32(n[4]) << 24 | u32(n[5]) << 16 | u32(n[6]) << 8 | n[7];
    if (!buffer || length > 512)
        return {};
    return std::string(reinterpret_cast<const char *>(rt.translate(buffer)), length);
}

void answer_open(const char *import, const files::Answer &a, PPCContext &ctx, u32 object_attributes)
{
    if (!a.forward)
    {
        ctx.r3.u64 = a.status;
        // As the SDK, which answers both calls in one function. A failed status has its top bit set.
        if (a.status >> 31)
            bf::runtime::log_message(LogLevel::warn, "NtCreateFile failed path='{}' -> {:#x}",
                                     {open_path(object_attributes).c_str(), a.status});
        else
            bf::reborn::note_game_file();
        return;
    }
    bf::runtime::log_message(LogLevel::warn, "files: {} of '{}' has no device here",
                             {import, open_path(object_attributes).c_str()});
    bf::app::not_answered(import, ctx, files::status::no_such_file, object_attributes);
}

} // namespace

BF_APP_IMPORT(NtCreateFile)
{
    const bf::sync::StandsFor stands{bf::sync::StoodFor::kFile};
    const u32 attributes = ctx.r5.u32;
    answer_open("NtCreateFile",
                files::file_system().create_file(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                 ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32,
                                                 stack_argument(ctx, base, 8)),
                ctx, attributes);
}

BF_APP_IMPORT(NtOpenFile)
{
    const bf::sync::StandsFor stands{bf::sync::StoodFor::kFile};
    const u32 attributes = ctx.r5.u32;
    answer_open("NtOpenFile",
                files::file_system().open_file(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                               ctx.r7.u32),
                ctx, attributes);
}

BF_APP_IMPORT(NtReadFile)
{
    const bf::sync::StandsFor stands{bf::sync::StoodFor::kFile};
    answer("NtReadFile",
           files::file_system().read_file(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                          ctx.r8.u32, ctx.r9.u32, ctx.r10.u32),
           ctx, ctx.r3.u32);
}

BF_APP_IMPORT(NtReadFileScatter)
{
    const bf::sync::StandsFor stands{bf::sync::StoodFor::kFile};
    answer("NtReadFileScatter",
           files::file_system().read_file_scatter(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                  ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32),
           ctx, ctx.r3.u32);
}

BF_APP_IMPORT(NtWriteFile)
{
    const bf::sync::StandsFor stands{bf::sync::StoodFor::kFile};
    answer("NtWriteFile",
           files::file_system().write_file(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                           ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32),
           ctx, ctx.r3.u32);
}

BF_APP_IMPORT(NtQueryInformationFile)
{
    answer("NtQueryInformationFile",
           files::file_system().query_information_file(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                                                       ctx.r6.u32, ctx.r7.u32),
           ctx, ctx.r3.u32);
}

BF_APP_IMPORT(NtSetInformationFile)
{
    answer("NtSetInformationFile",
           files::file_system().set_information_file(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                     ctx.r7.u32),
           ctx, ctx.r3.u32);
}

BF_APP_IMPORT(NtQueryVolumeInformationFile)
{
    answer("NtQueryVolumeInformationFile",
           files::file_system().query_volume_information_file(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                                                              ctx.r6.u32, ctx.r7.u32),
           ctx, ctx.r3.u32);
}

BF_APP_IMPORT(NtQueryFullAttributesFile)
{
    const u32 attributes = ctx.r3.u32;
    answer_open("NtQueryFullAttributesFile",
                files::file_system().query_full_attributes_file(host_files(), ctx.r3.u32, ctx.r4.u32), ctx,
                attributes);
}

BF_APP_IMPORT(NtQueryDirectoryFile)
{
    answer("NtQueryDirectoryFile",
           files::file_system().query_directory_file(host_files(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                     ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32,
                                                     stack_argument(ctx, base, 8)),
           ctx, ctx.r3.u32);
}

BF_APP_IMPORT(NtFlushBuffersFile)
{
    answer("NtFlushBuffersFile", files::file_system().flush_buffers_file(host_files(), ctx.r3.u32, ctx.r4.u32), ctx,
           ctx.r3.u32);
}
