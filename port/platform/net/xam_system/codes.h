// Platform net, XAM system group (task T-0052): the result codes of ReXGlue's xtypes.h that this group gives.
#pragma once

#include <cstdint>

namespace bf::net::xam_system::code {

constexpr uint32_t success = 0;
constexpr uint32_t file_not_found = 2;
constexpr uint32_t path_not_found = 3;
constexpr uint32_t access_denied = 5;
constexpr uint32_t invalid_handle = 6;
constexpr uint32_t not_enough_memory = 8;
constexpr uint32_t no_more_files = 0x12;
constexpr uint32_t invalid_parameter = 0x57;
constexpr uint32_t already_exists = 0xB7;
constexpr uint32_t io_pending = 0x3E5;
constexpr uint32_t device_not_connected = 0x48F;
constexpr uint32_t not_found = 0x490;
constexpr uint32_t function_failed = 0x65B;
constexpr uint32_t e_outofmemory = 0x8007000E;
constexpr uint32_t e_invalidarg = 0x80070057;
constexpr uint32_t e_unexpected = 0x8000FFFF;
constexpr uint32_t status_invalid_handle = 0xC0000008;
constexpr uint32_t status_no_memory = 0xC0000017;

// X_HRESULT_FROM_WIN32.
constexpr uint32_t hresult_from_win32(uint32_t x)
{
    return int32_t(x) <= 0 ? x : ((x & 0xFFFF) | (0x0007u << 16) | 0x80000000u);
}

// XFAILED: only the two top bits count, so every Win32 error is a success to XSUCCEEDED.
constexpr bool failed(uint32_t status) { return (status & 0xC0000000u) != 0; }

}  // namespace bf::net::xam_system::code
