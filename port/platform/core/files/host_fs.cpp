// Host file access of the files group (task T-0038). See host_fs.h.
#include "host_fs.h"

#include <cstdio>
#include <cstring>
#include <system_error>

#include "file_status.h"
#include "guest_path.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace bf::platform::files {

std::string host_utf8(const std::filesystem::path &path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path host_path(const std::string &utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

#if defined(_WIN32)

namespace {

uint64_t join(DWORD high, DWORD low)
{
    return uint64_t(high) << 32 | low;
}

// The fields that both of the system's structures have.
template <typename Found>
void take_info(const Found &found, HostInfo *out)
{
    out->is_directory = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    out->size = out->is_directory ? 0 : join(found.nFileSizeHigh, found.nFileSizeLow);
    out->create_time = join(found.ftCreationTime.dwHighDateTime, found.ftCreationTime.dwLowDateTime);
    out->access_time = join(found.ftLastAccessTime.dwHighDateTime, found.ftLastAccessTime.dwLowDateTime);
    out->write_time = join(found.ftLastWriteTime.dwHighDateTime, found.ftLastWriteTime.dwLowDateTime);
}

OVERLAPPED at_offset(uint64_t offset)
{
    OVERLAPPED out = {};
    out.Offset = DWORD(offset);
    out.OffsetHigh = DWORD(offset >> 32);
    return out;
}

class WindowsFile final : public HostFile {
public:
    explicit WindowsFile(HANDLE handle) : handle_(handle) {}
    ~WindowsFile() override { CloseHandle(handle_); }

    uint32_t read(uint64_t offset, void *buffer, size_t length, size_t *done) override
    {
        *done = 0;
        OVERLAPPED at = at_offset(offset);
        DWORD got = 0;
        if (!ReadFile(handle_, buffer, DWORD(length), &got, &at))
            return GetLastError() == ERROR_HANDLE_EOF ? status::success : status::unsuccessful;
        *done = got;
        return status::success;
    }

    uint32_t write(uint64_t offset, const void *buffer, size_t length, size_t *done) override
    {
        *done = 0;
        OVERLAPPED at = at_offset(offset);
        DWORD put = 0;
        if (!WriteFile(handle_, buffer, DWORD(length), &put, &at))
            return status::unsuccessful;
        *done = put;
        return status::success;
    }

    uint32_t set_length(uint64_t length) override
    {
        FILE_END_OF_FILE_INFO info = {};
        info.EndOfFile.QuadPart = LONGLONG(length);
        return SetFileInformationByHandle(handle_, FileEndOfFileInfo, &info, sizeof info) ? status::success
                                                                                           : status::unsuccessful;
    }

    uint32_t flush() override { return FlushFileBuffers(handle_) ? status::success : status::unsuccessful; }

private:
    HANDLE handle_;
};

}  // namespace

uint32_t HostFile::open_existing(const std::filesystem::path &path, uint32_t desired_access,
                                 std::unique_ptr<HostFile> *out)
{
    DWORD rights = 0;
    if (desired_access & (access::generic_read | access::generic_all))
        rights |= GENERIC_READ;
    if (desired_access & (access::generic_write | access::generic_all))
        rights |= GENERIC_WRITE;
    if (desired_access & access::generic_execute)
        rights |= GENERIC_EXECUTE;
    if (desired_access & access::read_data)
        rights |= FILE_READ_DATA;
    if (desired_access & access::write_data)
        rights |= FILE_WRITE_DATA;
    if (desired_access & access::append_data)
        rights |= FILE_APPEND_DATA;
    // Folders open only with the backup flag.
    HANDLE handle = CreateFileW(path.c_str(), rights, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        *out = std::make_unique<WindowsFile>(handle);
        return status::success;
    }
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return status::object_name_not_found;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        return status::sharing_violation;
    case ERROR_ACCESS_DENIED:
        return status::access_denied;
    default:
        return status::unsuccessful;
    }
}

std::vector<HostInfo> list_folder(const std::filesystem::path &path)
{
    std::vector<HostInfo> out;
    WIN32_FIND_DATAW found;
    HANDLE handle = FindFirstFileW((path / "*").c_str(), &found);
    if (handle == INVALID_HANDLE_VALUE)
        return out;
    do {
        if (std::wcscmp(found.cFileName, L".") == 0 || std::wcscmp(found.cFileName, L"..") == 0)
            continue;
        HostInfo info;
        info.name = host_utf8(std::filesystem::path(found.cFileName));
        take_info(found, &info);
        out.push_back(std::move(info));
    } while (FindNextFileW(handle, &found) != 0);
    FindClose(handle);
    return out;
}

bool host_info(const std::filesystem::path &path, HostInfo *out)
{
    *out = HostInfo{};
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return false;
    take_info(data, out);
    out->name = host_utf8(path.filename());
    // The folder's listing has the name in its own case. It also finds a file by its short name: such a name stays as
    // it was asked for.
    if (out->name.find_first_of("*?") == std::string::npos) {
        WIN32_FIND_DATAW found;
        HANDLE handle = FindFirstFileW(path.c_str(), &found);
        if (handle != INVALID_HANDLE_VALUE) {
            FindClose(handle);
            std::string name = host_utf8(std::filesystem::path(found.cFileName));
            if (equal_case(name, out->name))
                out->name = std::move(name);
        }
    }
    return true;
}

uint32_t host_create_new(const std::filesystem::path &path)
{
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
        return status::success;
    }
    switch (GetLastError()) {
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return status::object_name_collision;
    case ERROR_ACCESS_DENIED:
        return status::access_denied;
    default:
        return status::unsuccessful;
    }
}

uint32_t host_move(const std::filesystem::path &from, const std::filesystem::path &to, bool replace)
{
    if (MoveFileExW(from.c_str(), to.c_str(), replace ? MOVEFILE_REPLACE_EXISTING : 0))
        return status::success;
    switch (GetLastError()) {
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return status::object_name_collision;
    case ERROR_SHARING_VIOLATION:
        return status::sharing_violation;
    case ERROR_ACCESS_DENIED:
        return status::access_denied;
    case ERROR_NOT_SAME_DEVICE:
        return status::not_same_device;
    default:
        return status::unsuccessful;
    }
}

namespace {

FILE *open_empty(const std::filesystem::path &path)
{
    return _wfopen(path.c_str(), L"wb");
}

}  // namespace

#else

namespace {

// Whole seconds since 1970 as 100 ns since 1601.
uint64_t file_time(time_t seconds)
{
    return uint64_t(seconds) * 10000000ull + 116444736000000000ull;
}

void take_info(const struct stat &st, HostInfo *out)
{
    out->is_directory = S_ISDIR(st.st_mode);
    out->size = out->is_directory ? 0 : uint64_t(st.st_size);
    out->create_time = file_time(st.st_ctime);
    out->access_time = file_time(st.st_atime);
    out->write_time = file_time(st.st_mtime);
    out->volume = uint64_t(st.st_dev);
    out->number = uint64_t(st.st_ino);
}

bool refused(int error)
{
    return error == EACCES || error == EPERM || error == EROFS;
}

class PosixFile final : public HostFile {
public:
    explicit PosixFile(int fd) : fd_(fd) {}
    ~PosixFile() override { close(fd_); }

    uint32_t read(uint64_t offset, void *buffer, size_t length, size_t *done) override
    {
        const ssize_t got = pread(fd_, buffer, length, off_t(offset));
        *done = got < 0 ? 0 : size_t(got);
        return got < 0 ? status::unsuccessful : status::success;
    }

    uint32_t write(uint64_t offset, const void *buffer, size_t length, size_t *done) override
    {
        const ssize_t put = pwrite(fd_, buffer, length, off_t(offset));
        *done = put < 0 ? 0 : size_t(put);
        return put < 0 ? status::unsuccessful : status::success;
    }

    uint32_t set_length(uint64_t length) override
    {
        return ftruncate(fd_, off_t(length)) < 0 ? status::unsuccessful : status::success;
    }

    uint32_t flush() override { return fsync(fd_) < 0 ? status::unsuccessful : status::success; }

private:
    int fd_;
};

// A move that must not replace anything, on a file system that has no call for it. The number of the error, 0 for none.
int move_beside(const std::filesystem::path &from, const std::filesystem::path &to)
{
#if defined(__linux__)
    if (renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0)
        return 0;
    if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP)
        return errno;
#endif
    struct stat st = {};
    if (lstat(from.c_str(), &st) != 0)
        return errno;
    if (!S_ISDIR(st.st_mode)) {
        // A second name for the file fails when the name is taken; then the first one goes.
        if (link(from.c_str(), to.c_str()) == 0) {
            if (unlink(from.c_str()) == 0)
                return 0;
            const int error = errno;
            unlink(to.c_str());
            return error;
        }
        if (errno != EPERM && errno != EMLINK && errno != EINVAL && errno != ENOSYS && errno != ENOTSUP)
            return errno;
    }
    if (lstat(to.c_str(), &st) == 0)
        return EEXIST;
    return rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

}  // namespace

uint32_t HostFile::open_existing(const std::filesystem::path &path, uint32_t desired_access,
                                 std::unique_ptr<HostFile> *out)
{
    constexpr uint32_t read_rights = access::generic_read | access::generic_all | access::read_data;
    constexpr uint32_t write_rights =
        access::generic_write | access::generic_all | access::write_data | access::append_data;
    const bool want_read = (desired_access & read_rights) != 0;
    const bool want_write = (desired_access & write_rights) != 0;
    const int fd = open(path.c_str(), want_write ? (want_read ? O_RDWR : O_WRONLY) : O_RDONLY);
    if (fd != -1) {
        *out = std::make_unique<PosixFile>(fd);
        return status::success;
    }
    if (errno == ENOENT || errno == ENOTDIR)
        return status::object_name_not_found;
    if (refused(errno))
        return status::access_denied;
    return errno == ETXTBSY ? status::sharing_violation : status::unsuccessful;
}

std::vector<HostInfo> list_folder(const std::filesystem::path &path)
{
    std::vector<HostInfo> out;
    DIR *dir = opendir(path.c_str());
    if (!dir)
        return out;
    while (const dirent *ent = readdir(dir)) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0)
            continue;
        struct stat st = {};
        if (stat((path / ent->d_name).c_str(), &st) != 0)
            continue;
        HostInfo info;
        info.name = ent->d_name;
        take_info(st, &info);
        out.push_back(std::move(info));
    }
    closedir(dir);
    return out;
}

bool host_info(const std::filesystem::path &path, HostInfo *out)
{
    *out = HostInfo{};
    struct stat st = {};
    if (stat(path.c_str(), &st) != 0)
        return false;
    out->name = host_utf8(path.filename());
    take_info(st, out);
    return true;
}

uint32_t host_create_new(const std::filesystem::path &path)
{
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd != -1) {
        close(fd);
        return status::success;
    }
    if (errno == EEXIST)
        return status::object_name_collision;
    return refused(errno) ? status::access_denied : status::unsuccessful;
}

uint32_t host_move(const std::filesystem::path &from, const std::filesystem::path &to, bool replace)
{
    const int error = replace ? (rename(from.c_str(), to.c_str()) == 0 ? 0 : errno) : move_beside(from, to);
    if (!error)
        return status::success;
    if (error == EEXIST || error == ENOTEMPTY)
        return status::object_name_collision;
    if (refused(error))
        return status::access_denied;
    return error == EXDEV ? status::not_same_device : status::unsuccessful;
}

namespace {

FILE *open_empty(const std::filesystem::path &path)
{
    return fopen(path.c_str(), "wb");
}

}  // namespace

#endif

bool host_exists(const std::filesystem::path &path)
{
    std::error_code error;
    return std::filesystem::exists(path, error);
}

uint32_t host_create_folder(const std::filesystem::path &path)
{
    std::error_code error;
    if (std::filesystem::create_directory(path, error))
        return status::success;
    return error ? status::access_denied : status::object_name_collision;
}

bool host_truncate(const std::filesystem::path &path)
{
    std::unique_ptr<HostFile> file;
    if (HostFile::open_existing(path, access::generic_write, &file) == status::success)
        return file->set_length(0) == status::success;
    FILE *empty = open_empty(path);
    if (!empty)
        return false;
    fclose(empty);
    return true;
}

bool host_remove(const std::filesystem::path &path, bool is_directory)
{
    std::error_code error;
    if (is_directory) {
        const std::uintmax_t removed = std::filesystem::remove_all(path, error);
        if (removed < 1 || removed == std::uintmax_t(-1))
            return false;
    } else if (std::filesystem::is_directory(path, error) || !std::filesystem::remove(path, error)) {
        return false;
    }
    // On Windows a file someone still has open keeps its name until he closes it.
    return std::filesystem::status(path, error).type() == std::filesystem::file_type::not_found;
}

}  // namespace bf::platform::files
