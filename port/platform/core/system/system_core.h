// Platform core, system group (task T-0173): native answers for imports that no other group of the platform
// answers, on guest memory in the Xbox byte order. No ReXGlue here. Each answer is ReXGlue's (the SDK copy's
// src/kernel/xboxkrnl, read only), oddities included; README.md lists where each one is and what is left.
//
// This file holds the first part: the string helpers of the runtime library and the entries ReXGlue only stubs.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace bf::platform::system {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// Guest memory: the host address is base plus the address.
struct Guest {
    u8 *base = nullptr;

    u8 *ptr(u32 address) const { return base + address; }
    u16 load16(u32 address) const
    {
        const u8 *p = ptr(address);
        return u16((p[0] << 8) | p[1]);
    }
    u32 load32(u32 address) const
    {
        const u8 *p = ptr(address);
        return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
    }
    void store16(u32 address, u16 value) const
    {
        u8 *p = ptr(address);
        p[0] = u8(value >> 8);
        p[1] = u8(value);
    }
    void store32(u32 address, u32 value) const
    {
        u8 *p = ptr(address);
        p[0] = u8(value >> 24);
        p[1] = u8(value >> 16);
        p[2] = u8(value >> 8);
        p[3] = u8(value);
    }
    const char *text(u32 address) const { return reinterpret_cast<const char *>(ptr(address)); }
};

// X_ANSI_STRING: length (u16), maximum length (u16), pointer (u32).
namespace ansi_string {
constexpr u32 length = 0x0;
constexpr u32 maximum_length = 0x2;
constexpr u32 pointer = 0x4;
constexpr u32 size = 0x8;
}  // namespace ansi_string

// RtlCompareStringN(string_1, length_1, string_2, length_2, case_insensitive) -> u32. A length of 0xFFFF is measured.
// The smaller of the two counts. The value is the host's strncmp or case blind compare, as a u32 (so it differs between
// platforms, as ReXGlue's does).
u32 rtl_compare_string_n(const Guest &g, u32 string_1, u32 length_1, u32 string_2, u32 length_2,
                         u32 case_insensitive);

// RtlInitAnsiString(destination, source). A source of 0 clears the three fields.
void rtl_init_ansi_string(const Guest &g, u32 destination, u32 source);

// RtlMultiByteToUnicodeN(destination, destination_bytes, written_ptr, source, source_bytes) -> 0. Each byte becomes
// one 16 bit unit (no code page). The count copied is min(destination_bytes / 2, source_bytes); written_ptr, when
// not 0, gets it in bytes.
u32 rtl_multi_byte_to_unicode_n(const Guest &g, u32 destination, u32 destination_bytes, u32 written_ptr,
                                u32 source, u32 source_bytes);

// RtlUnicodeToMultiByteN(destination, destination_bytes, written_ptr, source, source_bytes) -> 0. A unit below 256
// is that byte, any other '?'. The count is min(source_bytes / 2, destination_bytes); written_ptr, when not 0,
// gets it.
u32 rtl_unicode_to_multi_byte_n(const Guest &g, u32 destination, u32 destination_bytes, u32 written_ptr,
                                u32 source, u32 source_bytes);

// KeLockL2() -> 0 (ReXGlue's entry is a TODO that returns 0). KeUnlockL2 does nothing and leaves r3.
inline u32 ke_lock_l2() { return 0; }
// KiApcNormalRoutineNop(two arguments, unread) -> 0.
inline u32 ki_apc_normal_routine_nop() { return 0; }

// NT status codes these entries return (ReXGlue's rex/system/xtypes.h).
namespace status {
constexpr u32 success = 0x00000000;
constexpr u32 unsuccessful = 0xC0000001;
constexpr u32 invalid_handle = 0xC0000008;
constexpr u32 invalid_parameter = 0xC000000D;
constexpr u32 buffer_too_small = 0xC0000023;
constexpr u32 object_name_not_found = 0xC0000034;
constexpr u32 invalid_parameter_1 = 0xC00000EF;
constexpr u32 invalid_parameter_2 = 0xC00000F0;
constexpr u32 invalid_parameter_3 = 0xC00000F1;
constexpr u32 not_found = 0xC0000225;
constexpr u32 driver_entrypoint_not_found = 0xC0000263;
}  // namespace status

// Win32 results (X_ERROR_*), which some of these entries return in place of a status.
namespace error {
constexpr u32 success = 0x00000000;
constexpr u32 not_found = 0x00000490;
constexpr u32 function_failed = 0x0000065B;
}  // namespace error

// NtDeviceIoControlFile(handle, event, apc_routine, apc_context, io_status_block, io_control_code, input_buffer,
// input_buffer_length, output_buffer, output_buffer_length) -> status. ReXGlue answers two control codes for
// XMountUtilityDrive's cache: the drive geometry (0x70000: 0xFF000 / 512 sectors, then 512
// bytes a sector) and the partition information (0x74004: the offset 0, then the length 0xFF000, both 64 bit).
// A short output buffer gives buffer_too_small, any other code invalid_parameter. After a success the I/O status block,
// when there is one, holds the status and the bytes given. The handle, the event and the APC are not looked at: the only
// caller of the title's (0x827E3CF8) gives a file that it has just opened, no event and no APC.
constexpr u32 kIoctlDiskGetDriveGeometry = 0x70000;
constexpr u32 kIoctlDiskGetPartitionInfo = 0x74004;
constexpr u32 kUtilityCacheSize = 0xFF000;
u32 nt_device_io_control_file(const Guest &g, u32 io_status_block, u32 io_control_code, u32 output_buffer,
                              u32 output_buffer_length);

// The system heap of the memory group, for IoCreateDevice (ReXGlue's Memory::SystemHeapAlloc).
class GuestAllocator {
public:
    virtual ~GuestAllocator() = default;
    virtual u32 alloc(u32 size) = 0;
};

// IoCreateDevice(device_struct, r4, r5, r6, r7, out_struct) -> success. ReXGlue ignores the first five arguments.
// It allocates 0x24 bytes and clears them, allocates 0x1000 bytes more and stores that address at offset 0x18 of
// the first block, then stores the first block's address at out_struct. Both sizes are ReXGlue's guesses.
constexpr u32 kIoDeviceSize = 0x24;
constexpr u32 kIoDeviceHeaderSize = 0x1000;
constexpr u32 kIoDeviceHeaderOffset = 0x18;
u32 io_create_device(const Guest &g, GuestAllocator &allocator, u32 out_struct);

// IoDismountVolumeByFileHandle(handle), StfsCreateDevice(device_object, flags, out_device) and
// StfsControlDevice(device_object, control_code, ...): a warning each and success. StfsCreateDevice writes
// nothing to out_device.
inline u32 io_dismount_volume_by_file_handle() { return status::success; }
inline u32 stfs_create_device() { return status::success; }
inline u32 stfs_control_device() { return status::success; }

// What an answer does outside guest memory. The binding gives the real one (the runtime's log, a break into the
// debugger, the end of the process, the kernel state's threads), the tests one that records each call.
class Effects {
public:
    enum class Level { debug, info, warn, error };
    virtual ~Effects() = default;
    virtual void log(Level level, const std::string &text) = 0;
    // rex::debug::Break: __debugbreak on Windows; on Linux SIGTRAP, whose first one a handler swallows.
    virtual void debug_break() = 0;
    // rex::platform::IsDebuggerAttached.
    virtual bool debugger_attached() = 0;
    // The kernel state's ExitTitle: the app hears why the game ended itself. Returns only in a test.
    enum class TitleEnd { hard_exit, bug_check };
    virtual void end_title(TitleEnd reason) = 0;
    // XThread::set_name of the thread with this id (0xFFFFFFFF: the calling thread). false when there is none;
    // otherwise found_id gets the thread's id.
    virtual bool set_thread_name(u32 thread_id, const std::string &name, u32 *found_id) = 0;
};

// DbgBreakPoint: ReXGlue's entry is rex::debug::Break.
void dbg_break_point(Effects &effects);

// KeBugCheckEx(code, p1, p2, p3, p4): "*** STOP: ..." at the error level, stdout flushed, a break when a debugger is
// attached, then the end of the title, as SDK 0.12 of Reborn 0.4.8.12. SDK 0.10 broke always and then went on.
void ke_bug_check_ex(Effects &effects, u32 code, u32 param_1, u32 param_2, u32 param_3, u32 param_4);
// KeBugCheck(code): KeBugCheckEx(code, 0, 0, 0, 0).
void ke_bug_check(Effects &effects, u32 code);

// X_EXCEPTION_RECORD, 0x50 bytes.
namespace exception_record {
constexpr u32 code = 0x00;
constexpr u32 exception_flags = 0x04;
constexpr u32 exception_record = 0x08;
constexpr u32 exception_address = 0x0C;
constexpr u32 number_parameters = 0x10;
constexpr u32 information = 0x14;  // kExceptionParameters words
constexpr u32 size = 0x50;
}  // namespace exception_record
constexpr u32 kExceptionParameters = 15;
constexpr u32 kExceptionSetThreadName = 0x406D1388;  // the information is X_THREADNAME_INFO
constexpr u32 kExceptionCpp = 0xE06D7363;

// RtlRaiseException(record). The thread name exception names a thread, when its information is of the type 0x1000: the
// name has 256 bytes at most (a game may pass freed memory), those below 32 or above 127 become '?', and a name pointer
// of 0 only logs. A C++ exception and any other code break, as ReXGlue's entry does; it does no unwinding. Any other
// code is logged first, with its flags, its address and its parameters.
constexpr u32 kThreadNameInfoType = 0x1000;
constexpr u32 kMaxThreadName = 256;
void rtl_raise_exception(const Guest &g, Effects &effects, u32 record);

// HalReturnToFirmware(routine): an info line, then the end of the title. ReXGlue's check that routine is 1 is empty in
// its release build. SDK 0.10 ended the process.
void hal_return_to_firmware(Effects &effects, u32 routine);

// XeCryptSha(in_1, size_1, in_2, size_2, in_3, size_3, out, out_size): SHA1 of the inputs whose address and size
// are not 0, in order. min(20, out_size) bytes of the digest go to out.
void xe_crypt_sha(const Guest &g, u32 input_1, u32 size_1, u32 input_2, u32 size_2, u32 input_3, u32 size_3,
                  u32 output, u32 output_size);

// XeKeysConsolePrivateKeySign(hash, certificate): a fixed certificate of 0x1A8 bytes with no signature in it, and 1;
// 0 for an address of 0. XeKeysConsoleSignatureVerification(three addresses, unread) -> 1.
u32 xe_keys_console_private_key_sign(const Guest &g, u32 hash, u32 certificate);
inline u32 xe_keys_console_signature_verification() { return 1; }

// ExRegisterTitleTerminateNotification(registration, create). X_EX_TITLE_TERMINATE_REGISTRATION: the routine
// (0x0), the priority (0x4), a list entry (0x8). create adds the registration's address once, else it goes. SDK 0.12
// calls the routines when the title ends, the highest priority first. Ours ends the process instead (README.md, "The
// title's end"), so the list is only kept.
class TerminateNotifications {
public:
    void update(u32 registration, u32 create);
    std::vector<u32> list() const;

private:
    mutable std::mutex lock_;
    std::vector<u32> list_;
};

// ExGetXConfigSetting(category, setting, buffer, buffer_size, required_size_ptr) -> status. The category,
// setting and buffer size are 16 bit (only the low half of each register counts). ReXGlue answers two settings
// of the secured category and eleven of the user category; any other is a warning and an invalid parameter.
// language is the title's (StartConfig::language), country the setting user_country (103); the country is one
// byte. required_size_ptr, when not 0, always gets the size, 0 after an error.
u32 ex_get_xconfig_setting(const Guest &g, Effects &effects, u32 category, u32 setting, u32 buffer,
                           u32 buffer_size, u32 required_size_ptr, u32 language, u32 country);

// The links of the files group (FileSystem::add_link and remove_link).
class Links {
public:
    virtual ~Links() = default;
    virtual void add_link(const std::string &name, const std::string &target) = 0;
    virtual bool remove_link(const std::string &name) = 0;
};

// TranslateAnsiPath: the bytes of the X_ANSI_STRING (its length, not a terminator), trimmed of spaces, tabs,
// carriage returns and line feeds. An address of 0 or a length of 0 gives "".
std::string translate_ansi_path(const Guest &g, u32 ansi_string);

// ObCreateSymbolicLink(path, target): both canonicalized as guest paths, "\??\" taken off the front of the path
// (in that spelling only), the link added. Always success: ReXGlue's RegisterSymbolicLink cannot fail, and a
// name already there keeps its target.
u32 ob_create_symbolic_link(const Guest &g, Links &links, u32 path, u32 target);
// ObDeleteSymbolicLink(path): the path as ObCreateSymbolicLink takes it, the first link of that name without regard to
// case removed. unsuccessful when there is none.
u32 ob_delete_symbolic_link(const Guest &g, Links &links, u32 path);

// RtlNtStatusToDosError(status) -> a Win32 error. 0 and any status with bit 29 (a customer code) are given back
// as they are, 0x8007xxxx gives its low half, 0xDxxxxxxx counts as 0xCxxxxxxx. Then the kernel's table
// (dos_error_table.inc); a status it does not list gives its low half when it is 0xC001xxxx, else
// ERROR_MR_MID_NOT_FOUND (317). AppHost::dos_error (Reborn's Host::dos_error) asks this import too.
constexpr u32 kErrorMrMidNotFound = 317;
u32 rtl_nt_status_to_dos_error(u32 status);

// The executable's header (xex2_header): the magic, the module flags, the header size, a reserved word, the
// security info's offset, the count of optional headers, then each optional header as a key and a value.
namespace xex_header {
constexpr u32 security_offset = 0x10;
constexpr u32 header_count = 0x14;
constexpr u32 headers = 0x18;
constexpr u32 security_export_table = 0x160;  // in the security info
}  // namespace xex_header
constexpr u32 kXexHeaderSystemFlags = 0x00030000;
constexpr u32 kXexHeaderExportsByName = 0x00E10402;

// UserModule::GetOptHeader on the guest copy of a header: the value of the optional header with this key when the
// key's low byte is 0, the guest address of its value field when it is 1, else the header's address plus the
// value. false and 0 when the header has no such key.
bool xex_header_field(const Guest &g, u32 header, u32 key, u32 *value);

// RtlImageXexHeaderField(header, key) -> the field, 0 when the header has no such key.
u32 rtl_image_xex_header_field(const Guest &g, u32 header, u32 key);

// The loader data entry (X_LDR_DATA_TABLE_ENTRY) is the module handle (HMODULE) of the module entries.
namespace ldr_entry {
constexpr u32 load_count = 0x40;  // u16
constexpr u32 checksum = 0x48;    // the kernel object handle of the module, as ReXGlue stores it
}  // namespace ldr_entry

// A module of the kernel state, as these entries see it.
struct ModuleRef {
    u32 hmodule = 0;       // the loader data entry
    std::string path;      // "xe:\xam.xex", "\Device\Harddisk0\Partition1\default.xex"
    bool kernel = false;   // a kernel module (xboxkrnl.exe, xam.xex, xbdm.xex)
    u32 guest_header = 0;  // a user module: the guest copy of its header
    u32 base_address = 0;  // a user module: its image base
};

// The module's name: the last part of its path without the extension (XModule::name).
std::string module_name(const std::string &path);
// XModule::Matches: the last part of the path, the name or the whole path, without regard to case.
bool module_matches(const ModuleRef &module, std::string_view name);

// What the module entries need of the kernel state.
class ModuleHost {
public:
    virtual ~ModuleHost() = default;
    virtual bool executable(ModuleRef *out) = 0;
    virtual std::vector<ModuleRef> kernel_modules() = 0;
    virtual std::vector<ModuleRef> user_modules() = 0;
    // VirtualFileSystem::ResolvePath(name)->absolute_path(), "" when no file is there.
    virtual std::string resolve_path(const std::string &name) = 0;
    // The module object of a kernel handle (the object table), false when there is none.
    virtual bool by_handle(u32 handle, ModuleRef *out) = 0;
    // KernelModule::GetProcAddressByOrdinal: a variable's guest address, else a thunk for the native answer of the
    // function, 0 when there is neither. It logs as ReXGlue does.
    virtual u32 kernel_export(const ModuleRef &module, u16 ordinal, u32 caller) = 0;
    // UserModule's thunk: the guest address of a new thunk for the function at address when there is one,
    // else address.
    virtual u32 thunk_for(u32 address, u32 caller) = 0;
    // KernelState::LoadUserModule: the new module's handle, 0 when it cannot be loaded.
    virtual u32 load_user_module(const std::string &name) = 0;
    // KernelState::UnloadUserModule, after its last XexUnloadImage.
    virtual void unload_user_module(const ModuleRef &module) = 0;
};

// KernelState::GetModule(name): "" is the executable, "kernel32.dll" none, then the kernel modules, then the
// user modules against the resolved path. false when none matches.
bool get_module(ModuleHost &host, std::string_view name, ModuleRef *out);
// XModule::GetFromHModule: the module whose handle the loader data entry's checksum field holds.
bool module_from_hmodule(const Guest &g, ModuleHost &host, u32 hmodule, ModuleRef *out);

// XexCheckExecutablePrivilege(privilege) -> 1 when bit privilege of the executable's system flags is set, else 0
// (0 with no executable). The shift is taken modulo 32, as the host's shift instruction takes ReXGlue's.
u32 xex_check_executable_privilege(const Guest &g, ModuleHost &host, u32 privilege);

// XexGetModuleHandle(name, hmodule_ptr) -> success with the module's handle, or error not_found with 0. A name
// address of 0 is the executable.
u32 xex_get_module_handle(const Guest &g, ModuleHost &host, u32 name, u32 hmodule_ptr);

// XexLoadImage(name, flags, min_version, hmodule_ptr): a module already there gets one more load count; else
// LoadUserModule, whose new module gets one too. hmodule_ptr gets the handle (0 when none), the result is success or, as
// for a file that is not there, object_name_not_found. The caller holds the global lock, as ReXGlue's entry does for the
// count.
u32 xex_load_image(const Guest &g, ModuleHost &host, u32 name, u32 hmodule_ptr);

// XexUnloadImage(hmodule): invalid_handle for no module, success for a kernel module, else one load count less,
// and the module goes at 0. The caller holds the global lock.
u32 xex_unload_image(const Guest &g, ModuleHost &host, u32 hmodule);

// XexModule::GetProcAddress of a user module: by ordinal through the xex export table of the security info (or the
// PE export directory when there is no table), by name through the PE export directory.
u32 user_proc_address(const Guest &g, Effects &effects, const ModuleRef &module, u16 ordinal);
u32 user_proc_address_by_name(const Guest &g, const ModuleRef &module, std::string_view name);

// XexGetProcedureAddress(hmodule, ordinal, out_ptr) with the caller's link register: an hmodule of 0 is the
// executable; an ordinal above 0xFFFF is the address of a name. invalid_handle for no module; else out_ptr gets
// the address and the result is success, or out_ptr gets 0 and the result is driver_entrypoint_not_found with a
// warning.
u32 xex_get_procedure_address(const Guest &g, Effects &effects, ModuleHost &host, u32 hmodule, u32 ordinal,
                              u32 out_ptr, u32 caller);

// The guest's printf: ReXGlue's format engine (rex/system/format.h, format_core) for narrow text, as DbgPrint,
// sprintf, _snprintf and _vsnprintf use it. Each argument is a 64 bit slot.
class FormatArgs {
public:
    virtual ~FormatArgs() = default;
    virtual u64 get64() = 0;
    u32 get32() { return u32(get64()); }
};

// StackArgList: the arguments after the fixed ones, from r3 to r10 (index 0 to 7), then from the stack, a big
// endian 64 bit value at r1 + 0x54 + (index - 8) * 8.
class StackArgs final : public FormatArgs {
public:
    StackArgs(const Guest &g, const u64 (&registers)[8], u32 r1, int first_index);
    u64 get64() override;

private:
    const Guest &g_;
    u64 registers_[8];
    u32 r1_;
    int index_;
};

// ArrayArgList: a guest va_list, one big endian 64 bit value every 8 bytes from its address.
class ArrayArgs final : public FormatArgs {
public:
    ArrayArgs(const Guest &g, u32 address) : g_(g), address_(address) {}
    u64 get64() override;

private:
    const Guest &g_;
    u32 address_;
    u32 index_ = 0;
};

// format_core with narrow text: the text of the guest format at format_address goes to out; the result is its
// length, or -1 for a format that ends inside a conversion or for a character above 0xFF (a wide one). A character
// that is no conversion is put as it is; %Z is a counted string; a string of address 0 is "(null)".
std::int32_t format_guest(const Guest &g, u32 format_address, FormatArgs &args, std::string *out);

// DbgPrint(format, ...): the text without trailing white space, logged at the info level as "DbgPrint: <text>"
// when it is not empty. Returns 0, also for a format address of 0.
u32 dbg_print(const Guest &g, Effects &effects, u32 format, FormatArgs &args);

// The results are int32 values; the binding gives r3 their sign extension, as ReXGlue does.
// sprintf(buffer, format, ...): -1 for a buffer or format address of 0. A result of 0 or less leaves "".
std::int32_t crt_sprintf(const Guest &g, u32 buffer, u32 format, FormatArgs &args);
// _snprintf(buffer, count, format, ...): -1 for an address of 0 or a count of 0 or less (as int32). A text longer
// than count fills the buffer without a terminator and gives -1; a text of exactly count has no terminator.
std::int32_t crt_snprintf(const Guest &g, u32 buffer, u32 count, u32 format, FormatArgs &args);
// _vsnprintf(buffer, count, format, va_list): the same, except that a text longer than count gives its length,
// not -1 (ReXGlue's entry does not set it).
std::int32_t crt_vsnprintf(const Guest &g, u32 buffer, u32 count, u32 format, FormatArgs &args);

// The imports ReXGlue answers with a stub: a warning and r3 left as it was. REX_EXPORT_STUB for the first eight,
// an entry that only warns for the last three. The binding answers each so.
inline constexpr const char *kStubs[] = {
    "RtlUpcaseUnicodeChar", "IoCheckShareAccess", "IoCompleteRequest", "IoDeleteDevice", "IoDismountVolume",
    "IoInvalidDeviceRequest", "IoRemoveShareAccess", "IoSetShareAccess",
    "RtlCaptureContext", "RtlUnwind", "__C_specific_handler",
};

}  // namespace bf::platform::system
