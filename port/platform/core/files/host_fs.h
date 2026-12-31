// Host file access of the files group (task T-0038), for Windows and POSIX.
//
// Each call uses the same system call as SDK 0.12's src/filesystem/host_file_win.cpp and host_file_posix.cpp and
// answers the NT status its kernel makes of the result (file_status.h), so both hosts keep their own answers. A read
// at or past the end of a file gives 0 bytes on both.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace bf::platform::files {

// What the host says about a file or folder. Times are Windows file times (100 ns since 1601). On POSIX they are
// whole seconds, and the creation time is the status change time.
struct HostInfo {
    std::string name;  // UTF-8, as on the disk
    bool is_directory = false;
    uint64_t size = 0;  // 0 for a folder
    uint64_t create_time = 0;
    uint64_t access_time = 0;
    uint64_t write_time = 0;
    uint64_t volume = 0;  // the disk and the file's number on it, 0 on Windows
    uint64_t number = 0;
};

// The guest's access bits (Access of the SDK's include/rex/filesystem/file_open.h).
namespace access {
constexpr uint32_t generic_read = 0x80000000;
constexpr uint32_t generic_write = 0x40000000;
constexpr uint32_t generic_execute = 0x20000000;
constexpr uint32_t generic_all = 0x10000000;
constexpr uint32_t read_data = 0x00000001;
constexpr uint32_t write_data = 0x00000002;
constexpr uint32_t append_data = 0x00000004;
}  // namespace access

class HostFile {
public:
    virtual ~HostFile() = default;
    // Each answers success or unsuccessful. done is what was read or written.
    virtual uint32_t read(uint64_t offset, void *buffer, size_t length, size_t *done) = 0;
    virtual uint32_t write(uint64_t offset, const void *buffer, size_t length, size_t *done) = 0;
    virtual uint32_t set_length(uint64_t length) = 0;
    virtual uint32_t flush() = 0;

    // Opens a file or a folder that is there, shared for reading, writing and deleting. Answers success,
    // object_name_not_found, sharing_violation, access_denied or unsuccessful.
    static uint32_t open_existing(const std::filesystem::path &path, uint32_t desired_access,
                                  std::unique_ptr<HostFile> *out);
};

// The entries of a folder in the order the system gives them, without "." and "..".
std::vector<HostInfo> list_folder(const std::filesystem::path &path);

// What is at a path; false when nothing is. The name is the one on the disk, whatever the case of the path's.
bool host_info(const std::filesystem::path &path, HostInfo *out);

bool host_exists(const std::filesystem::path &path);

// Makes a new empty file: success, object_name_collision, access_denied or unsuccessful.
uint32_t host_create_new(const std::filesystem::path &path);

// Makes one new folder: success, object_name_collision when it is there, access_denied.
uint32_t host_create_folder(const std::filesystem::path &path);

// Cuts a file to nothing, opened for writing with no other rights asked first.
bool host_truncate(const std::filesystem::path &path);

// Deletes a file, or a folder with all that is in it. True only when it is gone afterwards.
bool host_remove(const std::filesystem::path &path, bool is_directory);

// Moves a file or folder: success, object_name_collision, sharing_violation, access_denied, not_same_device or
// unsuccessful.
uint32_t host_move(const std::filesystem::path &from, const std::filesystem::path &to, bool replace);

// The path as UTF-8.
std::string host_utf8(const std::filesystem::path &path);

// A host path from UTF-8.
std::filesystem::path host_path(const std::string &utf8);

}  // namespace bf::platform::files
