// Platform core, system group (task T-0173): the answers of system_core.h.

#include "system_core.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "loader/src/crypto.h"
#include "platform/core/files/guest_path.h"

#if defined(_WIN32)
#include <string.h>
#else
#include <strings.h>
#endif

namespace bf::platform::system {

namespace {

// rex::string::compare_case_n: the host's case blind compare of at most count bytes.
int compare_case_n(const char *a, const char *b, std::size_t count)
{
#if defined(_WIN32)
    return _strnicmp(a, b, count);
#else
    return strncasecmp(a, b, count);
#endif
}

struct DosError {
    u32 status;
    u32 error;
};

constexpr DosError kDosErrors[] = {
#include "dos_error_table.inc"
};

}  // namespace

u32 rtl_compare_string_n(const Guest &g, u32 string_1, u32 length_1, u32 string_2, u32 length_2,
                         u32 case_insensitive)
{
    const char *a = g.text(string_1);
    const char *b = g.text(string_2);
    const std::size_t count = std::min(length_1 == 0xFFFF ? std::strlen(a) : length_1,
                                       length_2 == 0xFFFF ? std::strlen(b) : length_2);
    const int result = case_insensitive ? compare_case_n(a, b, count) : std::strncmp(a, b, count);
    return u32(result);
}

void rtl_init_ansi_string(const Guest &g, u32 destination, u32 source)
{
    if (source) {
        const u16 length = u16(std::strlen(g.text(source)));
        g.store16(destination + ansi_string::length, length);
        g.store16(destination + ansi_string::maximum_length, u16(length + 1));
    } else {
        g.store16(destination + ansi_string::length, 0);
        g.store16(destination + ansi_string::maximum_length, 0);
        g.store32(destination + ansi_string::pointer, 0);
    }
    g.store32(destination + ansi_string::pointer, source);
}

u32 rtl_multi_byte_to_unicode_n(const Guest &g, u32 destination, u32 destination_bytes, u32 written_ptr,
                                u32 source, u32 source_bytes)
{
    const u32 count = std::min(destination_bytes >> 1, source_bytes);
    for (u32 i = 0; i < count; ++i)
        g.store16(destination + i * 2, *g.ptr(source + i));
    if (written_ptr)
        g.store32(written_ptr, count << 1);
    return 0;
}

u32 rtl_unicode_to_multi_byte_n(const Guest &g, u32 destination, u32 destination_bytes, u32 written_ptr,
                                u32 source, u32 source_bytes)
{
    const u32 count = std::min(source_bytes >> 1, destination_bytes);
    for (u32 i = 0; i < count; ++i) {
        const u16 c = g.load16(source + i * 2);
        *g.ptr(destination + i) = c < 256 ? u8(c) : u8('?');
    }
    if (written_ptr)
        g.store32(written_ptr, count);
    return 0;
}

u32 nt_device_io_control_file(const Guest &g, u32 io_status_block, u32 io_control_code, u32 output_buffer,
                              u32 output_buffer_length)
{
    u32 given = 0;
    if (io_control_code == kIoctlDiskGetDriveGeometry) {
        if (output_buffer_length < 0x8)
            return status::buffer_too_small;
        g.store32(output_buffer, kUtilityCacheSize / 512);
        g.store32(output_buffer + 4, 512);
        given = 0x8;
    } else if (io_control_code == kIoctlDiskGetPartitionInfo) {
        if (output_buffer_length < 0x10)
            return status::buffer_too_small;
        // Two 64 bit values in the Xbox byte order: the offset 0, then the length.
        g.store32(output_buffer + 0x0, 0);
        g.store32(output_buffer + 0x4, 0);
        g.store32(output_buffer + 0x8, 0);
        g.store32(output_buffer + 0xC, kUtilityCacheSize);
        given = 0x10;
    } else {
        return status::invalid_parameter;
    }
    if (io_status_block) {
        g.store32(io_status_block, status::success);
        g.store32(io_status_block + 4, given);
    }
    return status::success;
}

u32 io_create_device(const Guest &g, GuestAllocator &allocator, u32 out_struct)
{
    const u32 device = allocator.alloc(kIoDeviceSize);
    std::memset(g.ptr(device), 0, kIoDeviceSize);
    const u32 header = allocator.alloc(kIoDeviceHeaderSize);
    g.store32(device + kIoDeviceHeaderOffset, header);
    g.store32(out_struct, device);
    return status::success;
}

void dbg_break_point(Effects &effects)
{
    effects.debug_break();
}

void ke_bug_check_ex(Effects &effects, u32 code, u32 param_1, u32 param_2, u32 param_3, u32 param_4)
{
    char line[96];
    std::snprintf(line, sizeof line, "*** STOP: 0x%08X (0x%08X, 0x%08X, 0x%08X, 0x%08X)", unsigned(code),
                  unsigned(param_1), unsigned(param_2), unsigned(param_3), unsigned(param_4));
    effects.log(Effects::Level::error, line);
    std::fflush(stdout);
    if (effects.debugger_attached())
        effects.debug_break();
    effects.end_title(Effects::TitleEnd::bug_check);
}

void ke_bug_check(Effects &effects, u32 code)
{
    ke_bug_check_ex(effects, code, 0, 0, 0, 0);
}

void rtl_raise_exception(const Guest &g, Effects &effects, u32 record)
{
    const u32 code = g.load32(record + exception_record::code);
    if (code == kExceptionSetThreadName) {
        // X_THREADNAME_INFO in the information words: the type (0x1000), the name, the thread id, the flags.
        const u32 info = record + exception_record::information;
        if (g.load32(info) != kThreadNameInfoType)
            return;
        const u32 name_ptr = g.load32(info + 0x4);
        if (!name_ptr) {
            effects.log(Effects::Level::debug, "SetThreadName called with null name_ptr");
            return;
        }
        const char *text = g.text(name_ptr);
        std::string name(text, strnlen(text, kMaxThreadName));
        for (char &c : name) {
            const u8 b = u8(c);
            if (b < 32 || b > 127)
                c = '?';
        }
        const u32 thread_id = g.load32(info + 0x8);
        u32 found_id = 0;
        if (effects.set_thread_name(thread_id, name, &found_id))
            effects.log(Effects::Level::debug, "SetThreadName(" + std::to_string(found_id) + ", " + name + ")");
        return;
    }
    if (code != kExceptionCpp) {
        const u32 count = std::min(g.load32(record + exception_record::number_parameters), kExceptionParameters);
        std::string parameters;
        char word[16];
        for (u32 i = 0; i < count; ++i) {
            std::snprintf(word, sizeof word, i ? " %08X" : "%08X",
                          unsigned(g.load32(record + exception_record::information + i * 4)));
            parameters += word;
        }
        char line[96];
        std::snprintf(line, sizeof line, "RtlRaiseException: code %08X, flags %08X, address %08X, parameters [",
                      unsigned(code), unsigned(g.load32(record + exception_record::exception_flags)),
                      unsigned(g.load32(record + exception_record::exception_address)));
        effects.log(Effects::Level::error, line + parameters + "]");
    }
    effects.debug_break();
}

void hal_return_to_firmware(Effects &effects, u32 routine)
{
    (void)routine;
    effects.log(Effects::Level::info, "Title requested a return to firmware");
    effects.end_title(Effects::TitleEnd::hard_exit);
}

void xe_crypt_sha(const Guest &g, u32 input_1, u32 size_1, u32 input_2, u32 size_2, u32 input_3, u32 size_3,
                  u32 output, u32 output_size)
{
    bf::loader::Sha1 sha;
    if (input_1 && size_1)
        sha.update(g.ptr(input_1), size_1);
    if (input_2 && size_2)
        sha.update(g.ptr(input_2), size_2);
    if (input_3 && size_3)
        sha.update(g.ptr(input_3), size_3);
    u8 digest[20];
    sha.finish(digest);
    std::memcpy(g.ptr(output), digest, std::min<u32>(20, output_size));
}

u32 xe_keys_console_private_key_sign(const Guest &g, u32 hash, u32 certificate)
{
    constexpr u32 size = 0x1A8;
    constexpr u8 console_id[5] = {0x93, 0x01, 0x64, 0xE6, 0x07};          // at 0x2
    constexpr u8 manufacture_date[8] = {2, 0, 0, 5, 1, 1, 2, 2};          // at 0x1C
    if (!hash || !certificate)
        return 0;
    std::memset(g.ptr(certificate), 0, size);
    std::memcpy(g.ptr(certificate + 0x2), console_id, sizeof console_id);
    g.store32(certificate + 0x18, 2);  // the type of the console
    std::memcpy(g.ptr(certificate + 0x1C), manufacture_date, sizeof manufacture_date);
    return 1;
}

void TerminateNotifications::update(u32 registration, u32 create)
{
    std::lock_guard<std::mutex> hold(lock_);
    const auto at = std::find(list_.begin(), list_.end(), registration);
    if (create && at == list_.end())
        list_.push_back(registration);
    else if (!create && at != list_.end())
        list_.erase(at);
}

std::vector<u32> TerminateNotifications::list() const
{
    std::lock_guard<std::mutex> hold(lock_);
    return list_;
}

u32 ex_get_xconfig_setting(const Guest &g, Effects &effects, u32 category, u32 setting, u32 buffer,
                           u32 buffer_size, u32 required_size_ptr, u32 language, u32 country)
{
    category &= 0xFFFF;
    setting &= 0xFFFF;
    buffer_size &= 0xFFFF;
    u16 setting_size = 0;
    u8 value[4] = {};
    const auto big_endian = [&value](u32 v) {
        value[0] = u8(v >> 24);
        value[1] = u8(v >> 16);
        value[2] = u8(v >> 8);
        value[3] = u8(v);
    };
    char line[64];
    u32 result = status::success;
    if (category == 0x0002) {  // XCONFIG_SECURED_CATEGORY
        if (setting == 0x0002) {  // XCONFIG_SECURED_AV_REGION: USA and Canada
            setting_size = 4;
            big_endian(0x00001000);
        } else {
            std::snprintf(line, sizeof line, "Unimplemented XConfig SECURED setting 0x%04X", unsigned(setting));
            effects.log(Effects::Level::warn, line);
            result = status::invalid_parameter_2;
        }
    } else if (category == 0x0003) {  // XCONFIG_USER_CATEGORY
        switch (setting) {
        case 0x0001:  // the time zone: bias, standard and daylight names, dates and biases, all 0
        case 0x0002:
        case 0x0003:
        case 0x0004:
        case 0x0005:
        case 0x0006:
        case 0x0007:
            setting_size = 4;
            big_endian(0);
            break;
        case 0x0009:  // XCONFIG_USER_LANGUAGE
            setting_size = 4;
            big_endian(language);
            break;
        case 0x000A:  // XCONFIG_USER_VIDEO_FLAGS
            setting_size = 4;
            big_endian(0x00040000);
            break;
        case 0x000B:  // XCONFIG_USER_AUDIO_FLAGS
            setting_size = 4;
            big_endian(0x00010001);
            break;
        case 0x000C:  // XCONFIG_USER_RETAIL_FLAGS
            setting_size = 4;
            big_endian(0x40);
            break;
        case 0x000E:  // XCONFIG_USER_COUNTRY
            setting_size = 1;
            value[0] = u8(country);
            break;
        case 0x0019:  // XCONFIG_USER_PC_FLAGS: Xbox LIVE and its sign up allowed
            setting_size = 1;
            value[0] = 0x03;
            break;
        default:
            std::snprintf(line, sizeof line, "Unimplemented XConfig USER setting 0x%04X", unsigned(setting));
            effects.log(Effects::Level::warn, line);
            result = status::invalid_parameter_2;
            break;
        }
    } else {
        std::snprintf(line, sizeof line, "Unimplemented XConfig category 0x%04X", unsigned(category));
        effects.log(Effects::Level::warn, line);
        result = status::invalid_parameter_1;
    }

    // The entry's own required size stays 0 when the inner function fails before it writes it.
    u16 required_size = 0;
    if (result == status::success) {
        if (buffer) {
            if (buffer_size < setting_size)
                result = status::buffer_too_small;
            else
                std::memcpy(g.ptr(buffer), value, setting_size);
        } else if (buffer_size) {
            result = status::invalid_parameter_3;
        }
        if (result == status::success)
            required_size = setting_size;
    }
    if (required_size_ptr)
        g.store16(required_size_ptr, required_size);
    return result;
}

std::string translate_ansi_path(const Guest &g, u32 ansi_string)
{
    if (!ansi_string)
        return std::string();
    const u16 length = g.load16(ansi_string + ansi_string::length);
    if (!length)
        return std::string();
    const std::string_view text(g.text(g.load32(ansi_string + ansi_string::pointer)), length);
    return bf::platform::files::trim_path(text);
}

namespace {

// The name of a link: the path canonicalized, without "\??\" in front.
std::string link_name(const Guest &g, u32 path)
{
    const std::string name = bf::platform::files::canonicalize_path(translate_ansi_path(g, path));
    return name.compare(0, 4, "\\??\\") == 0 ? name.substr(4) : name;
}

}  // namespace

u32 ob_create_symbolic_link(const Guest &g, Links &links, u32 path, u32 target)
{
    links.add_link(link_name(g, path), bf::platform::files::canonicalize_path(translate_ansi_path(g, target)));
    return status::success;
}

u32 ob_delete_symbolic_link(const Guest &g, Links &links, u32 path)
{
    if (!links.remove_link(link_name(g, path)))
        return status::unsuccessful;
    return status::success;
}

u32 rtl_nt_status_to_dos_error(u32 status)
{
    if (!status || (status & 0x20000000))
        return status;
    if ((status >> 16) == 0x8007)
        return status & 0xFFFF;
    if ((status & 0xF0000000) == 0xD0000000)
        status &= ~0x30000000u;
    const DosError *end = kDosErrors + sizeof kDosErrors / sizeof kDosErrors[0];
    const DosError *found =
        std::lower_bound(kDosErrors, end, status, [](const DosError &e, u32 s) { return e.status < s; });
    if (found != end && found->status == status)
        return found->error;
    if ((status >> 16) == 0xC001)
        return status & 0xFFFF;
    return kErrorMrMidNotFound;
}

bool xex_header_field(const Guest &g, u32 header, u32 key, u32 *value)
{
    *value = 0;
    const u32 count = g.load32(header + xex_header::header_count);
    for (u32 i = 0; i < count; ++i) {
        const u32 entry = header + xex_header::headers + i * 8;
        if (g.load32(entry) != key)
            continue;
        switch (key & 0xFF) {
        case 0x00:
            *value = g.load32(entry + 4);
            break;
        case 0x01:
            *value = entry + 4;
            break;
        default:
            *value = header + g.load32(entry + 4);
            break;
        }
        return true;
    }
    return false;
}

u32 rtl_image_xex_header_field(const Guest &g, u32 header, u32 key)
{
    u32 value = 0;
    xex_header_field(g, header, key, &value);
    return value;
}

std::string module_name(const std::string &path)
{
    const std::string name = bf::platform::files::find_name(path);
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0)
        return name;
    return name.substr(0, dot);
}

bool module_matches(const ModuleRef &module, std::string_view name)
{
    using bf::platform::files::equal_case;
    const auto same = [name](std::string_view text) { return text.size() == name.size() && equal_case(text, name); };
    return same(bf::platform::files::find_name(module.path)) || same(module_name(module.path)) || same(module.path);
}

bool get_module(ModuleHost &host, std::string_view name, ModuleRef *out)
{
    if (name.empty())
        return host.executable(out);
    if (name.size() == 12 && bf::platform::files::equal_case(name, "kernel32.dll"))
        return false;
    for (const ModuleRef &m : host.kernel_modules()) {
        if (module_matches(m, name)) {
            *out = m;
            return true;
        }
    }
    std::string path = host.resolve_path(std::string(name));
    if (path.empty())
        path = std::string(name);
    for (const ModuleRef &m : host.user_modules()) {
        if (module_matches(m, path)) {
            *out = m;
            return true;
        }
    }
    return false;
}

bool module_from_hmodule(const Guest &g, ModuleHost &host, u32 hmodule, ModuleRef *out)
{
    return host.by_handle(g.load32(hmodule + ldr_entry::checksum), out);
}

u32 xex_check_executable_privilege(const Guest &g, ModuleHost &host, u32 privilege)
{
    const u32 mask = 1u << (privilege & 31);
    ModuleRef module;
    if (!host.executable(&module))
        return 0;
    u32 flags = 0;
    xex_header_field(g, module.guest_header, kXexHeaderSystemFlags, &flags);
    return (flags & mask) > 0 ? 1 : 0;
}

u32 xex_get_module_handle(const Guest &g, ModuleHost &host, u32 name, u32 hmodule_ptr)
{
    ModuleRef module;
    const bool found = name ? get_module(host, g.text(name), &module) : host.executable(&module);
    if (!found) {
        g.store32(hmodule_ptr, 0);
        return error::not_found;
    }
    // ReXGlue does not retain the handle it gives.
    g.store32(hmodule_ptr, module.hmodule);
    return error::success;
}

u32 xex_load_image(const Guest &g, ModuleHost &host, u32 name, u32 hmodule_ptr)
{
    u32 result = status::object_name_not_found;
    u32 hmodule = 0;
    ModuleRef module;
    if (get_module(host, g.text(name), &module))
        hmodule = module.hmodule;
    else
        hmodule = host.load_user_module(g.text(name));
    if (hmodule) {
        g.store16(hmodule + ldr_entry::load_count, u16(g.load16(hmodule + ldr_entry::load_count) + 1));
        result = status::success;
    }
    g.store32(hmodule_ptr, hmodule);
    return result;
}

u32 xex_unload_image(const Guest &g, ModuleHost &host, u32 hmodule)
{
    ModuleRef module;
    if (!module_from_hmodule(g, host, hmodule, &module))
        return status::invalid_handle;
    if (module.kernel)
        return status::success;
    const u16 count = u16(g.load16(hmodule + ldr_entry::load_count) - 1);
    g.store16(hmodule + ldr_entry::load_count, count);
    if (count == 0)
        host.unload_user_module(module);
    return status::success;
}

namespace {

// X_IMAGE_EXPORT_DIRECTORY is little endian.
u32 load32_le(const Guest &g, u32 address)
{
    const u8 *p = g.ptr(address);
    return u32(p[0]) | u32(p[1]) << 8 | u32(p[2]) << 16 | u32(p[3]) << 24;
}

u16 load16_le(const Guest &g, u32 address)
{
    const u8 *p = g.ptr(address);
    return u16(p[0] | p[1] << 8);
}

// The PE export directory of a user module, 0 when its header has none.
u32 pe_export_directory(const Guest &g, const ModuleRef &module)
{
    u32 directory = 0;  // xex2_opt_data_directory: the offset, then the size
    if (!xex_header_field(g, module.guest_header, kXexHeaderExportsByName, &directory))
        return 0;
    return module.base_address + g.load32(directory);
}

}  // namespace

u32 user_proc_address(const Guest &g, Effects &effects, const ModuleRef &module, u16 ordinal)
{
    const u32 security = module.guest_header + g.load32(module.guest_header + xex_header::security_offset);
    const u32 table = g.load32(security + xex_header::security_export_table);
    if (table) {
        // xex2_export_table: magic (3 words), module number (2), version (3), image base >> 16 (0x20),
        // count (0x24), base (0x28), then one offset for each ordinal (0x2C).
        ordinal = u16(ordinal - g.load32(table + 0x28));
        if (ordinal >= g.load32(table + 0x24)) {
            char line[64];
            std::snprintf(line, sizeof line, "GetProcAddress(%03X): ordinal out of bounds", unsigned(ordinal));
            effects.log(Effects::Level::error, line);
            return 0;
        }
        return g.load32(table + 0x2C + u32(ordinal) * 4) + (g.load32(table + 0x20) << 16);
    }
    const u32 e = pe_export_directory(g, module);
    if (!e)
        return 0;
    // NumberOfFunctions at 0x14, AddressOfFunctions at 0x1C, relative to the directory.
    if (ordinal < load32_le(g, e + 0x14))
        return module.base_address + load32_le(g, e + load32_le(g, e + 0x1C) + u32(ordinal) * 4);
    return 0;
}

u32 user_proc_address_by_name(const Guest &g, const ModuleRef &module, std::string_view name)
{
    const u32 e = pe_export_directory(g, module);
    if (!e)
        return 0;
    // NumberOfNames at 0x18; AddressOfFunctions, AddressOfNames and AddressOfNameOrdinals at 0x1C, 0x20, 0x24.
    const u32 functions = e + load32_le(g, e + 0x1C);
    const u32 names = e + load32_le(g, e + 0x20);
    const u32 ordinals = e + load32_le(g, e + 0x24);
    const u32 count = load32_le(g, e + 0x18);
    for (u32 i = 0; i < count; ++i) {
        const char *export_name = g.text(e + load32_le(g, names + i * 4));
        const u16 ordinal = load16_le(g, ordinals + i * 2);
        const u32 address = module.base_address + load32_le(g, functions + u32(ordinal) * 4);
        if (name == std::string_view(export_name))
            return address;
    }
    return 0;
}

u32 xex_get_procedure_address(const Guest &g, Effects &effects, ModuleHost &host, u32 hmodule, u32 ordinal,
                              u32 out_ptr, u32 caller)
{
    const bool is_string_name = (ordinal & 0xFFFF0000) != 0;
    ModuleRef module;
    const bool found = hmodule ? module_from_hmodule(g, host, hmodule, &module) : host.executable(&module);
    if (!found)
        return status::invalid_handle;
    u32 address = 0;
    if (is_string_name) {
        if (module.kernel)
            effects.log(Effects::Level::error, "KernelModule::GetProcAddressByName not implemented");
        else
            address = user_proc_address_by_name(g, module, g.text(ordinal));
    } else if (module.kernel) {
        address = host.kernel_export(module, u16(ordinal), caller);
    } else {
        address = user_proc_address(g, effects, module, u16(ordinal));
        if (address && caller)
            address = host.thunk_for(address, caller);
    }
    if (address) {
        g.store32(out_ptr, address);
        return status::success;
    }
    char line[160];
    if (is_string_name)
        std::snprintf(line, sizeof line, "ERROR: XexGetProcedureAddress export '%s' in '%s' not found!",
                      g.text(ordinal), module_name(module.path).c_str());
    else
        std::snprintf(line, sizeof line, "ERROR: XexGetProcedureAddress ordinal %u (0x%X) in '%s' not found!",
                      unsigned(ordinal), unsigned(ordinal), module_name(module.path).c_str());
    effects.log(Effects::Level::warn, line);
    g.store32(out_ptr, 0);
    return status::driver_entrypoint_not_found;
}

StackArgs::StackArgs(const Guest &g, const u64 (&registers)[8], u32 r1, int first_index)
    : g_(g), r1_(r1), index_(first_index)
{
    for (int i = 0; i < 8; ++i)
        registers_[i] = registers[i];
}

u64 StackArgs::get64()
{
    u64 value;
    if (index_ <= 7) {
        value = registers_[index_];
    } else {
        const u32 at = r1_ + 0x54 + u32(index_ - 8) * 8;
        value = u64(g_.load32(at)) << 32 | g_.load32(at + 4);
    }
    ++index_;
    return value;
}

u64 ArrayArgs::get64()
{
    const u32 at = address_ + 8 * index_;
    ++index_;
    return u64(g_.load32(at)) << 32 | g_.load32(at + 4);
}

namespace {

// The flags of one conversion (ReXGlue's FormatFlags).
namespace fmt {
constexpr u32 left_justify = 1u << 0;
constexpr u32 leading_zeros = 1u << 1;
constexpr u32 add_positive = 1u << 2;
constexpr u32 positive_as_space = 1u << 3;
constexpr u32 add_negative = 1u << 4;
constexpr u32 add_prefix = 1u << 5;
constexpr u32 is_short = 1u << 6;
constexpr u32 is_long = 1u << 7;
constexpr u32 is_long_long = 1u << 8;
constexpr u32 is_wide = 1u << 9;
constexpr u32 is_signed = 1u << 10;
constexpr u32 force_leading_zero = 1u << 11;
constexpr u32 invert_wide = 1u << 12;
}  // namespace fmt

constexpr std::int32_t kMaxPrecision = 512;

enum class FormatState { unknown, start, flags, width, precision_start, precision, size, type };

// The format text in guest memory, read a byte at a time. get stays on the terminator.
struct FormatInput {
    const Guest &g;
    u32 at;
    u16 get()
    {
        const u16 c = *g.ptr(at);
        if (c)
            ++at;
        return c;
    }
    u16 peek(u32 offset) const { return *g.ptr(at + offset); }
    void skip(int count)
    {
        while (count-- > 0)
            if (!get())
                break;
    }
};

// format_double: the C library's conversion, which ReXGlue reaches through an ostringstream with the same
// precision, notation, case and showpoint (each maps to printf's own). The hexadecimal notation takes no
// precision there.
std::string double_text(double value, std::int32_t precision, u16 c, u32 flags)
{
    if (precision < 0)
        precision = 6;
    else if (precision == 0 && c == 'g')
        precision = 1;
    precision = std::min(precision, kMaxPrecision);
    std::string spec = "%";
    if (flags & fmt::add_prefix)
        spec += '#';
    if (c != 'a' && c != 'A')
        spec += "." + std::to_string(precision);
    spec += char(c);
    const int length = std::snprintf(nullptr, 0, spec.c_str(), value);
    if (length <= 0)
        return std::string();
    std::string out(std::size_t(length) + 1, '\0');
    std::snprintf(out.data(), out.size(), spec.c_str(), value);
    out.resize(std::size_t(length));
    return out;
}

}  // namespace

std::int32_t format_guest(const Guest &g, u32 format_address, FormatArgs &args, std::string *out)
{
    out->clear();
    FormatInput in{g, format_address};
    const auto put = [out](u32 c) {
        if (c >= 0x100)
            return false;
        out->push_back(char(c));
        return true;
    };

    std::int32_t count = 0;
    FormatState state = FormatState::unknown;
    u32 flags = 0;
    std::int32_t width = 0;
    std::int32_t precision = -1;
    // The text of a conversion as the characters it puts, and its sign or 0x prefix.
    std::vector<u32> text;
    char prefix[2] = {};
    std::int32_t prefix_length = 0;

    for (u16 c = in.get();; c = in.get()) {
        if (state == FormatState::unknown) {
            if (!c)
                return count;
            if (c != '%') {
                if (!put(c))
                    return -1;
                ++count;
                continue;
            }
            state = FormatState::start;
            c = in.get();
        }
        if (!c)
            return -1;  // the format ends inside a conversion

        if (state == FormatState::start) {
            if (c == '%') {
                state = FormatState::unknown;
                if (!put(c))
                    return -1;
                ++count;
                continue;
            }
            state = FormatState::flags;
            flags = 0;
            width = 0;
            precision = -1;
            text.clear();
            prefix_length = 0;
        }
        if (state == FormatState::flags) {
            if (c == '-' || c == '+' || c == '0' || c == ' ' || c == '#') {
                flags |= c == '-'   ? fmt::left_justify
                         : c == '+' ? fmt::add_positive
                         : c == '0' ? fmt::leading_zeros
                         : c == ' ' ? fmt::positive_as_space
                                    : fmt::add_prefix;
                continue;
            }
            state = FormatState::width;
        }
        if (state == FormatState::width) {
            if (c == '*') {
                width = std::int32_t(args.get32());
                if (width < 0) {
                    flags |= fmt::left_justify;
                    width = -width;
                }
                state = FormatState::precision_start;
                continue;
            }
            if (c >= '0' && c <= '9') {
                width = width * 10 + (c - '0');
                continue;
            }
            state = FormatState::precision_start;
        }
        if (state == FormatState::precision_start) {
            if (c == '.') {
                state = FormatState::precision;
                precision = 0;
                continue;
            }
            state = FormatState::size;
        }
        if (state == FormatState::precision) {
            if (c == '*') {
                precision = std::int32_t(args.get32());
                if (precision < 0)
                    precision = -1;
                state = FormatState::size;
                continue;
            }
            if (c >= '0' && c <= '9') {
                precision = precision * 10 + (c - '0');
                continue;
            }
            state = FormatState::size;
        }
        if (state == FormatState::size) {
            if (c == 'l') {
                if (in.peek(0) == 'l') {
                    in.skip(1);  // 32 bits as without it; only I64 takes 64
                } else {
                    flags |= fmt::is_long;
                }
                state = FormatState::type;
                continue;
            }
            if (c == 'L' || c == 'h' || c == 'w') {
                flags |= c == 'h' ? fmt::is_short : c == 'w' ? fmt::is_wide : 0u;
                state = FormatState::type;
                continue;
            }
            if (c == 'I') {
                if (in.peek(0) == '6' && in.peek(1) == '4') {
                    in.skip(2);
                    flags |= fmt::is_long_long;
                } else if (in.peek(0) == '3' && in.peek(1) == '2') {
                    in.skip(2);
                }
                state = FormatState::type;
                continue;
            }
            // Not a size: the character is the conversion. The state stays as it is until the end of it.
        }

        // The conversion. A character this does not know gives no text, only the padding below.
        const char *digits = nullptr;
        u32 radix = 0;
        bool integer = false;
        switch (c) {
        case 'C':
            flags |= fmt::invert_wide;
            [[fallthrough]];
        case 'c': {
            bool wide;
            if (flags & (fmt::is_long | fmt::is_wide))
                wide = true;
            else if (flags & fmt::is_short)
                wide = false;
            else
                wide = (flags & fmt::invert_wide) != 0;  // these entries are narrow
            const u32 value = args.get32();
            text.assign(1, wide ? (value & 0xFFFF) : (value & 0xFF));
            break;
        }
        case 'd':
        case 'i':
            flags |= fmt::is_signed;
            digits = "0123456789";
            radix = 10;
            integer = true;
            break;
        case 'o':
            digits = "01234567";
            radix = 8;
            if (flags & fmt::add_prefix)
                flags |= fmt::force_leading_zero;
            integer = true;
            break;
        case 'u':
            digits = "0123456789";
            radix = 10;
            integer = true;
            break;
        case 'x':
        case 'X':
            digits = c == 'x' ? "0123456789abcdef" : "0123456789ABCDEF";
            radix = 16;
            if (flags & fmt::add_prefix) {
                prefix[0] = '0';
                prefix[1] = char(c);
                prefix_length = 2;
            }
            integer = true;
            break;
        case 'p':
            digits = "0123456789ABCDEF";
            radix = 16;
            precision = 8;
            flags = (flags & ~(fmt::is_long_long | fmt::is_short)) | fmt::is_long;
            integer = true;
            break;
        case 'e':
        case 'E':
        case 'f':
        case 'g':
        case 'G':
        case 'a':
        case 'A': {
            flags |= fmt::is_signed;
            const u64 bits = args.get64();
            double value;
            std::memcpy(&value, &bits, sizeof value);
            if (value < 0) {
                value = -value;
                flags |= fmt::add_negative;
            }
            const std::string s = double_text(value, precision, c, flags);
            text.assign(s.begin(), s.end());
            for (u32 &unit : text)
                unit &= 0xFF;
            break;
        }
        case 'n': {
            const u32 pointer = args.get32();
            if (flags & fmt::is_short)
                g.store16(pointer, u16(count));
            else
                g.store32(pointer, u32(count));
            state = FormatState::unknown;
            continue;
        }
        case 'S':
            flags |= fmt::invert_wide;
            [[fallthrough]];
        case 's': {
            const u32 pointer = args.get32();
            std::int32_t cap = precision < 0 ? 0x7FFFFFFF : precision;
            if (!pointer) {
                const char *null_text = "(null)";
                const std::int32_t length = std::min<std::int32_t>(6, cap);
                text.assign(null_text, null_text + length);
                break;
            }
            bool wide;
            if (flags & (fmt::is_long | fmt::is_wide))
                wide = true;
            else if (flags & fmt::is_short)
                wide = false;
            else
                wide = (flags & fmt::invert_wide) != 0;
            text.clear();
            if (!wide) {
                for (u32 at = pointer; cap > 0 && *g.ptr(at); ++at, --cap)
                    text.push_back(*g.ptr(at));
            } else {
                // Each unit as the guest holds it (big endian), which is what ReXGlue puts after its swap.
                for (u32 at = pointer; cap > 0 && g.load16(at); at += 2, --cap)
                    text.push_back(g.load16(at));
            }
            break;
        }
        case 'Z': {
            // An ANSI_STRING, or with 'w' a UNICODE_STRING: its length in bytes, then its buffer at +4.
            const u32 pointer = args.get32();
            const u32 buffer = pointer ? g.load32(pointer + 4) : 0;
            if (!buffer) {
                const std::string_view null_text = "(null)";
                text.assign(null_text.begin(), null_text.end());
                break;
            }
            const std::int32_t bytes = std::max<std::int32_t>(std::int16_t(g.load16(pointer)), 0);
            text.clear();
            for (std::int32_t i = 0; i < bytes / (flags & fmt::is_wide ? 2 : 1); ++i)
                text.push_back(flags & fmt::is_wide ? g.load16(buffer + u32(i) * 2) : *g.ptr(buffer + u32(i)));
            break;
        }
        default:
            // Not a conversion: the character itself.
            state = FormatState::unknown;
            if (!put(c))
                return -1;
            ++count;
            continue;
        }

        if (integer) {
            std::int64_t value;
            if (flags & fmt::is_long_long)
                value = std::int64_t(args.get64());
            else if (flags & fmt::is_long)
                value = std::int32_t(args.get32());
            else if (flags & fmt::is_short)
                value = std::int16_t(args.get32());  // sign extended, also for %hu and %hx
            else
                value = std::int32_t(args.get32());
            precision = precision >= 0 ? std::min(precision, kMaxPrecision) : 1;
            if ((flags & fmt::is_signed) && value < 0) {
                value = std::int64_t(0 - u64(value));
                flags |= fmt::add_negative;
            }
            if (!(flags & fmt::is_long_long))
                value &= 0xFFFFFFFF;
            if (value == 0)
                prefix_length = 0;
            // The digits from the last.
            u64 rest = u64(value);
            std::string number;
            while (precision-- > 0 || rest != 0) {
                number.push_back(digits[rest % radix]);
                rest /= radix;
            }
            if ((flags & fmt::force_leading_zero) && (number.empty() || number.back() != '0'))
                number.push_back('0');
            text.assign(number.rbegin(), number.rend());
        }

        if (flags & fmt::is_signed) {
            if (flags & fmt::add_negative) {
                prefix[0] = '-';
                prefix_length = 1;
            } else if (flags & fmt::add_positive) {
                prefix[0] = '+';
                prefix_length = 1;
            } else if (flags & fmt::positive_as_space) {
                prefix[0] = ' ';
                prefix_length = 1;
            }
        }

        const std::int32_t text_length = std::int32_t(text.size());
        std::int32_t padding = width - text_length - prefix_length;
        if (!(flags & (fmt::left_justify | fmt::leading_zeros)) && padding > 0) {
            count += padding;
            while (padding-- > 0)
                if (!put(' '))
                    return -1;
        }
        if (prefix_length > 0) {
            count += prefix_length;
            for (std::int32_t i = 0; i < prefix_length; ++i)
                if (!put(u8(prefix[i])))
                    return -1;
        }
        if ((flags & fmt::leading_zeros) && !(flags & fmt::left_justify) && padding > 0) {
            count += padding;
            while (padding-- > 0)
                if (!put('0'))
                    return -1;
        }
        for (u32 unit : text)
            if (!put(unit))
                return -1;
        count += text_length;
        if ((flags & fmt::left_justify) && padding > 0) {
            count += padding;
            while (padding-- > 0)
                if (!put(' '))
                    return -1;
        }
        state = FormatState::unknown;
    }
}

u32 dbg_print(const Guest &g, Effects &effects, u32 format, FormatArgs &args)
{
    if (!format)
        return 0;
    std::string text;
    if (format_guest(g, format, args, &text) > 0) {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
            text.pop_back();
        effects.log(Effects::Level::info, "DbgPrint: " + text);
    }
    return 0;  // STATUS_SUCCESS
}

std::int32_t crt_sprintf(const Guest &g, u32 buffer, u32 format, FormatArgs &args)
{
    if (!buffer || !format)
        return -1;
    std::string text;
    const std::int32_t count = format_guest(g, format, args, &text);
    if (count <= 0) {
        *g.ptr(buffer) = 0;
    } else {
        std::memcpy(g.ptr(buffer), text.data(), std::size_t(count));
        *g.ptr(buffer + u32(count)) = 0;
    }
    return count;
}

namespace {

// _snprintf and _vsnprintf, which differ only in the result of a text longer than the buffer.
std::int32_t bounded_print(const Guest &g, u32 buffer, u32 buffer_count_u, u32 format, FormatArgs &args,
                           bool overflow_is_error)
{
    const std::int32_t buffer_count = std::int32_t(buffer_count_u);
    if (!buffer || buffer_count <= 0 || !format)
        return -1;
    std::string text;
    std::int32_t count = format_guest(g, format, args, &text);
    if (count < 0) {
        *g.ptr(buffer) = 0;
    } else if (count <= buffer_count) {
        std::memcpy(g.ptr(buffer), text.data(), std::size_t(count));
        if (count < buffer_count)
            *g.ptr(buffer + u32(count)) = 0;
    } else {
        std::memcpy(g.ptr(buffer), text.data(), std::size_t(buffer_count));
        if (overflow_is_error)
            count = -1;
    }
    return count;
}

}  // namespace

std::int32_t crt_snprintf(const Guest &g, u32 buffer, u32 count, u32 format, FormatArgs &args)
{
    return bounded_print(g, buffer, count, format, args, true);
}

std::int32_t crt_vsnprintf(const Guest &g, u32 buffer, u32 count, u32 format, FormatArgs &args)
{
    return bounded_print(g, buffer, count, format, args, false);
}

}  // namespace bf::platform::system
