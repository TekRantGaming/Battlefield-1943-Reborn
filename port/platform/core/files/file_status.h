// The NT status codes the files group answers with, as include/rex/kernel/types/status.h of SDK 0.12 has them.
#pragma once

#include <cstdint>

namespace bf::platform::files::status {

constexpr uint32_t success = 0x00000000;
constexpr uint32_t timeout = 0x00000102;
constexpr uint32_t pending = 0x00000103;
constexpr uint32_t buffer_overflow = 0x80000005;
constexpr uint32_t no_more_files = 0x80000006;
constexpr uint32_t unsuccessful = 0xC0000001;
constexpr uint32_t invalid_info_class = 0xC0000003;
constexpr uint32_t info_length_mismatch = 0xC0000004;
constexpr uint32_t access_violation = 0xC0000005;
constexpr uint32_t invalid_handle = 0xC0000008;
constexpr uint32_t invalid_parameter = 0xC000000D;
constexpr uint32_t no_such_file = 0xC000000F;  // only a listing answers it
constexpr uint32_t end_of_file = 0xC0000011;
constexpr uint32_t access_denied = 0xC0000022;
constexpr uint32_t object_name_invalid = 0xC0000033;
constexpr uint32_t object_name_not_found = 0xC0000034;  // the folder is there, the name is not
constexpr uint32_t object_name_collision = 0xC0000035;
constexpr uint32_t object_path_not_found = 0xC000003A;  // no such folder, or no such device
constexpr uint32_t sharing_violation = 0xC0000043;
constexpr uint32_t file_is_a_directory = 0xC00000BA;
constexpr uint32_t not_supported = 0xC00000BB;
constexpr uint32_t not_same_device = 0xC00000D4;

}  // namespace bf::platform::files::status
