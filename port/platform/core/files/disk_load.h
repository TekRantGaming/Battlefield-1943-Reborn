// What a disk does for all programs of the PC, as the system counts it. For the log of a start that stood: whether the
// disk was busy, and with whose work.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>

#include <string>
#else
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#endif

namespace bf {

// All of it counted since the PC began, but for `waiting`.
struct DiskCounts {
  std::uint64_t read_bytes = 0, written_bytes = 0;
  double busy_seconds = 0;      // in which it had at least one request
  std::uint32_t waiting = 0;    // requests that are with it now
};

// The disk under a folder. Empty answers where the system does not say. Needs no special rights.
class DiskLoad {
 public:
  explicit DiskLoad(const std::filesystem::path& folder) {
#if defined(_WIN32)
    wchar_t mount[MAX_PATH + 1], name[64];
    if (!GetVolumePathNameW(folder.c_str(), mount, MAX_PATH + 1) || !GetVolumeNameForVolumeMountPointW(mount, name, 64))
      return;
    std::wstring volume = name;
    volume.pop_back();  // the volume, not its first folder
    disk_ = open(volume);
    for (const wchar_t letter : volume) name_ += char(letter);  // all of ASCII
    // The whole disk and not this part of it: another part's work holds ours up too.
    STORAGE_DEVICE_NUMBER number{};
    DWORD bytes = 0;
    if (disk_ == INVALID_HANDLE_VALUE || !DeviceIoControl(disk_, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &number,
                                                          sizeof(number), &bytes, nullptr))
      return;
    const HANDLE whole = open(L"\\\\.\\PhysicalDrive" + std::to_wstring(number.DeviceNumber));
    if (whole == INVALID_HANDLE_VALUE) return;
    name_ = "disk " + std::to_string(number.DeviceNumber);
    CloseHandle(disk_);
    disk_ = whole;
#else
    struct stat place {};
    if (stat(folder.c_str(), &place)) return;
    const std::string block =
        "/sys/dev/block/" + std::to_string(major(place.st_dev)) + ":" + std::to_string(minor(place.st_dev));
    struct stat part {};
    file_ = block + (stat((block + "/partition").c_str(), &part) == 0 ? "/../stat" : "/stat");
    if (char whole[PATH_MAX]; realpath(file_.c_str(), whole)) name_ = whole;
#endif
  }
  DiskLoad(const DiskLoad&) = delete;
  DiskLoad& operator=(const DiskLoad&) = delete;
#if defined(_WIN32)
  ~DiskLoad() {
    if (disk_ != INVALID_HANDLE_VALUE) CloseHandle(disk_);
  }
#endif

  // Two folders on one disk have the same. Empty: not known.
  const std::string& name() const { return name_; }

  std::optional<DiskCounts> now() const {
#if defined(_WIN32)
    DISK_PERFORMANCE counts{};
    DWORD bytes = 0;
    if (disk_ == INVALID_HANDLE_VALUE || !DeviceIoControl(disk_, IOCTL_DISK_PERFORMANCE, nullptr, 0, &counts,
                                                          sizeof(counts), &bytes, nullptr))
      return {};
    // In units of 100 ns. The moment of the question less the idle time: of two answers the difference is what counts.
    return DiskCounts{std::uint64_t(counts.BytesRead.QuadPart), std::uint64_t(counts.BytesWritten.QuadPart),
                      double(counts.QueryTime.QuadPart - counts.IdleTime.QuadPart) / 1e7, counts.QueueDepth};
#else
    std::FILE* const file = file_.empty() ? nullptr : std::fopen(file_.c_str(), "r");
    if (!file) return {};
    unsigned long long n[10] = {};
    int found = 0;
    while (found < 10 && std::fscanf(file, "%llu", &n[found]) == 1) ++found;
    std::fclose(file);
    if (found < 10) return {};
    return DiskCounts{n[2] * 512, n[6] * 512, double(n[9]) / 1000, std::uint32_t(n[8])};
#endif
  }

 private:
#if defined(_WIN32)
  static HANDLE open(const std::wstring& name) {
    return CreateFileW(name.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  }
  HANDLE disk_ = INVALID_HANDLE_VALUE;
#else
  std::string file_;
#endif
  std::string name_;
};

}  // namespace bf
