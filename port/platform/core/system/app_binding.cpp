// Platform core, system group (task T-0173): its imports bound in the build with no ReXGlue (task T-0166's rule,
// port/app/src/bindings.h): each is a function bf_app_imp_<Name>. port/app/build/app_build.py links this file
// once it is on its PLATFORM list (proposal swarm/proposed/T-0173-1.md); until then the names stay open there.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <intrin.h>
#else
#include <csignal>
#endif

#include <bf/runtime/dispatch.h>
#include <bf/runtime/function.h>
#include <bf/runtime/log.h>

#include <bf/app/app_host.h>
#include <bf/reborn/settings.h>

#include "app/src/bind_common.h"
#include "platform/core/files/files.h"
#include "platform/core/files/guest_path.h"
#include "platform/core/memory/native/mapped_space.h"
#include "platform/core/system/system_core.h"

// ReXGlue's setting user_country (its xam_locale.cpp defined it; nothing of Reborn's does, so it is defined here with
// ReXGlue's default).
REXCVAR_DEFINE_UINT32(user_country, 103, "Kernel", "User's country ID");

namespace {

namespace sy = bf::platform::system;

sy::Guest guest(std::uint8_t *base)
{
    return sy::Guest{base};
}

// ReXGlue's REX_STUB and its entries that only warn: a warning on every call, r3 as it was.
void stub(const char *name)
{
    bf::runtime::log_message(bf::runtime::LogLevel::warn, "{} STUB", {name});
}

// An argument after the eighth: on the stack at r1 + 0x54, eight bytes a slot (the generated code's calling rule,
// as port/app/src/bind_files.cpp reads the ninth argument of NtCreateFile).
std::uint32_t stack_word(PPCContext &ctx, std::uint8_t *base, int index)
{
    const std::uint8_t *p = base + ctx.r1.u32 + 0x54 + (index - 8) * 8;
    return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3];
}

// Memory::SystemHeapAlloc with its default alignment (0x20), as port/app/src/bind_audio.cpp calls it.
class SystemHeap final : public sy::GuestAllocator
{
public:
    std::uint32_t alloc(std::uint32_t size) override
    {
        return bf::app::AppHost::current()->guest_space().system_heap_alloc(size, 0x20);
    }
};

namespace start = bf::loader::start;

// The effects of the answers in the running build.
class HostEffects final : public sy::Effects
{
public:
    void log(Level level, const std::string &text) override
    {
        bf::runtime::LogLevel to = bf::runtime::LogLevel::debug;
        if (level == Level::info)
            to = bf::runtime::LogLevel::info;
        else if (level == Level::warn)
            to = bf::runtime::LogLevel::warn;
        else if (level == Level::error)
            to = bf::runtime::LogLevel::error;
        bf::runtime::log_message(to, "{}", {std::string_view(text)});
    }

    // rex::debug::Break of ReXGlue's dbg_win.cpp and dbg_posix.cpp.
    void debug_break() override
    {
#if defined(_WIN32)
        __debugbreak();
#else
        static std::once_flag flag;
        std::call_once(flag, [] {
            // The first SIGTRAP is caught and puts back the default action, so a second one ends the process.
            std::signal(SIGTRAP, [](int) { std::signal(SIGTRAP, SIG_DFL); });
        });
        std::raise(SIGTRAP);
#endif
    }

    // rex::platform::IsDebuggerAttached of ReXGlue's platform_win.cpp and platform_posix.cpp.
    bool debugger_attached() override
    {
#if defined(_WIN32)
        return IsDebuggerPresent() != 0;
#else
        std::ifstream status("/proc/self/status");
        for (std::string line; std::getline(status, line);)
            if (line.rfind("TracerPid:", 0) == 0)
                return std::strtol(line.c_str() + 10, nullptr, 10) != 0;
        return false;
#endif
    }

    void end_title(TitleEnd reason) override
    {
        using Reason = rex::kernel::TitleExitReason;
        bf::app::AppHost::current()->end_title(reason == TitleEnd::bug_check ? Reason::kBugCheck : Reason::kHardExit);
    }

    // KernelState::GetThreadByID, or XThread::GetCurrentThread for 0xFFFFFFFF. ReXGlue's table of threads by
    // id holds every registered thread; here a thread is found through the object table, as AppHost's
    // guest_threads finds them.
    bool set_thread_name(std::uint32_t thread_id, const std::string &name, std::uint32_t *found_id) override
    {
        if (thread_id == 0xFFFFFFFFu)
        {
            start::Thread *thread = start::Thread::current();
            if (!thread)
                return false;
            thread->set_name(name);
            *found_id = thread->thread_id();
            return true;
        }
        bf::app::AppHost *host = bf::app::AppHost::current();
        start::KernelState *kernel = host ? host->kernel() : nullptr;
        if (!kernel)
            return false;
        bool found = false;
        for (start::Object *object : kernel->all_objects())
        {
            if (!found && object->kind() == start::Object::Kind::Thread)
            {
                auto *thread = static_cast<start::Thread *>(object);
                if (thread->thread_id() == thread_id)
                {
                    thread->set_name(name);
                    *found_id = thread->thread_id();
                    found = true;
                }
            }
            object->release();
        }
        return found;
    }
};

HostEffects &effects()
{
    static HostEffects instance;
    return instance;
}

// The links of the files group.
class FileLinks final : public sy::Links
{
public:
    void add_link(const std::string &name, const std::string &target) override
    {
        bf::platform::files::file_system().add_link(name, target);
    }
    bool remove_link(const std::string &name) override
    {
        return bf::platform::files::file_system().remove_link(name);
    }
};

sy::TerminateNotifications &terminate_notifications()
{
    static sy::TerminateNotifications list;
    return list;
}

// Exports of xam.xex the title asks by ordinal (XexGetProcedureAddress) but does not import, so no import thunk
// of it holds their answer. ReXGlue's xam_party.cpp and xam_ui.cpp answer them; these are the same answers.
void xam_party_get_user_list(PPCContext &ctx, std::uint8_t *)
{
    // ReXGlue's comment: a code another title needs to skip loading party data.
    ctx.r3.u64 = 0x807D0003;
}

void xam_function_failed(PPCContext &ctx, std::uint8_t *)
{
    ctx.r3.u64 = sy::error::function_failed;
}

struct ProcedureExport
{
    const char *library;
    std::uint16_t ordinal;
    const char *name;
    PPCFunc *function;
};

// 0x82511ED0 of the title asks these of xam.xex (2815, 2816, 2827, 2832, 773 and 779).
constexpr ProcedureExport kProcedureExports[] = {
    {"xam.xex", 0x0305, "XamShowPartyUI", xam_function_failed},
    {"xam.xex", 0x030B, "XamShowCommunitySessionsUI", xam_function_failed},
    {"xam.xex", 0x0AFF, "XamPartyGetUserList", xam_party_get_user_list},
    {"xam.xex", 0x0B00, "XamPartySendGameInvites", xam_function_failed},
    {"xam.xex", 0x0B0B, "XamPartySetCustomData", xam_function_failed},
    {"xam.xex", 0x0B10, "XamPartyGetBandwidth", xam_function_failed},
};

// The modules of the kernel state of T-0165.
class HostModules final : public sy::ModuleHost
{
public:
    HostModules()
    {
        host_ = bf::app::AppHost::current();
        kernel_ = host_ ? host_->kernel() : nullptr;
    }

    bool executable(sy::ModuleRef *out) override
    {
        start::Module *module = kernel_ ? kernel_->executable_module() : nullptr;
        const bf::loader::LoadedModule *loaded = host_ ? host_->loaded() : nullptr;
        if (!module || !loaded)
            return false;
        out->hmodule = module->ldr_entry() ? module->ldr_entry() : loaded->ldr_entry;
        out->path = module->path();
        out->kernel = false;
        out->guest_header = loaded->guest_header;
        out->base_address = loaded->base_address;
        return true;
    }

    std::vector<sy::ModuleRef> kernel_modules() override
    {
        std::vector<sy::ModuleRef> out;
        if (!kernel_)
            return out;
        for (start::Module *module : kernel_->kernel_modules())
        {
            sy::ModuleRef ref;
            ref.hmodule = module->ldr_entry();
            ref.path = module->path();
            ref.kernel = true;
            out.push_back(ref);
        }
        return out;
    }

    // Only the executable: this host loads no other user module.
    std::vector<sy::ModuleRef> user_modules() override
    {
        std::vector<sy::ModuleRef> out;
        sy::ModuleRef ref;
        if (executable(&ref))
            out.push_back(ref);
        return out;
    }

    // ReXGlue's ResolvePath gives the device path of a file that is there. Here the links of the game (game:,
    // d:, update:) are followed as AppHost::load_image follows them for the executable.
    std::string resolve_path(const std::string &name) override
    {
        if (!host_)
            return std::string();
        const std::filesystem::path path = host_->host_path(name);
        std::error_code error;
        if (path.empty() || !std::filesystem::exists(path, error))
            return std::string();
        return bf::app::AppHost::device_path(name);
    }

    bool by_handle(std::uint32_t handle, sy::ModuleRef *out) override
    {
        if (!kernel_)
            return false;
        start::Object *object = kernel_->lookup(handle);
        if (!object)
            return false;
        bool found = false;
        if (object->kind() == start::Object::Kind::Module)
        {
            auto *module = static_cast<start::Module *>(object);
            if (module == kernel_->executable_module())
            {
                found = executable(out);
            }
            else
            {
                out->hmodule = module->ldr_entry();
                out->path = module->path();
                out->kernel = true;
                out->guest_header = 0;
                out->base_address = 0;
                found = true;
            }
        }
        object->release();
        return found;
    }

    // KernelModule::GetProcAddressByOrdinal. A variable of the kernel state gives its address. A function gives
    // a thunk to its native answer, one for each module and ordinal: an import of the title is answered by its
    // import thunk's function, the six exports above by theirs. ReXGlue knows every export of its tables by name
    // and finds any native answer of that name; here an ordinal of neither kind is not found.
    std::uint32_t kernel_export(const sy::ModuleRef &module, std::uint16_t ordinal, std::uint32_t caller) override
    {
        (void)caller;  // ReXGlue keys its cache by the caller's module; this process has one module.
        const std::string library = bf::platform::files::find_name(module.path);
        const std::string name = sy::module_name(module.path);
        std::uint32_t address = 0;
        if (kernel_ && kernel_->find(library, ordinal, &address))
        {
            bf::runtime::log_message(bf::runtime::LogLevel::debug,
                                     "GetProcAddressByOrdinal: ({:04X}) -> variable at {:08X}", {ordinal, address});
            return address;
        }
        std::lock_guard<std::mutex> hold(thunk_lock());
        for (const CachedThunk &cached : thunk_cache())
            if (cached.hmodule == module.hmodule && cached.ordinal == ordinal)
                return cached.thunk;
        PPCFunc *function = nullptr;
        bf::runtime::FunctionTable *table = bf::runtime::FunctionTable::current();
        const bf::loader::LoadedModule *loaded = host_ ? host_->loaded() : nullptr;
        if (table && loaded)
        {
            for (const bf::loader::ImportRecord &record : loaded->imports)
            {
                if (record.thunk && record.ordinal == ordinal && record.library.size() == library.size() &&
                    bf::platform::files::equal_case(record.library, library))
                {
                    function = table->get(record.address);
                    break;
                }
            }
        }
        if (!function)
        {
            for (const ProcedureExport &e : kProcedureExports)
                if (e.ordinal == ordinal && library == e.library)
                    function = e.function;
        }
        if (!function)
        {
            bf::runtime::log_message(bf::runtime::LogLevel::debug, "GetProcAddressByOrdinal: ordinal {:04X} not found in {}",
                                     {ordinal, std::string_view(name)});
            return 0;
        }
        const std::uint32_t thunk = table ? table->allocate_thunk(function) : 0;
        if (thunk)
            thunk_cache().push_back({module.hmodule, ordinal, thunk});
        return thunk;
    }

    // UserModule::GetProcAddressByOrdinal's AllocateThunk for the function at a guest address.
    std::uint32_t thunk_for(std::uint32_t address, std::uint32_t caller) override
    {
        (void)caller;
        bf::runtime::FunctionTable *table = bf::runtime::FunctionTable::current();
        PPCFunc *function = table ? table->get(address) : nullptr;
        if (!function)
            return address;
        return table->allocate_thunk(function);
    }

    // This host has no loader for a second image (docs/app.md): the module is not loaded, as when ReXGlue finds
    // no file for it.
    std::uint32_t load_user_module(const std::string &name) override
    {
        bf::runtime::log_message(bf::runtime::LogLevel::warn, "XexLoadImage: {} is not loaded (no second module)",
                                 {std::string_view(name)});
        return 0;
    }

    // Only the executable can reach a count of 0 here; it stays loaded.
    void unload_user_module(const sy::ModuleRef &module) override
    {
        bf::runtime::log_message(bf::runtime::LogLevel::warn, "XexUnloadImage: {} stays loaded",
                                 {std::string_view(module.path)});
    }

private:
    static std::mutex &thunk_lock()
    {
        static std::mutex lock;
        return lock;
    }
    struct CachedThunk
    {
        std::uint32_t hmodule;
        std::uint16_t ordinal;
        std::uint32_t thunk;
    };
    static std::vector<CachedThunk> &thunk_cache()
    {
        static std::vector<CachedThunk> cache;
        return cache;
    }

    bf::app::AppHost *host_ = nullptr;
    start::KernelState *kernel_ = nullptr;
};

} // namespace

BF_APP_IMPORT(RtlCompareStringN)
{
    ctx.r3.u64 = sy::rtl_compare_string_n(guest(base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

BF_APP_IMPORT(RtlInitAnsiString)
{
    sy::rtl_init_ansi_string(guest(base), ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(RtlMultiByteToUnicodeN)
{
    ctx.r3.u64 = sy::rtl_multi_byte_to_unicode_n(guest(base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                 ctx.r7.u32);
}

BF_APP_IMPORT(RtlUnicodeToMultiByteN)
{
    ctx.r3.u64 = sy::rtl_unicode_to_multi_byte_n(guest(base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                 ctx.r7.u32);
}

BF_APP_IMPORT(KeLockL2)
{
    ctx.r3.u64 = sy::ke_lock_l2();
}

// ReXGlue's entry is empty: r3 as it was.
BF_APP_IMPORT(KeUnlockL2) {}

BF_APP_IMPORT(KiApcNormalRoutineNop)
{
    ctx.r3.u64 = sy::ki_apc_normal_routine_nop();
}

// The output buffer and its length are the ninth and tenth arguments. ReXGlue logs an unknown control code at the
// debug level.
BF_APP_IMPORT(NtDeviceIoControlFile)
{
    const std::uint32_t code = ctx.r8.u32;
    const std::uint32_t result = sy::nt_device_io_control_file(guest(base), ctx.r7.u32, code, stack_word(ctx, base, 8),
                                                               stack_word(ctx, base, 9));
    if (result == sy::status::invalid_parameter)
        bf::runtime::log_message(bf::runtime::LogLevel::debug, "NtDeviceIoControlFile(0x{:X}) - unhandled IOCTL!",
                                 {code});
    ctx.r3.u64 = result;
}

// out_struct is the sixth argument.
BF_APP_IMPORT(IoCreateDevice)
{
    SystemHeap heap;
    ctx.r3.u64 = sy::io_create_device(guest(base), heap, ctx.r8.u32);
}

BF_APP_IMPORT(IoDismountVolumeByFileHandle)
{
    bf::runtime::log_message(bf::runtime::LogLevel::warn, "IoDismountVolumeByFileHandle({:#x}) - stub",
                             {ctx.r3.u32});
    ctx.r3.u64 = sy::io_dismount_volume_by_file_handle();
}

BF_APP_IMPORT(StfsCreateDevice)
{
    bf::runtime::log_message(bf::runtime::LogLevel::warn, "StfsCreateDevice - stub", {});
    ctx.r3.u64 = sy::stfs_create_device();
}

BF_APP_IMPORT(StfsControlDevice)
{
    bf::runtime::log_message(bf::runtime::LogLevel::warn, "StfsControlDevice({:#x}) - stub", {ctx.r4.u32});
    ctx.r3.u64 = sy::stfs_control_device();
}

// AppHost::dos_error (Reborn's Host::dos_error) reaches this answer by its name.
BF_APP_IMPORT(RtlNtStatusToDosError)
{
    ctx.r3.u64 = sy::rtl_nt_status_to_dos_error(ctx.r3.u32);
}

BF_APP_IMPORT(DbgBreakPoint)
{
    sy::dbg_break_point(effects());
}

BF_APP_IMPORT(KeBugCheckEx)
{
    sy::ke_bug_check_ex(effects(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

BF_APP_IMPORT(KeBugCheck)
{
    sy::ke_bug_check(effects(), ctx.r3.u32);
}

BF_APP_IMPORT(RtlRaiseException)
{
    sy::rtl_raise_exception(guest(base), effects(), ctx.r3.u32);
}

BF_APP_IMPORT(HalReturnToFirmware)
{
    sy::hal_return_to_firmware(effects(), ctx.r3.u32);
}

BF_APP_IMPORT(XeCryptSha)
{
    sy::xe_crypt_sha(guest(base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32,
                     ctx.r10.u32);
}

BF_APP_IMPORT(XeKeysConsolePrivateKeySign)
{
    ctx.r3.u64 = sy::xe_keys_console_private_key_sign(guest(base), ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(XeKeysConsoleSignatureVerification)
{
    ctx.r3.u64 = sy::xe_keys_console_signature_verification();
}

BF_APP_IMPORT(ExRegisterTitleTerminateNotification)
{
    (void)base;
    terminate_notifications().update(ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(ExGetXConfigSetting)
{
    ctx.r3.u64 = sy::ex_get_xconfig_setting(guest(base), effects(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                            ctx.r7.u32, bf::app::AppHost::current()->config().language,
                                            REXCVAR_GET(user_country));
}

BF_APP_IMPORT(ObCreateSymbolicLink)
{
    FileLinks links;
    ctx.r3.u64 = sy::ob_create_symbolic_link(guest(base), links, ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(ObDeleteSymbolicLink)
{
    FileLinks links;
    ctx.r3.u64 = sy::ob_delete_symbolic_link(guest(base), links, ctx.r3.u32);
}

// The header is a guest address (the loader data entry's xex_header_base, or another copy).
BF_APP_IMPORT(RtlImageXexHeaderField)
{
    ctx.r3.u64 = sy::rtl_image_xex_header_field(guest(base), ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(XexCheckExecutablePrivilege)
{
    HostModules modules;
    ctx.r3.u64 = sy::xex_check_executable_privilege(guest(base), modules, ctx.r3.u32);
}

BF_APP_IMPORT(XexGetModuleHandle)
{
    HostModules modules;
    ctx.r3.u64 = sy::xex_get_module_handle(guest(base), modules, ctx.r3.u32, ctx.r4.u32);
}

// hmodule_ptr is the fourth argument. ReXGlue counts under its global lock.
BF_APP_IMPORT(XexLoadImage)
{
    HostModules modules;
    std::lock_guard<std::recursive_mutex> hold(bf::runtime::global_lock());
    ctx.r3.u64 = sy::xex_load_image(guest(base), modules, ctx.r3.u32, ctx.r6.u32);
}

BF_APP_IMPORT(XexUnloadImage)
{
    HostModules modules;
    std::lock_guard<std::recursive_mutex> hold(bf::runtime::global_lock());
    ctx.r3.u64 = sy::xex_unload_image(guest(base), modules, ctx.r3.u32);
}

// The caller is the guest link register, as ReXGlue reads it from the thread's context.
BF_APP_IMPORT(XexGetProcedureAddress)
{
    HostModules modules;
    ctx.r3.u64 = sy::xex_get_procedure_address(guest(base), effects(), modules, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                                               std::uint32_t(ctx.lr));
}

// The guest's printf (ReXGlue's raw hooks of xboxkrnl_strings.cpp). The variadic arguments follow the fixed ones
// in r3 to r10, then on the stack; the results are int32 values, sign extended into r3.
namespace
{

struct Registers
{
    std::uint64_t values[8];
    explicit Registers(const PPCContext &ctx)
        : values{ctx.r3.u64, ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64}
    {
    }
};

std::uint64_t sign_extended(std::int32_t value)
{
    return std::uint64_t(std::int64_t(value));
}

} // namespace

BF_APP_IMPORT(DbgPrint)
{
    const sy::Guest g = guest(base);
    const Registers registers(ctx);
    sy::StackArgs args(g, registers.values, ctx.r1.u32, 1);
    ctx.r3.u64 = sy::dbg_print(g, effects(), ctx.r3.u32, args);
}

BF_APP_IMPORT(sprintf)
{
    const sy::Guest g = guest(base);
    const Registers registers(ctx);
    sy::StackArgs args(g, registers.values, ctx.r1.u32, 2);
    ctx.r3.u64 = sign_extended(sy::crt_sprintf(g, ctx.r3.u32, ctx.r4.u32, args));
}

BF_APP_IMPORT(_snprintf)
{
    const sy::Guest g = guest(base);
    const Registers registers(ctx);
    sy::StackArgs args(g, registers.values, ctx.r1.u32, 3);
    ctx.r3.u64 = sign_extended(sy::crt_snprintf(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, args));
}

// The va_list is the fourth argument.
BF_APP_IMPORT(_vsnprintf)
{
    const sy::Guest g = guest(base);
    sy::ArrayArgs args(g, ctx.r6.u32);
    ctx.r3.u64 = sign_extended(sy::crt_vsnprintf(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, args));
}

#define BF_SYSTEM_STUB(Name) \
    BF_APP_IMPORT(Name)      \
    {                        \
        stub(#Name);         \
    }

BF_SYSTEM_STUB(RtlUpcaseUnicodeChar)
BF_SYSTEM_STUB(IoCheckShareAccess)
BF_SYSTEM_STUB(IoCompleteRequest)
BF_SYSTEM_STUB(IoDeleteDevice)
BF_SYSTEM_STUB(IoDismountVolume)
BF_SYSTEM_STUB(IoInvalidDeviceRequest)
BF_SYSTEM_STUB(IoRemoveShareAccess)
BF_SYSTEM_STUB(IoSetShareAccess)
BF_SYSTEM_STUB(RtlCaptureContext)
BF_SYSTEM_STUB(RtlUnwind)
BF_SYSTEM_STUB(__C_specific_handler)
